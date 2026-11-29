"""Frozen native cascade against unmodified, sample-verified Tech Unity targets."""
import argparse,hashlib,html,json,math,tempfile,subprocess
from pathlib import Path
import numpy as np
import soundfile as sf
from scipy.signal import firwin,resample_poly
from process import process
from reference_evaluate import metrics,rms
from recovery_recipe import load_recipe


def main():
    p=argparse.ArgumentParser();p.add_argument('--manifest',type=Path,required=True)
    p.add_argument('--recipe',type=Path,required=True)
    p.add_argument('--binary',type=Path,required=True);p.add_argument('--output',type=Path,required=True)
    p.add_argument('--unused-tails',action='store_true',help='Use every >=2s tail after the first four seconds of test excerpts')
    p.add_argument('--resume',action='store_true',help='Resume complete cases with the identical protocol, renderer and recipe')
    p.add_argument('--backend',choices=('native','torch'),default='native',help='Explicit CUDA checkpoint evaluation requires prior native parity verification')
    a=p.parse_args();recipe=load_recipe(a.recipe);a.output.mkdir(parents=True,exist_ok=a.resume)
    rows=[json.loads(l) for l in a.manifest.read_text().splitlines() if json.loads(l)['split']=='test']
    if a.unused_tails:rows=[r for r in rows if (r['end_sample']-r['start_sample'])/r['sample_rate']>=6]
    sha=lambda p:hashlib.sha256(Path(p).read_bytes()).hexdigest()
    protocol=dict(sources=rows,offset_seconds=4 if a.unused_tails else 0,
        selection='every >=2s tail beyond the first four seconds; all conditions' if a.unused_tails else 'every test clip clean/quiet; every fourth clip corrupted',
        comparison='same cascade on every condition; no reference-dependent switching',
        target='original source, resampling and uniform level only',
        thresholds=dict(clean_gain_db=.5,clean_error=.08,clean_si_sdr=25,mean_echo_improvement_db=.25,mean_bandwidth_improvement_db=.25),
        limitations=['Previously used time partition; not a blind new event.','Synthetic degradations are not calibrated LifeTech room responses.',
                     'Estimated missing detail is not proof of exact recovery of absent words or frequencies.'])
    provenance=dict(binary=str(a.binary.resolve()),binary_sha256=sha(a.binary),recipe=recipe,recipe_sha256=sha(a.recipe),backend=a.backend)
    torch_models={}
    if a.backend=='torch':
        import torch
        from recovery_model import RecoveryNet,restore,export_ncnn
        torch.set_num_threads(4)
        for label in ('echo','bandwidth'):
            prefix=Path(recipe['models'][label]['prefix']);model=RecoveryNet().cuda().eval()
            model.load_state_dict(torch.load(prefix.parent/'best.pt',map_location='cuda',weights_only=True))
            with tempfile.TemporaryDirectory(dir=a.output) as tmp:
                exported=Path(tmp)/'model';export_ncnn(model,exported,endpoint_fade=recipe.get('endpoint_fade',False))
                for suffix,digest in recipe['models'][label]['hashes'].items():
                    if sha(exported.with_suffix(suffix))!=digest:raise RuntimeError('CUDA checkpoint differs from frozen native export')
            torch_models[label]=model
    for name,record in [('protocol',protocol),('provenance',provenance)]:
        path=a.output/(name+'.json')
        if a.resume and path.exists():
            previous=json.loads(path.read_text())
            if name=='provenance':previous.setdefault('backend','native')
            if previous!=record:raise RuntimeError('Resume '+name+' mismatch')
        path.write_text(json.dumps(record,indent=2))
    saved=a.output/'metrics.json';records=json.loads(saved.read_text()) if a.resume and saved.exists() else []
    for row in records:
        if not all((a.output/row[k]).exists() for k in ('raw_file','audition_file')):raise RuntimeError('Missing completed-case audio')
    complete={(r['clip'],r['kind']) for r in records if r['method']=='Reconstructed'}
    parts=[];rng=np.random.default_rng(519813)
    band=firwin(129,[4000,12000],pass_zero=False,fs=48000)
    def render(x,label):
        if a.backend=='torch':
            with torch.no_grad():
                wave=torch.as_tensor(x,device='cuda')[None]
                y=restore(torch_models[label],wave,chunk=32768,endpoint_fade=recipe.get('endpoint_fade',False))
                return (wave+recipe[label+'_strength']*(y-wave))[0].cpu().numpy()
        model=Path(recipe['models'][label]['prefix'])
        for attempt in range(2):
            try:
                with tempfile.TemporaryDirectory(dir=a.output) as tmp:
                    return process(a.binary.resolve(),model.resolve(),x,48000,Path(tmp),strength=recipe[label+'_strength'],tile_frames=512)[:,0]
            except (subprocess.CalledProcessError,RuntimeError) as error:
                with (a.output/'render_retries.jsonl').open('a') as stream:stream.write(json.dumps(dict(stage=label,attempt=attempt,error=str(error)))+'\n')
                if attempt:raise
    def case(i,kind,x,target):
        if (i+1,kind) in complete:return
        y=render(render(x,'echo'),'bandwidth')
        if not np.isfinite(y).all():raise RuntimeError('Nonfinite reconstruction')
        variants=[('Reference',target),('Input',x),('Reconstructed',y)]
        gain=min(10 if kind=='quiet' else 1,.7/max(float(abs(v).max()) for _,v in variants))
        parts.append(f'<section><h2>Clip {i+1} · {html.escape(kind)}</h2><div class="players">')
        high_ref=np.convolve(target,band,mode='same')
        for method,v in variants:
            row=dict(clip=i+1,kind=kind,method=method,backend=a.backend,source_start_seconds=rows[i]['start_seconds']+(4 if a.unused_tails else 0),**metrics(v,target))
            row['high_band_error']=rms(np.convolve(v,band,mode='same')-high_ref)/rms(high_ref)
            name=f'{i:02d}_{kind}_{method.lower()}.wav';raw=name.replace('.wav','_raw.wav')
            sf.write(a.output/name,v*gain,48000,subtype='PCM_24');sf.write(a.output/raw,v,48000,subtype='FLOAT')
            row.update(audition_gain=gain,audition_file=name,raw_file=raw);records.append(row)
            parts.append(f'<label>{method}<audio controls preload="none" src="{name}"></audio><small>SI-SDR {row["si_sdr_db"]:.2f} dB · error {100*row["relative_error"]:.2f}%</small></label>')
        parts.append('</div></section>');(a.output/'metrics.json').write_text(json.dumps(records,indent=2));print(json.dumps(records[-1]),flush=True)
    for i,row in enumerate(rows):
        if sha(row['path'])!=row['sha256']:raise RuntimeError('Reference checksum mismatch')
        x,sr=sf.read(row['source'],start=row['start_sample'],stop=row['end_sample'],dtype='float32')
        saved,ss=sf.read(row['path'],dtype='float32')
        if sr!=ss or not np.array_equal(x,saved):raise RuntimeError('Reference differs from original')
        g=math.gcd(sr,48000);x=resample_poly(x,48000//g,sr//g).astype('float32')
        x=x[192000:384000] if a.unused_tails else x[:192000]
        case(i,'clean',x,x);case(i,'quiet',x/rms(x)*10**(-38/20),x/rms(x)*10**(-38/20))
        if i%4 and not a.unused_tails:continue
        target=x/rms(x)*.03
        def echo(v):
            y=v.copy()
            for delay,gain in ((960,.25),(2160,.15),(3840,.1)):y[delay:]+=gain*v[:-delay]
            return y
        low=np.convolve(target,firwin(65,3500,fs=48000),mode='same').astype('float32')
        case(i,'echo',echo(target),target);case(i,'bandwidth',low,target);case(i,'combined',echo(low),target)
        hard=resample_poly(resample_poly(target,1,6),6,1)[:len(target)].astype('float32')
        case(i,'bandwidth_hard',hard,target)
        noise=rng.normal(size=len(target)).astype('float32');noise*=rms(target)*10**(-12/20)/rms(noise)
        case(i,'noisy_combined',echo(low)+noise,target)
    summary={}
    for kind in sorted({r['kind'] for r in records}):
        summary[kind]={}
        for method in ('Input','Reconstructed'):
            rr=[r for r in records if r['kind']==kind and r['method']==method]
            summary[kind][method]=dict(n=len(rr),passed=sum(r['passed'] for r in rr),mean_error=float(np.mean([r['relative_error'] for r in rr])),
                mean_si_sdr_db=float(np.mean([r['si_sdr_db'] for r in rr])),mean_high_band_error=float(np.mean([r['high_band_error'] for r in rr])))
        summary[kind]['improvement_db']=summary[kind]['Reconstructed']['mean_si_sdr_db']-summary[kind]['Input']['mean_si_sdr_db']
    (a.output/'summary.json').write_text(json.dumps(summary,indent=2))
    # Rebuild players from stored records so a resumed run includes earlier cases.
    parts=[];last=None
    for row in records:
        key=(row['clip'],row['kind'])
        if key!=last:
            if last is not None:parts.append('</div></section>')
            parts.append(f'<section><h2>Clip {key[0]} · {html.escape(key[1])}</h2><div class="players">');last=key
        parts.append(f'<label>{html.escape(row["method"])}<audio controls preload="none" src="{row["audition_file"]}"></audio><small>SI-SDR {row["si_sdr_db"]:.2f} dB · error {100*row["relative_error"]:.2f}%</small></label>')
    if last is not None:parts.append('</div></section>')
    header='<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width"><title>Echo and bandwidth reconstruction</title><style>body{font:16px/1.5 system-ui;max-width:1150px;margin:30px auto;padding:20px;background:#f4f6f9;color:#172635}section{background:white;padding:20px;margin:20px 0}.players{display:flex;flex-wrap:wrap;gap:20px}audio{display:block;width:280px}td,th{padding:8px;border:1px solid #aaa}table{border-collapse:collapse}</style><h1>Echo and bandwidth reconstruction</h1><p>Tech Unity remains the authoritative waveform. The same frozen echo → bandwidth cascade processes every condition. All players within a case use the same gain. Estimated high-frequency detail is not a claim to recover unknowable original words.</p>'
    header+=f'<p>Evaluation backend: {"PyTorch CUDA, with checkpoint/export hashes verified; native parity checked separately" if a.backend=="torch" else "native ncnn Vulkan"}.</p>'
    table=['<table><tr><th>Condition</th><th>Input SI-SDR</th><th>Reconstructed SI-SDR</th><th>Change</th><th>Clean thresholds passed</th></tr>']
    for k,v in summary.items():
        out=v['Reconstructed'];input_score=f'{v["Input"]["mean_si_sdr_db"]:.2f}';delta=f'{v["improvement_db"]:+.2f} dB'
        if k in ('clean','quiet'):input_score='Exact reference';delta=f'{100*out["mean_error"]:.2f}% waveform error'
        table.append(f'<tr><td>{k}</td><td>{input_score}</td><td>{out["mean_si_sdr_db"]:.2f}</td><td>{delta}</td><td>{out["passed"]}/{out["n"]}</td></tr>')
    table.append('</table><p>Only clean/quiet inputs are expected to meet clean-preservation thresholds. Corrupted cases must improve over untreated input. <a href="summary.json">Results</a> · <a href="protocol.json">Protocol</a> · <a href="provenance.json">Provenance</a></p>')
    (a.output/'report.html').write_text(header+'\n'.join(table+parts)+'</html>');print(json.dumps(summary),flush=True)

if __name__=='__main__':main()
