"""Verify/publish the completed full-volume WAV without replacing any media."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil

import numpy as np
import soundfile as sf
from scipy.signal import correlate, correlation_lags
from focused_phone_review import RATE, CLIPS, sha


def frame_power(path, step=RATE//4):
    values=[]
    with sf.SoundFile(path) as stream:
        while True:
            x=stream.read(step,dtype='float64',always_2d=True)
            if not len(x):break
            if not np.isfinite(x).all():raise ValueError('Nonfinite samples')
            values.append(float(np.mean(x*x)))
    return np.asarray(values)


def main():
    p=argparse.ArgumentParser();p.add_argument('--work',type=Path,required=True)
    p.add_argument('--transcript',type=Path,required=True);p.add_argument('--output',type=Path,required=True)
    a=p.parse_args();plan=json.loads((a.work/'plan.json').read_text())
    master=json.loads((a.work/'master.json').read_text());source=a.work/'speech_full_volume.wav'
    if sha(source)!=master['output_sha256']:raise ValueError('Master changed')
    info=sf.info(source)
    if (info.frames,info.samplerate,info.channels,info.subtype)!=(plan['source_frames'],RATE,2,'PCM_24'):
        raise ValueError('Output shape mismatch')
    if master['clipped_samples'] or not master['finite']:raise ValueError('Invalid master')
    if not -.15<=master['final_levels']['input_tp']<=-.05:raise ValueError('Not full-scale safe peak')
    original=frame_power(plan['source']);restored=frame_power(a.work/'restored_float.wav');out=frame_power(source)
    if not (len(original)==len(restored)==len(out)):raise ValueError('Timeline length mismatch')
    if np.any((restored>1e-9)&(out<restored*1e-8)):raise ValueError('Unexpected silent output region')
    transcript=json.loads(a.transcript.read_text());speech=np.zeros(len(out),bool)
    for word in transcript['word_segments']:
        if word.get('score',0)<.5 or 'start' not in word or 'end' not in word:continue
        lo=max(0,int(np.ceil(word['start']*4-.5)));hi=min(len(out),int(np.floor(word['end']*4-.5))+1)
        speech[lo:hi]=True
    speech &= original>1e-10
    if speech.sum()<100:raise ValueError('Insufficient transcript speech coverage')
    distributions={}
    for name,values in [('original',original),('restored_before_mastering',restored),('full_volume',out)]:
        q=np.percentile(10*np.log10(np.maximum(values[speech],1e-20)),[10,50,90])
        distributions[name]=dict(p10_dbfs=float(q[0]),median_dbfs=float(q[1]),p90_dbfs=float(q[2]),
            p90_minus_p10_db=float(q[2]-q[0]))
    if distributions['full_volume']['p90_minus_p10_db']>=distributions['restored_before_mastering']['p90_minus_p10_db']:
        raise ValueError('Speech level range was not reduced')
    excerpts=[]
    for label,start in CLIPS:
        segment=out[start*4:(start+18)*4]
        x,_=sf.read(a.work/'restored_float.wav',start=start*RATE,frames=3*RATE,always_2d=True)
        y,_=sf.read(source,start=start*RATE,frames=3*RATE,always_2d=True)
        x=x.mean(axis=1);y=y.mean(axis=1)
        c=correlate(y,x,method='fft');lags=correlation_lags(len(y),len(x))
        near=abs(lags)<=RATE//10
        lag=int(lags[near][np.argmax(c[near])])
        if abs(lag)>RATE//200:raise ValueError(f'Mastering timing shift at {start}s: {lag} samples')
        excerpts.append(dict(label=label,start_seconds=start,rms_dbfs=float(10*np.log10(segment.mean())),
                             mastering_alignment_lag_samples=lag))
    # A crossfade starts/ends at these positions. Report derivative size against
    # nearby samples to expose stitching spikes without confusing them with
    # natural consonants/transients elsewhere in the recording.
    boundaries=[]
    with sf.SoundFile(source) as stream:
        for row in plan['chunks'][1:]:
            for center in (row['start'],min(row['start']+plan['overlap_samples'],info.frames-1)):
                lo=max(0,center-2400);stream.seek(lo);x=stream.read(min(4801,info.frames-lo),always_2d=True)
                d=np.max(np.abs(np.diff(x,axis=0)),axis=1);index=center-lo-1
                jump=float(d[index]);local=float(np.percentile(d,99.9))
                boundaries.append(dict(sample=center,jump=jump,local_derivative_p999=local,
                                       ratio=jump/max(local,1e-12)))
    if any(r['ratio']>4 and r['jump']>.05 for r in boundaries):raise ValueError('Possible stitching spike')
    verification=dict(status='passed',frames=info.frames,duration_seconds=info.frames/RATE,
        sample_rate=RATE,channels=2,subtype=info.subtype,sha256=master['output_sha256'],
        levels=master['final_levels'],clipped_samples=0,speech_frame_count=int(speech.sum()),
        speech_level_distribution=distributions,excerpt_levels=excerpts,
        speech_measurement='250 ms RMS windows whose center falls in a transcript word with confidence >=0.5; level consistency, not intelligibility.',
        boundaries=boundaries,source_sha256=plan['source_sha256'],master_receipt=master)
    (a.work/'verification.json').write_text(json.dumps(verification,indent=2)+'\n')
    if a.output.exists():raise FileExistsError(a.output)
    temp=a.output.with_suffix('.publishing.wav')
    with source.open('rb') as src,temp.open('xb') as dst:
        shutil.copyfileobj(src,dst,length=4*1024*1024);dst.flush();os.fsync(dst.fileno())
    if sha(temp)!=master['output_sha256']:raise ValueError('Published copy verification failed')
    # Atomic creation that refuses to overwrite an existing sidecar.
    os.link(temp,a.output);temp.unlink()
    receipt=dict(output=str(a.output),verification=str(a.work/'verification.json'),
        sha256=master['output_sha256'],frames=info.frames,sample_rate=RATE,channels=2,
        source=plan['source'],source_sha256=plan['source_sha256'],
        sample_peak=master['sample_peak'],levels=master['final_levels'],
        treatment='Accepted stereo WPE 70% + DFN3 maximum 9 dB suppression + tone; linked leveling, 4:1 compression, loudness normalization and -0.1 dBTP final peak.')
    with a.output.with_suffix('.audio.json').open('x') as f:json.dump(receipt,f,indent=2)
    (a.work/'published.json').write_text(json.dumps(receipt,indent=2)+'\n')
    print(json.dumps(receipt),flush=True)


if __name__=='__main__':main()
