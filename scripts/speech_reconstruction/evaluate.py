"""Produce Vulkan-rendered comparison audio and held-out diagnostics."""
import argparse
import hashlib
import html
import json
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import numpy as np
import soundfile as sf
from process import process


def levels(path):
    r=subprocess.run(['ffmpeg','-hide_banner','-nostdin','-i',str(path),'-af',
                      'ebur128=peak=true','-f','null','-'],check=True,capture_output=True,text=True)
    return (float(re.findall(r'I:\s+([-\d.]+) LUFS',r.stderr)[-1]),
            float(re.findall(r'Peak:\s+([-\d.inf]+) dBFS',r.stderr)[-1]))


def main():
    p=argparse.ArgumentParser()
    p.add_argument('--binary',type=Path,required=True)
    p.add_argument('--model',type=Path,required=True)
    p.add_argument('--trial-root',type=Path,required=True)
    p.add_argument('--output',type=Path,required=True)
    p.add_argument('--previous-output',type=Path,help='Existing Vulkan evaluation to compare against')
    p.add_argument('--revision-label',default='nonspeech training',help='Human-readable name for the revised model')
    args=p.parse_args()
    args.output.mkdir(parents=True,exist_ok=False)
    (args.output/'audio').mkdir()
    provenance=dict(model=str(args.model.resolve()),binary=str(args.binary.resolve()),
                    binary_sha256=hashlib.sha256(args.binary.read_bytes()).hexdigest(),
                    artifacts={suffix:hashlib.sha256(Path(str(args.model)+suffix).read_bytes()).hexdigest()
                               for suffix in ('.meta','.param','.bin','.analysis.param','.analysis.bin','.synthesis.param','.synthesis.bin')})
    if args.previous_output:
        archived=args.previous_output/'model_provenance.json'
        provenance['archived_previous']=dict(directory=str(args.previous_output.resolve()),
            provenance=json.loads(archived.read_text()) if archived.exists() else None,
            metrics_sha256=hashlib.sha256((args.previous_output/'metrics.json').read_bytes()).hexdigest())
    (args.output/'model_provenance.json').write_text(json.dumps(provenance,indent=2))
    # Reuse the pinned existing evaluator for directly comparable STOI, SI-SDR
    # and spectral error; these are diagnostics rather than listening ratings.
    sys.path.insert(0,str(args.trial_root/'tools'))
    from analyze_trials import paired,mono48
    trials=json.loads((args.trial_root/'analysis/trials.json').read_text())
    selected=[t for t in trials if t['group'] in ('lifetech','silence_control') or t['id'].startswith('techunity_test_')]
    rows=[]
    for t in selected:
        src=args.trial_root/t['input']
        assert hashlib.sha256(src.read_bytes()).hexdigest()==t['sha256']
        x,sr=sf.read(src,dtype='float32',always_2d=True)
        begin=time.monotonic()
        with tempfile.TemporaryDirectory(dir=args.output) as tmp:
            y=process(args.binary.resolve(),args.model.resolve(),x,sr,Path(tmp))
        output=args.output/(t['id']+'.wav');sf.write(output,y,48000,subtype='FLOAT')
        row=dict(id=t['id'],group=t['group'],backend='Vulkan',seconds=len(y)/48000,
                 elapsed_seconds=time.monotonic()-begin,peak=float(abs(y).max()),
                 nonzero_samples=int(np.count_nonzero(y)),sha256=hashlib.sha256(output.read_bytes()).hexdigest())
        if t['group'] in ('paired_synthetic','clean_control'):
            target=args.trial_root/t['target'] if 'target' in t else src
            row.update(paired(mono48(output),target))
        if t['group']=='silence_control':assert row['nonzero_samples']==0
        rows.append(row);print(json.dumps(row),flush=True)
    (args.output/'metrics.json').write_text(json.dumps(rows,indent=2))
    previous=json.loads((args.trial_root/'analysis/heldout_metrics.json').read_text())['summary']
    comparisons=[r for r in previous if r['split']=='test']
    if args.previous_output:
        old=json.loads((args.previous_output/'metrics.json').read_text())
        for group in ('paired_synthetic','clean_control'):
            rr=[r for r in old if r['group']==group]
            comparisons.append(dict(split='test',group=group,method='previous_jcut_loiacono',n=len(rr),
                                    **{k:float(np.mean([r[k] for r in rr])) for k in ('stoi','si_sdr_db','spectral_convergence')}))
    for group in ('paired_synthetic','clean_control'):
        rr=[r for r in rows if r['group']==group]
        comparisons.append(dict(split='test',group=group,method='jcut_loiacono_4096_vulkan',n=len(rr),
                                **{k:float(np.mean([r[k] for r in rr])) for k in ('stoi','si_sdr_db','spectral_convergence')}))
    (args.output/'comparison.json').write_text(json.dumps(comparisons,indent=2))
    parts=['<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width"><title>JCut 4096-bin Loiacono speech model</title><style>body{font:16px/1.5 system-ui;max-width:1150px;margin:30px auto;padding:20px;background:#f4f6f9;color:#142536}.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(240px,1fr));gap:15px}.card{background:white;padding:14px;border:1px solid #ccd3de}audio{width:100%}section{margin:30px 0}td,th{border:1px solid #bbc5d2;padding:8px}table{border-collapse:collapse}h1{line-height:1.2}</style><h1>Our own speech model — 4,096-bin Loiacono / Vulkan</h1><p>A new JCut model trained from random initialization on the screened Tech Unity speech. No UniPASE, Resemble, or DeepFilterNet weights are used by this model.</p><p>48 kHz audio with 4,096 logarithmically spaced complex Loiacono bins (20–23,980 Hz), frequency-dependent Hann windows, original coefficient phase, and learned smooth spectral gains. Loiacono analysis, the neural model, and dual-bank synthesis run in Vulkan FP32. There is no FFT/STFT in the reconstruction path; CPU code performs framing and overlap-add. Training uses PyTorch/CUDA. This is experimental and cannot reconstruct entirely missing frequency bands or words.</p><p>All listening variants below are independently verified at a common loudness target, with at least 3 dB peak headroom. Original media and previous model outputs are unchanged.</p>']
    if args.previous_output:
        parts.append('<p><strong>Nonspeech revision:</strong> trained with nonzero noise-only examples, screened real nonspeech, noisy pauses, and explicit gain supervision. Level-normalized features and wider context help separate spectral structure from absolute voice level. <a href="suppression/report.html">Fixed-gain noise and quiet-speech controls</a> show attenuation without independent loudness normalization. <a href="model_provenance.json">Checkpoint provenance</a>.</p>')
    training_path=args.model.parent/'training.json'
    if training_path.exists():
        training=json.loads(training_path.read_text())
        if training.get('initial_checkpoint'):
            parts[0]=parts[0].replace('A new JCut model trained from random initialization on the screened Tech Unity speech.',
                'A JCut model fine-tuned from our own earlier checkpoint on screened Tech Unity speech, with a paired clean-speech preservation objective on every batch.')
            notice=('<p><strong>'+html.escape(args.revision_label)+':</strong> clean speech is explicitly trained to pass through with minimal waveform change. '
                'The model still learns noise rejection; both are measured separately. '
                '<a href="suppression/report.html">Fixed-gain noise controls</a> · '
                '<a href="clean/report.html">Normal and quiet clean speech</a> · '
                '<a href="model_provenance.json">Checkpoint provenance</a>.</p>')
            if args.previous_output: parts[-1]=notice
            else: parts.append(notice)
    if args.previous_output:
        parts.append('<p>The previous-model audio and its diagnostic scores are archived results, not newly rendered controls. '
                     'Their renderer may differ from the current build; the linked checkpoint provenance records both. '
                     'Use the separate reference and noise reports for comparisons rendered with the same current executable.</p>')
    manifest=[]
    for t in selected:
        if t['group']!='lifetech':continue
        sources={'Original':args.trial_root/t['input'],
                 'Existing master':args.trial_root/'outputs/master'/(t['id']+'.wav'),
                 'Adapted UniPASE':args.trial_root/'outputs/unipase_adapted'/(t['id']+'.wav'),
                 'Our model · Loiacono 4096 / Vulkan':args.output/(t['id']+'.wav')}
        if args.previous_output:
            sources={'Original':sources['Original'],
                     'Previous JCut model · archived':args.previous_output/(t['id']+'.wav'),
                     'Revised JCut · '+args.revision_label:args.output/(t['id']+'.wav'),
                     'Adapted UniPASE':sources['Adapted UniPASE']}
        measured={name:levels(path) for name,path in sources.items()}
        target=min([-30.]+[loud-3-peak for loud,peak in measured.values()])
        parts.append('<section><h2>'+html.escape(t['id'])+'</h2><div class="grid">')
        for i,(name,path) in enumerate(sources.items()):
            x,sr=sf.read(path,dtype='float64');gain=target-measured[name][0]
            dest=args.output/'audio'/f'{t["id"]}_{i}.wav'
            for attempt in range(6):
                y=x*10**(gain/20);assert abs(y).max()<1
                sf.write(dest,y,sr,subtype='PCM_24')
                actual,peak=levels(dest)
                assert peak<=-2.8
                if abs(actual-target)<=.11:break
                gain+=target-actual
            else:raise RuntimeError('Loudness matching failed')
            manifest.append(dict(id=t['id'],method=name,path=str(dest.relative_to(args.output)),
                                 gain_db=gain,lufs=actual,true_peak_dbtp=peak))
            parts.append(f'<div class="card"><strong>{html.escape(name)}</strong><audio controls preload="none" src="audio/{dest.name}"></audio></div>')
        parts.append('</div></section>')
    parts.append('<h2>Held-out test diagnostics</h2><p>Only three four-second synthetic clips from one event. Scores do not establish listening quality; no human listening rating is claimed.</p><table><tr><th>Group</th><th>Method</th><th>STOI ↑</th><th>SI-SDR dB ↑</th><th>Spectral error ↓</th></tr>')
    for r in comparisons:
        parts.append(f'<tr><td>{r["group"]}</td><td>{r["method"]}</td><td>{r["stoi"]:.3f}</td><td>{r["si_sdr_db"]:.2f}</td><td>{r["spectral_convergence"]:.3f}</td></tr>')
    parts.append('</table><p>Digital silence remains exactly zero. Tiling and Vulkan/PyTorch parity are checked separately in the model’s verification.json. A unity-gain test executes the complete analysis and synthesis bank, with no dry bypass. Bin count oversamples the bank; independent frequency resolution still depends on each window. The model uses the input coefficient phase and bounded gains; severe room reverberation and fully lost bandwidth remain limitations.</p><p><a href="metrics.json">Native Vulkan measurements</a> · <a href="comparison.json">Comparison data</a> · <a href="listening.json">Verified audition levels</a></p></html>')
    (args.output/'listening.json').write_text(json.dumps(manifest,indent=2))
    (args.output/'report.html').write_text('\n'.join(parts))
    print('Report:',args.output/'report.html')


if __name__=='__main__':main()
