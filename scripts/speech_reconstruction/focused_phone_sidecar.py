"""Render the accepted stereo phone treatment, then master a loud speech WAV."""
import argparse
from concurrent.futures import ProcessPoolExecutor, as_completed
import json
import math
import os
from pathlib import Path
import re
import subprocess
import time

import numpy as np
import soundfile as sf
from focused_phone_review import RATE, WPE, TONE, sha

CORE = 18 * RATE
OVERLAP = 2 * RATE
HOP = CORE - OVERLAP
CONTEXT = 12 * RATE


def write_json(path, value):
    temp = path.with_suffix(path.suffix+'.tmp')
    temp.write_text(json.dumps(value, indent=2)+'\n')
    temp.replace(path)


def audio_write(path, x):
    if path.exists():
        raise FileExistsError(path)
    if not np.isfinite(x).all() or x.ndim != 2 or x.shape[1] != 2:
        raise ValueError('Invalid stereo output')
    temp = path.with_suffix('.processing.wav')
    sf.write(temp, x, RATE, subtype='FLOAT')
    temp.replace(path)


def chunk_wpe(job):
    from nara_wpe.utils import stft, istft
    from nara_wpe.wpe import wpe
    source, root, row = job
    root = Path(root);path=root/'wpe'/f'{row["start"]}.wav'
    receipt=path.with_suffix('.json')
    if path.exists():
        saved=json.loads(receipt.read_text())
        if saved['sha256'] != sha(path) or saved['chunk'] != row:
            raise RuntimeError('Cached WPE chunk differs')
        return saved
    begin=time.monotonic()
    x,sr=sf.read(source,start=row['lo'],frames=row['hi']-row['lo'],always_2d=True)
    if sr != RATE or x.shape != (row['hi']-row['lo'],2):
        raise ValueError('Source shape mismatch')
    spectrum=stft(x.T,size=WPE['size'],shift=WPE['shift'])
    y=spectrum.transpose(2,0,1).copy()
    for lo in range(0,len(y),16):
        y[lo:lo+16]=wpe(y[lo:lo+16],taps=WPE['taps'],delay=WPE['delay'],
                        iterations=WPE['iterations'],statistics_mode='valid')
    wet=istft(y.transpose(1,2,0),size=WPE['size'],shift=WPE['shift']).T[:len(x)]
    out=x+WPE['wet']*(wet-x)
    if not np.isfinite(out).all() or np.max(abs(out))>max(1.,2*np.max(abs(x))):
        raise RuntimeError('Unstable WPE output')
    audio_write(path,out)
    saved=dict(chunk=row,sha256=sha(path),elapsed_seconds=time.monotonic()-begin,
               peak=float(abs(out).max()))
    write_json(receipt,saved)
    return saved


def prepare(a):
    accepted=json.loads(a.accepted.read_text())
    if accepted['wpe'] != WPE or accepted['tone'] != TONE:
        raise ValueError('Accepted processing parameters differ')
    source=Path(accepted['source'])
    if sha(source) != accepted['source_sha256']:
        raise ValueError('Original source changed')
    info=sf.info(source)
    if (info.frames,info.samplerate,info.channels)!=(accepted['source_frames'],RATE,2):
        raise ValueError('Source format changed')
    rows=[]
    for start in range(0,info.frames,HOP):
        end=min(start+CORE,info.frames)
        rows.append(dict(start=start,end=end,lo=max(0,start-CONTEXT),hi=min(info.frames,end+CONTEXT)))
        if end==info.frames:break
    dependency=dict(source=str(source),source_sha256=accepted['source_sha256'],
        source_frames=info.frames,sample_rate=RATE,channels=2,wpe=WPE,tone=TONE,
        dfn_attenuation_limit_db=9,post_filter=False,core_samples=CORE,
        overlap_samples=OVERLAP,context_samples=CONTEXT,chunks=rows,
        code_sha256=sha(__file__),accepted_recipe_sha256=sha(a.accepted),
        user_acceptance='sounds good. generate a sidecar wav with the corrected audio.',
        user_mastering='no headroom; compress the dynamic range so all speech is full volume')
    a.work.mkdir(parents=True,exist_ok=True)
    plan=a.work/'plan.json'
    if plan.exists():
        if json.loads(plan.read_text()) != dependency:raise ValueError('Resume plan differs')
    else:write_json(plan,dependency)
    (a.work/'wpe').mkdir(exist_ok=True);(a.work/'denoised').mkdir(exist_ok=True)
    begin=time.monotonic();done=0
    with ProcessPoolExecutor(max_workers=a.workers) as pool:
        futures=[pool.submit(chunk_wpe,(str(source),str(a.work),row)) for row in rows]
        for future in as_completed(futures):
            future.result();done+=1
            print(json.dumps(dict(event='wpe_progress',completed=done,total=len(rows),
                percent=round(done/len(rows)*100,1),elapsed_seconds=round(time.monotonic()-begin,1))),flush=True)


