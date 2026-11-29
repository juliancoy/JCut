"""Fixed-gain normal and quiet clean-speech comparisons on a declared split.

Select clips by evenly spaced index before seeing model results. Never use this
test report to select checkpoints. Metrics include gain-sensitive error so a
model cannot get a preservation pass just by preserving intelligibility.
"""
import argparse,hashlib,html,json,math,tempfile
from pathlib import Path
import numpy as np
import soundfile as sf
from process import process
from suppression_review import read,rms

p=argparse.ArgumentParser()
p.add_argument('--manifest',type=Path,required=True)
p.add_argument('--binary',type=Path,required=True)
p.add_argument('--previous-model',type=Path,required=True)
p.add_argument('--model',type=Path,required=True)
p.add_argument('--output',type=Path,required=True)
p.add_argument('--split',choices=('validation','test'),default='test')
p.add_argument('--count',type=int,default=12)
a=p.parse_args()
a.output.mkdir(parents=True,exist_ok=False)
rows=[json.loads(s) for s in a.manifest.read_text().splitlines()]
rows=[r for r in rows if r['split']==a.split]
selected=[rows[i] for i in np.linspace(0,len(rows)-1,min(a.count,len(rows))).round().astype(int)]
# These conservative preservation criteria are declared before rendering.
criteria=dict(max_absolute_gain_db=.5,max_relative_waveform_error=.08,min_si_sdr_db=25.)
parts=['<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width"><title>Clean speech preservation</title><style>body{font:16px/1.5 system-ui;max-width:1150px;margin:30px auto;padding:20px;background:#f4f6f9;color:#142536}.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(240px,1fr));gap:14px}.card{background:white;padding:15px}audio{width:100%}table{border-collapse:collapse}th,td{border:1px solid #aaa;padding:8px}</style><h1>Clean speech at normal and quiet levels</h1><p>Each row uses the same playback gain for input and both models. Inputs are screened Tech Unity speech, without added degradation. Normal = −20 dBFS RMS; quiet = −38 dBFS RMS. Quiet auditions are raised 18 dB for audibility; this does not change the processing. Clips are selected uniformly from the '+a.split+' partition, not by results. All come from one event.</p><p>Preservation criterion per clip: gain within ±0.5 dB, relative waveform RMS error ≤8%, and SI-SDR ≥25 dB. These are engineering thresholds, not a listening-quality guarantee.</p>']
results=[]
for i,row in enumerate(selected):
 source=read(row)[:192000]
 for level in (-20,-38):
  x=(source/rms(source)*10**(level/20)).astype('float32')
  parts.append(f'<section><h2>Clip {i+1} · {level} dBFS RMS</h2><div class="grid">')
  # Common peak-safe gain; do not independently normalize away model loss.
  variants=[('Original',x)]
  for name,model in [('Previous',a.previous_model),('Revised',a.model)]:
   with tempfile.TemporaryDirectory(dir=a.output) as tmp:
    y=process(a.binary.resolve(),model.resolve(),x,48000,Path(tmp))[:,0]
   variants.append((name,y))
  gain=min(10**(18/20) if level==-38 else 1., .7/max(float(abs(y).max()) for _,y in variants))
  for name,y in variants:
   ref=x.astype('float64');out=y.astype('float64')
   alpha=float(np.dot(out,ref)/np.dot(ref,ref))
   error=rms(out-ref)/rms(ref)
   sdr=20*math.log10(rms(alpha*ref)/rms(out-alpha*ref))
   change=20*math.log10(max(abs(alpha),1e-12))
   passed=abs(change)<=criteria['max_absolute_gain_db'] and error<=criteria['max_relative_waveform_error'] and sdr>=criteria['min_si_sdr_db']
   metric=dict(clip=i,source=row['path'],input_rms_dbfs=level,method=name,gain_db=change,relative_waveform_error=error,si_sdr_db=sdr,passed=passed,samples=len(y),peak=float(abs(y).max()))
   results.append(metric)
   stem=f'{i}_{level}_{name.lower()}'
   sf.write(a.output/(stem+'_raw.wav'),y,48000,subtype='FLOAT')
   sf.write(a.output/(stem+'.wav'),y*gain,48000,subtype='PCM_24')
   parts.append(f'<div class="card"><strong>{name}</strong><audio controls preload="none" src="{stem}.wav"></audio><p>Gain {change:.2f} dB · Error {100*error:.1f}% · SI-SDR {sdr:.1f} dB · {"PASS" if passed else "FAIL"}</p></div>')
  parts.append('</div></section>')
  print(json.dumps(results[-1]),flush=True)
summary={}
for name in ('Previous','Revised'):
 r=[x for x in results if x['method']==name]
 summary[name]=dict(n=len(r),passed=sum(x['passed'] for x in r),mean_gain_db=float(np.mean([x['gain_db'] for x in r])),max_absolute_gain_db=max(abs(x['gain_db']) for x in r),mean_relative_waveform_error=float(np.mean([x['relative_waveform_error'] for x in r])),max_relative_waveform_error=max(x['relative_waveform_error'] for x in r),mean_si_sdr_db=float(np.mean([x['si_sdr_db'] for x in r])),min_si_sdr_db=min(x['si_sdr_db'] for x in r))
summary.update(split=a.split,unique_clips=len(selected),criteria=criteria)
(a.output/'metrics.json').write_text(json.dumps(results,indent=2))
(a.output/'summary.json').write_text(json.dumps(summary,indent=2))
(a.output/'sources.json').write_text(json.dumps(selected,indent=2))
parts.append('<p><a href="summary.json">Summary</a> · <a href="metrics.json">Measurements</a> · <a href="sources.json">Sources</a></p></html>')
(a.output/'report.html').write_text('\n'.join(parts))
print(json.dumps(summary,indent=2))
