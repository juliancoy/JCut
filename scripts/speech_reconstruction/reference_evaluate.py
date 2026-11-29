"""Frozen-model evaluation against exact Tech Unity waveforms, using native Vulkan.

Includes every held-out speech excerpt at recorded and quiet levels, deterministic
paired corruptions, and fixed-gain auditions. No model selection occurs here.
"""
import argparse
import hashlib
import html
import json
import math
import subprocess
import tempfile
from pathlib import Path
import numpy as np
import soundfile as sf
from scipy.signal import resample_poly, firwin
from process import process


def rms(x):return max(float(np.sqrt(np.mean(np.asarray(x,dtype='float64')**2))),1e-12)


def metrics(y,x):
    x=np.asarray(x,dtype='float64');y=np.asarray(y,dtype='float64')
    alpha=float(np.dot(x,y)/max(np.dot(x,x),1e-20))
    error=rms(y-x)/rms(x)
    sdr=20*math.log10(rms(alpha*x)/rms(y-alpha*x))
    gain=20*math.log10(max(abs(alpha),1e-12))
    return dict(relative_error=error,si_sdr_db=sdr,gain_db=gain,
        passed=abs(gain)<=.5 and error<=.08 and sdr>=25.)


def render(binary,model,x,directory):
    for attempt in range(2):
        try:
            with tempfile.TemporaryDirectory(dir=directory) as tmp:
                y=process(binary,model,x,48000,Path(tmp),tile_frames=512)[:,0]
            if rms(y)<rms(x)*.001:
                raise RuntimeError('Unexpected near-silence from bounded-gain model')
            return y
        except (subprocess.CalledProcessError, RuntimeError) as error:
            with (directory/'render_retries.jsonl').open('a') as stream:
                stream.write(json.dumps(dict(model=str(model),attempt=attempt,error=str(error)))+'\n')
            if attempt:raise