def denoise(a):
    import torch
    from df.enhance import init_df,enhance
    if not torch.cuda.is_available():raise RuntimeError('CUDA required')
    torch.set_num_threads(4)
    archive=Path('/code/models/DeepFilterNet3.zip');digest=sha(archive)
    modeldir=Path('/cache/bundled-models')/digest/'DeepFilterNet3'
    model,state,*_=init_df(model_base_dir=str(modeldir),post_filter=False,log_file=None)
    plan=json.loads((a.work/'plan.json').read_text());records=[]
    for i,row in enumerate(plan['chunks']):
        source=a.work/'wpe'/f'{row["start"]}.wav'
        if a.wait_for_wpe:
            deadline=time.monotonic()+3600
            while not (source.exists() and source.with_suffix('.json').exists()):
                if time.monotonic()>deadline:raise TimeoutError(f'WPE chunk not ready: {source}')
                time.sleep(1)
        dest=a.work/'denoised'/source.name;receipt=dest.with_suffix('.json')
        dependency=dict(source_sha256=sha(source),model_sha256=digest,attenuation_limit_db=9,chunk=row)
        if dest.exists():
            saved=json.loads(receipt.read_text())
            if saved['dependency']!=dependency or saved['sha256']!=sha(dest):raise ValueError('DFN cache differs')
        else:
            x,sr=sf.read(source,dtype='float32',always_2d=True)
            if sr!=RATE:raise ValueError('Unexpected rate')
            y=enhance(model,state,torch.from_numpy(np.ascontiguousarray(x.T)),pad=True,atten_lim_db=9).numpy().T
            if y.shape!=x.shape or not np.isfinite(y).all():raise ValueError('DFN output invalid')
            retained=y[row['start']-row['lo']:row['end']-row['lo']]
            # Reject silent processing failures without gating natural silence.
            xr=x[row['start']-row['lo']:row['end']-row['lo']]
            if np.linalg.norm(xr)>1e-3 and np.linalg.norm(retained)<np.linalg.norm(xr)*1e-4:
                raise ValueError('Unexpected DFN silence')
            audio_write(dest,retained)
            saved=dict(dependency=dependency,sha256=sha(dest),samples=len(retained))
            write_json(receipt,saved)
        records.append(saved)
        print(json.dumps(dict(event='denoise_progress',completed=i+1,total=len(plan['chunks']))),flush=True)
    write_json(a.work/'denoise.json',dict(model_sha256=digest,torch_version=torch.__version__,
        device=str(next(model.parameters()).device),code_sha256=sha(__file__),records=records))


def assemble(a):
    plan=json.loads((a.work/'plan.json').read_text());out=a.work/'restored_float.wav'
    if out.exists():raise FileExistsError(out)
    temp=out.with_suffix('.assembling.wav');pending=None;written=0
    fade=(.5-.5*np.cos(np.linspace(0,np.pi,OVERLAP)))[:,None]
    with sf.SoundFile(temp,'w',samplerate=RATE,channels=2,subtype='FLOAT') as dst:
        for i,row in enumerate(plan['chunks']):
            path=a.work/'denoised'/f'{row["start"]}.wav'
            if sha(path)!=json.loads(path.with_suffix('.json').read_text())['sha256']:
                raise ValueError('Denoised chunk changed')
            y,sr=sf.read(path,always_2d=True)
            if sr!=RATE or len(y)!=row['end']-row['start']:raise ValueError('Chunk shape mismatch')
            if pending is not None:
                n=min(len(pending),len(y));y[:n]=pending[:n]*(1-fade[:n])+y[:n]*fade[:n]
            last=i==len(plan['chunks'])-1
            emit=y if last else y[:HOP]
            dst.write(emit);written+=len(emit)
            pending=y[HOP:].copy()
    if written!=plan['source_frames']:raise ValueError('Assembly length mismatch')
    temp.replace(out)
    write_json(a.work/'assembly.json',dict(samples=written,sample_rate=RATE,channels=2,
        sha256=sha(out),overlap='2-second raised-cosine complementary crossfade',
        tone_applied=False))
    print(json.dumps(dict(event='assembled',samples=written)),flush=True)


