"""Expose existing undegraded-source tests; never rerun inference or normalize separately."""
import argparse,hashlib,html,json,os,re
from pathlib import Path
import numpy as np
import soundfile as sf

p=argparse.ArgumentParser()
p.add_argument('--trial-root',type=Path,required=True)
a=p.parse_args();base=a.trial_root.resolve()
latest=base/'analysis/jcut_loiacono_preserving_20261122'
models=[('Original Loiacono model (v2)',base/'analysis/jcut_loiacono_4096_20261122'),('Aggressive nonspeech model (v4)',base/'analysis/jcut_loiacono_nonspeech_20261122'),('Speech-preserving model (v6)',latest)]
assets=latest/'source-controls';assets.mkdir(exist_ok=True)
trials=[t for t in json.loads((base/'analysis/trials.json').read_text()) if t['group']=='clean_control' and t['id'].startswith('techunity_test_')]
records=[]
for t in trials:
 src=base/t['input'];row=t['reference_clip']
 if hashlib.sha256(src.read_bytes()).hexdigest()!=t['sha256']:raise RuntimeError('Source input changed')
 original,sr=sf.read(src,dtype='float32');reference,ref_sr=sf.read(row['path'],dtype='float32')
 if sr!=ref_sr or not np.array_equal(original,reference[:len(original)]):raise RuntimeError('Input is not the unchanged source excerpt')
 variants=[('Original source · no model',src,original,sr,None)]
 for label,d in models:
  path=d/(t['id']+'.wav');metric=next(r for r in json.loads((d/'metrics.json').read_text()) if r['id']==t['id'])
  if hashlib.sha256(path.read_bytes()).hexdigest()!=metric['sha256']:raise RuntimeError('Cached output changed')
  x,rate=sf.read(path,dtype='float32')
  if not np.isfinite(x).all() or abs(len(x)/rate-len(original)/sr)>1e-6:raise RuntimeError('Invalid cached output')
  variants.append((label,path,x,rate,metric))
 gain=min(1.,.7/max(float(abs(x).max()) for _,_,x,_,_ in variants))
 result={'id':t['id'],'source':row,'input':str(src),'input_sha256':t['sha256'],'common_playback_gain':gain,'variants':[]}
 for i,(label,path,x,rate,metric) in enumerate(variants):
  dest=assets/(t['id']+f'_{i}.wav')
  if not dest.exists():sf.write(dest,x*gain,rate,subtype='PCM_24')
  result['variants'].append({'label':label,'source_file':str(path),'source_sha256':hashlib.sha256(path.read_bytes()).hexdigest(),'audition':str(dest),'audition_sha256':hashlib.sha256(dest.read_bytes()).hexdigest(),'sample_rate':rate,'metrics':metric})
 records.append(result)
(assets/'provenance.json').write_text(json.dumps(records,indent=2))
clean=(latest/'clean/report.html').read_text()
sections='\n'.join(re.findall(r'<section>.*?</section>',clean,flags=re.S))
if len(re.findall(r'<section>',sections))!=24:raise RuntimeError('Expected all 24 clean test cases')
summary=json.loads((latest/'clean/summary.json').read_text())
for _,directory in models:
 report=directory/'report.html';text=report.read_text()
 def relative(path):return html.escape(os.path.relpath(path,directory),quote=True)
 parts=['<section id="source-pass-through"><h2>Original source: pass-through tests</h2><p>These are undegraded excerpts from <strong>20260620_techunity.wav</strong>, at their recorded input level. No synthetic noise, EQ, or input level normalization was added. The learned model should preserve good speech; this is separate from a unity-gain transform identity check and can reveal model-induced damage. Processing resamples to 48 kHz.</p><p>Each row uses one common playback gain across the source and all model revisions, with peak headroom. Outputs are not independently loudness-matched. Existing measured outputs are reused; no models were rerun.</p>']
 for record in records:
  source=record['source'];start=source['start_seconds'];stamp=f'{int(start//60)}:{start%60:06.3f}'
  parts.append('<h3>'+html.escape(record['id'])+' · source '+stamp+'–'+f'{int((start+4)//60)}:{(start+4)%60:06.3f}'+'</h3><div class="grid">')
  for v in record['variants']:
   metric=v['metrics'];detail='Unprocessed source excerpt' if metric is None else f'STOI {metric["stoi"]:.3f} · SI-SDR {metric["si_sdr_db"]:.1f} dB'
   parts.append('<div class="card"><strong>'+html.escape(v['label'])+'</strong><audio controls preload="none" src="'+relative(Path(v['audition']))+'"></audio><p>'+detail+'</p></div>')
  parts.append('</div>')
 rebased=re.sub(r'src="([^"]+)"',lambda m:'src="'+relative(latest/'clean'/m.group(1))+'"',sections)
 parts.append('<h3>Additional normal/quiet source controls</h3><p>The same source recording also supplied 12 other test clips, each tested at −20 and −38 dBFS RMS without added corruption. These are level-adjusted preservation controls. The speech-preserving model passed '+str(summary['Revised']['passed'])+'/'+str(summary['Revised']['n'])+' cases; the remaining eight fail the declared strict thresholds.</p><details><summary>Show all 24 cases, including failures · original / aggressive / speech-preserving</summary><p>Each row uses identical playback gain. Pass requires gain within ±0.5 dB, waveform error ≤8%, and SI-SDR ≥25 dB.</p>'+rebased+'</details><p><a href="'+relative(latest/'clean/report.html')+'">Open the expanded clean-source review</a> · <a href="'+relative(assets/'provenance.json')+'">Original-level source and output provenance</a></p></section><!-- source-pass-through -->')
 block='\n'.join(parts)
 pattern=r'<section id="source-pass-through">.*?</section><!-- source-pass-through -->'
 if re.search(pattern,text,re.S):text=re.sub(pattern,lambda _:block,text,flags=re.S)
 else:
  h1=re.search(r'</h1>',text)
  if h1 is None:raise RuntimeError('Missing report heading')
  text=text[:h1.end()]+'\n'+block+'\n'+text[h1.end():]
 report.write_text(text)
print(json.dumps({'reports_updated':3,'original_level_source_controls':len(records),'models_per_source':3,'additional_clip_level_cases':24,'inference_rerun':False}))