def main():
    p=argparse.ArgumentParser()
    p.add_argument('--manifest',type=Path,required=True)
    p.add_argument('--previous-model',type=Path,required=True)
    p.add_argument('--model',type=Path,required=True)
    p.add_argument('--binary',type=Path,required=True)
    p.add_argument('--output',type=Path,required=True)
    a=p.parse_args();a.output.mkdir(parents=True,exist_ok=False)
    rows=[json.loads(l) for l in a.manifest.read_text().splitlines() if json.loads(l)['split']=='test']
    if {r['source'] for r in rows}!={'/mnt/Cancer/PanelVid2TikTok/TechUnity/20260620_techunity.wav'}:raise RuntimeError('Unexpected reference source')
    a.binary=a.binary.resolve();a.model=a.model.resolve();a.previous_model=a.previous_model.resolve()
    sha=lambda p:hashlib.sha256(Path(p).read_bytes()).hexdigest()
    provenance=dict(manifest_sha256=sha(a.manifest),binary_sha256=sha(a.binary),tile_frames=512,models={
        label:{s:sha(str(m)+s) for s in ('.bin','.param','.meta','.analysis.bin','.synthesis.bin')}
        for label,m in [('v6',a.previous_model),('candidate',a.model)]})
    protocol=dict(split='test',clip_count=len(rows),max_clip_seconds=4,levels=['recorded','-38 dBFS RMS'],
        paired_corruption_indices=list(range(0,len(rows),4)),corruptions=['white noise at +6 dB SNR','60 Hz hum at +6 dB SNR','three synthetic reflections','3.5 kHz low-pass'],
        seed=619281,thresholds={'absolute_gain_db':.5,'relative_error':.08,'si_sdr_db':25},
        limitations=['One event; not speaker-disjoint.','Earlier subsets were reused during development.','Synthetic corruptions are not measured phone transfer functions.','No verified transcript or human listening rating.'],sources=rows)
    (a.output/'protocol.json').write_text(json.dumps(protocol,indent=2))
    (a.output/'provenance.json').write_text(json.dumps(provenance,indent=2))
    records=[];rng=np.random.default_rng(protocol['seed'])
    header='<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width"><title>Tech Unity reference evaluation</title><style>body{font:16px/1.5 system-ui;max-width:1200px;margin:30px auto;padding:16px;background:#f4f6f9;color:#172635}table{border-collapse:collapse}td,th{padding:7px;border:1px solid #bac4cf}.players{display:flex;flex-wrap:wrap;gap:16px}audio{display:block;width:250px}section{background:white;padding:18px;margin:18px 0}</style><h1>Tech Unity reference evaluation</h1><p>The source waveform is authoritative. Source excerpts are verified against the original recording before resampling. Every comparison uses a single common playback gain. Models are frozen before this evaluation; these results do not select a checkpoint.</p>'
    parts=[]
    def run_case(index,kind,x,target):
        variants=[('Reference',target)]
        if kind not in ('recorded','quiet'):variants.append(('Input',x))
        for label,model in [('v6',a.previous_model),('Candidate',a.model)]:
            y=render(a.binary,model,x,a.output)
            variants.append((label,y))
        gain=min(10. if kind=='quiet' else 1.,.7/max(float(abs(v).max()) for _,v in variants))
        parts.append(f'<section><h2>Clip {index+1} · {html.escape(kind)}</h2><div class="players">')
        for label,y in variants:
            row=dict(clip=index+1,kind=kind,method=label,source_start_seconds=rows[index]['start_seconds'],**metrics(y,target))
            records.append(row)
            name=f'{index:02d}_{kind}_{label.lower()}.wav'
            sf.write(a.output/name,y*gain,48000,subtype='PCM_24')
            raw=name.replace('.wav','_raw.wav')
            sf.write(a.output/raw,y,48000,subtype='FLOAT')
            row.update(audition_gain=gain,audition_file=name,raw_file=raw)
            parts.append(f'<label>{html.escape(label)}<audio controls preload="none" src="{name}"></audio><small>Error {100*row["relative_error"]:.1f}% · SI-SDR {row["si_sdr_db"]:.1f} dB</small></label>')
        parts.append(f'</div><p>Common audition gain: {gain:.3f}. Source time: {rows[index]["start_seconds"]:.3f} s.</p></section>')
        (a.output/'metrics.json').write_text(json.dumps(records,indent=2))
        print(json.dumps(records[-1]),flush=True)
    for i,row in enumerate(rows):
        if sha(row['path'])!=row['sha256']:raise RuntimeError('Reference clip hash mismatch')
        x,sr=sf.read(row['source'],start=row['start_sample'],stop=row['end_sample'],dtype='float32')
        saved,saved_rate=sf.read(row['path'],dtype='float32')
        if saved_rate!=sr or not np.array_equal(x,saved):raise RuntimeError('Source samples differ')
        g=math.gcd(sr,48000);x=resample_poly(x,48000//g,sr//g).astype('float32')[:192000]
        run_case(i,'recorded',x,x)
        quiet=x/rms(x)*10**(-38/20);run_case(i,'quiet',quiet,quiet)
        if i%4:continue
        target=x/rms(x)*.03
        noise=rng.normal(size=len(x)).astype('float32');noise*=rms(target)*10**(-6/20)/rms(noise)
        run_case(i,'noise',target+noise,target)
        hum=np.sin(2*np.pi*60*np.arange(len(x))/48000).astype('float32');hum*=rms(target)*10**(-6/20)/rms(hum)
        run_case(i,'hum',target+hum,target)
        echo=target.copy()
        for delay,gain in [(960,.25),(2160,.15),(3840,.1)]:echo[delay:]+=gain*target[:-delay]
        run_case(i,'echo',echo,target)
        # A centered FIR removes filtering delay; the original target is untouched.
        filtered=np.convolve(target,firwin(65,3500,fs=48000),mode='same').astype('float32')
        run_case(i,'bandwidth',filtered,target)
    summary={}
    for kind in ['recorded','quiet','noise','hum','echo','bandwidth']:
        summary[kind]={}
        for label in ['Input','v6','Candidate']:
            group=[r for r in records if r['kind']==kind and r['method']==label]
            if not group:continue
            summary[kind][label]=dict(n=len(group),passed=sum(r['passed'] for r in group),mean_error=float(np.mean([r['relative_error'] for r in group])),mean_si_sdr_db=float(np.mean([r['si_sdr_db'] for r in group])),worst_error=max(r['relative_error'] for r in group))
    (a.output/'summary.json').write_text(json.dumps(summary,indent=2))
    intro=['<table><tr><th>Condition</th><th>Method</th><th>Clean thresholds passed</th><th>Mean error</th><th>SI-SDR</th></tr>']
    for kind,methods in summary.items():
        for label,m in methods.items():intro.append(f'<tr><td>{kind}</td><td>{label}</td><td>{m["passed"]}/{m["n"]}</td><td>{100*m["mean_error"]:.2f}%</td><td>{m["mean_si_sdr_db"]:.2f} dB</td></tr>')
    intro.append('</table><p>Clean preservation thresholds: gain within ±0.5 dB, relative error ≤8%, SI-SDR ≥25 dB. Corrupted signals must also be compared with their untreated input; a clean-threshold pass alone is not proof of general restoration.</p><p><a href="protocol.json">Protocol and source locations</a> · <a href="provenance.json">Model and renderer hashes</a> · <a href="summary.json">Summary</a></p>')
    (a.output/'report.html').write_text(header+'\n'.join(intro+parts)+'</html>')
    print(json.dumps(summary),flush=True)

if __name__=='__main__':main()