def measure(path,filters='anull'):
    # Meter without performing a second dynamic normalization. Metadata retains
    # a finer true-peak value than the rounded one-decimal console summary.
    chain=filters+',ebur128=peak=true:metadata=1,ametadata=print:key=lavfi.r128.true_peak'
    cmd=['ffmpeg','-hide_banner','-nostdin','-i',str(path),'-af',chain,'-f','null','-']
    r=subprocess.run(cmd,capture_output=True,text=True,check=True)
    summary=r.stderr[r.stderr.rfind('Summary:'):]
    peaks=[float(v) for v in re.findall(r'lavfi\.r128\.true_peak=([\d.]+)',r.stderr)]
    if not peaks or max(peaks)<=0:raise ValueError('Missing true peak measurement')
    return dict(input_i=float(re.search(r'I:\s*([-\d.]+) LUFS',summary)[1]),
        input_tp=20*math.log10(max(peaks)),
        input_lra=float(re.search(r'LRA:\s*([-\d.]+) LU',summary)[1]),
        input_thresh=float(re.search(r'Threshold:\s*([-\d.]+) LUFS',summary)[1]))


def master(a):
    source=a.work/'restored_float.wav';info=sf.info(source)
    dest=a.work/'speech_full_volume.wav'
    if dest.exists():raise FileExistsError(dest)
    original=measure(source,TONE)
    pregain=-24-original['input_i']
    # Slow linked leveling lifts quiet speech; the threshold prevents unlimited
    # pause/noise gain. A soft-knee compressor then controls syllabic peaks.
    chain=(TONE+f',volume={pregain:.8f}dB,'
        'dynaudnorm=f=250:g=21:p=0.8:m=10:r=0.16:n=1:t=0.01:b=1,'
        'acompressor=threshold=0.125:ratio=4:attack=5:release=200:makeup=2:knee=4:link=maximum:detection=rms,'
        'loudnorm=I=-14:LRA=3:TP=-0.2:linear=false:print_format=json,'
        f'aresample=48000,apad=whole_len={info.frames},atrim=end_sample={info.frames}')
    intermediate=a.work/'master_float.wav'
    cmd=['ffmpeg','-hide_banner','-nostdin','-n','-i',str(source),'-af',chain,
         '-c:a','pcm_f32le',str(intermediate)]
    with (a.work/'master_render.log').open('w') as log:
        subprocess.run(cmd,stdout=log,stderr=subprocess.STDOUT,check=True)
    measured=measure(intermediate)
    # Static final adjustment puts the measured true peak at -0.10 dBTP,
    # essentially full scale while avoiding clipped integer samples.
    trim=-.1-measured['input_tp']
    if abs(trim)>3:raise ValueError(f'Unexpected peak trim: {trim}')
    finish=['ffmpeg','-hide_banner','-loglevel','error','-nostdin','-n','-i',str(intermediate),
            '-af',f'volume={trim:.8f}dB,aresample=48000:osf=s32:output_sample_bits=24:dither_method=triangular',
            '-c:a','pcm_s24le',str(dest)]
    subprocess.run(finish,check=True)
    final=measure(dest);outinfo=sf.info(dest);peak=0.;clipped=0;finite=True
    for block in sf.blocks(dest,blocksize=RATE*10,dtype='float64',always_2d=True):
        finite &= bool(np.isfinite(block).all());peak=max(peak,float(abs(block).max()))
        clipped+=int((abs(block)>=1-2**-23).sum())
    if (outinfo.frames,outinfo.samplerate,outinfo.channels,outinfo.subtype)!=(info.frames,RATE,2,'PCM_24'):
        raise ValueError('Final WAV format/length mismatch')
    if not finite or clipped or not -.15<=final['input_tp']<=-.05:
        raise ValueError(f'Final peak check failed: {final}, clipped={clipped}')
    if not -15.5<=final['input_i']<=-12.5 or final['input_lra']>5:
        raise ValueError(f'Final speech loudness/range check failed: {final}')
    write_json(a.work/'master.json',dict(source_sha256=sha(source),output_sha256=sha(dest),
        code_sha256=sha(__file__),measurement_method='FFmpeg ebur128 with cumulative linear true-peak metadata',
        original_toned_levels=original,processed_levels=measured,final_levels=final,
        pregain_db=pregain,final_peak_trim_db=trim,command=cmd,finish_command=finish,
        frames=info.frames,sample_rate=RATE,channels=2,subtype='PCM_24',
        sample_peak=peak,clipped_samples=clipped,finite=finite))
    print(json.dumps(dict(event='master_complete',**final,clipped_samples=clipped)),flush=True)


if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('stage',choices=['prepare','denoise','assemble','master'])
    p.add_argument('--work',type=Path,required=True);p.add_argument('--accepted',type=Path)
    p.add_argument('--workers',type=int,default=6)
    p.add_argument('--wait-for-wpe',action='store_true',help='Consume verified chunks as preparation finishes')
    a=p.parse_args()
    if a.stage=='prepare' and a.accepted is None:p.error('prepare requires --accepted')
    {'prepare':prepare,'denoise':denoise,'assemble':assemble,'master':master}[a.stage](a)
