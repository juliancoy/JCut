"""Locate restoration damage against exact, unmodified Tech Unity source samples.

The previous clean report is a development diagnostic, not a fresh blind test.
No ASR transcript is treated as truth; the original waveform is authoritative.
"""
import argparse
import hashlib
import html
import json
import math
from pathlib import Path
import numpy as np
import soundfile as sf
from scipy.signal import resample_poly, butter, sosfilt


def rms(x):
    return max(float(np.sqrt(np.mean(np.asarray(x,dtype='float64')**2))),1e-12)


def main():
    p=argparse.ArgumentParser()
    p.add_argument('--clean-review',type=Path,required=True)
    p.add_argument('--output',type=Path,required=True)
    a=p.parse_args();a.output.mkdir(parents=True,exist_ok=False)
    sources=json.loads((a.clean_review/'sources.json').read_text())
    old=json.loads((a.clean_review/'metrics.json').read_text())
    results=[]
    parts=['<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width"><title>Tech Unity reference audit</title><style>body{font:16px/1.5 system-ui;max-width:1100px;margin:32px auto;padding:16px;background:#f4f6f9;color:#172635}table{border-collapse:collapse}td,th{border:1px solid #bac4cf;padding:8px}.players{display:flex;gap:24px;flex-wrap:wrap}audio{display:block}section{background:white;padding:20px;margin:20px 0}</style><h1>Tech Unity is the reference</h1><p>The original recording is the ground-truth waveform. Every source excerpt below was checked sample-for-sample against that recording. No denoising, EQ, mastering or inferred transcript is applied to the reference. Resampling to 48 kHz is required for the model.</p><p>This audit locates damage in the previous v6 model. These test excerpts have already been examined during development; they are not a fresh blind benchmark. “Quiet” checks repeat the same speech at a lower input level.</p>']
    for i,row in enumerate(sources):
        clip=Path(row['path'])
        assert hashlib.sha256(clip.read_bytes()).hexdigest()==row['sha256']
        original,sr=sf.read(row['source'],start=row['start_sample'],stop=row['end_sample'],dtype='float32')
        saved,cs=sf.read(clip,dtype='float32')
        if cs!=sr or not np.array_equal(original,saved):raise RuntimeError('Reference excerpt differs from original source')
        g=math.gcd(sr,48000)
        source=resample_poly(original,48000//g,sr//g)[:192000]
        reference,rate=sf.read(a.clean_review/f'{i}_-20_original_raw.wav')
        restored,_=sf.read(a.clean_review/f'{i}_-20_revised_raw.wav')
        assert rate==48000 and source.shape==reference.shape==restored.shape
        scale=float(np.dot(reference,source)/np.dot(source,source))
        if rms(reference-scale*source)/rms(reference)>1e-5:raise RuntimeError('Review reference was altered beyond a uniform gain')
        y=restored/scale;x=source.astype('float64')
        # Find a 250 ms active window, without allowing near-silence to dominate.
        starts=np.arange(0,len(x)-12000+1,480)
        energy=np.array([rms(x[s:s+12000]) for s in starts])
        active=energy>=rms(x)*.1
        errors=np.array([rms(y[s:s+12000]-x[s:s+12000])/rms(x[s:s+12000]) for s in starts])
        worst=int(np.argmax(np.where(active,errors,-1)));offset=int(starts[worst])
        bands=[]
        for lo,hi in [(80,300),(300,1000),(1000,4000),(4000,8000),(8000,16000)]:
            sos=butter(4,[lo,hi],btype='bandpass',fs=48000,output='sos')
            rx,ry=sosfilt(sos,x),sosfilt(sos,y)
            bands.append(dict(low_hz=lo,high_hz=hi,gain_db=20*math.log10(rms(ry)/rms(rx)),relative_error=rms(ry-rx)/rms(rx)))
        metric=next(m for m in old if m['clip']==i and m['method']=='Revised' and m['input_rms_dbfs']==-20)
        stamp=row['start_seconds']+offset/48000
        entry=dict(clip=i+1,reference=row,reference_samples_equal=True,review_uniform_gain=scale,
            passed=metric['passed'],relative_error=metric['relative_waveform_error'],si_sdr_db=metric['si_sdr_db'],
            worst_active_250ms_source_seconds=stamp,worst_active_250ms_relative_error=float(errors[worst]),bands=bands)
        results.append(entry)
        if metric['passed']:continue
        begin=max(0,offset-36000);end=min(len(x),offset+12000+36000)
        gain=min(1.,.7/max(abs(x[begin:end]).max(),abs(y[begin:end]).max()))
        for label,v in [('reference',x),('v6',y)]:
            sf.write(a.output/f'clip_{i+1}_{label}.wav',v[begin:end]*gain,48000,subtype='PCM_24')
        parts.append(f'<section><h2>Clip {i+1}: {int(stamp//60):02d}:{stamp%60:06.3f}</h2><p>Largest active 250 ms change: {100*errors[worst]:.1f}% relative waveform error. Whole excerpt: {100*metric["relative_waveform_error"]:.1f}%, SI-SDR {metric["si_sdr_db"]:.1f} dB. The time identifies source audio, not a human-verified word boundary.</p><div class="players"><label>Tech Unity reference<audio controls preload="none" src="clip_{i+1}_reference.wav"></audio></label><label>Previous speech-preserving v6<audio controls preload="none" src="clip_{i+1}_v6.wav"></audio></label></div><p>Both players use the same gain ({gain:.3f}); outputs are not independently loudness-matched.</p><table><tr><th>Band</th><th>Level change</th><th>Relative waveform error</th></tr>')
        for b in bands:parts.append(f'<tr><td>{b["low_hz"]}–{b["high_hz"]} Hz</td><td>{b["gain_db"]:.2f} dB</td><td>{100*b["relative_error"]:.1f}%</td></tr>')
        parts.append('</table></section>')
    summary=dict(reference_policy='Original Tech Unity samples are authoritative',unique_clips=len(results),failed_unique_clips=sum(not r['passed'] for r in results),all_reference_samples_equal=True,results=results)
    (a.output/'audit.json').write_text(json.dumps(summary,indent=2))
    parts.append('<p><a href="audit.json">Source locations and full measurements</a></p></html>')
    (a.output/'report.html').write_text('\n'.join(parts))
    print(json.dumps({k:v for k,v in summary.items() if k!='results'}))

if __name__=='__main__':main()
