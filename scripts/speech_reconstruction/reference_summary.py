"""Publish reference-first results with explicit failure and promotion criteria."""
import argparse,html,json
from pathlib import Path
import numpy as np
import soundfile as sf

p=argparse.ArgumentParser();p.add_argument('--run-root',type=Path,required=True);p.add_argument('--report-root',type=Path,required=True);a=p.parse_args()
r=a.report_root
training=json.loads((a.run_root/'model/training.json').read_text())
evaluation=json.loads((r/'evaluation/summary.json').read_text())
noise=json.loads((r/'suppression/metrics.json').read_text())
verification=json.loads((a.run_root/'model/verification.json').read_text())
original=json.loads((r/'failure_audit/audit.json').read_text())
rows=json.loads((r/'evaluation/protocol.json').read_text())['sources']
metrics=json.loads((r/'evaluation/metrics.json').read_text())
old_paths={entry['reference']['path'] for entry in original['results']}
old_indices={i+1 for i,row in enumerate(rows) if row['path'] in old_paths}
local_damage=[]
for entry in original['results']:
 if entry['passed']:continue
 index=next(i+1 for i,row in enumerate(rows) if row['path']==entry['reference']['path'])
 start=round((entry['worst_active_250ms_source_seconds']-entry['reference']['start_seconds'])*48000)
 audio={}
 for label in ('Reference','v6','Candidate'):
  record=next(m for m in metrics if m['clip']==index and m['kind']=='recorded' and m['method']==label)
  x,sr=sf.read(r/'evaluation'/record['raw_file']);assert sr==48000
  audio[label]=x[start:start+12000]
 ref=audio['Reference'];assert len(ref)==12000
 errors={label:float(np.linalg.norm(audio[label]-ref)/max(np.linalg.norm(ref),1e-12)) for label in ('v6','Candidate')}
 local_damage.append(dict(clip=index,source_seconds=entry['worst_active_250ms_source_seconds'],relative_error=errors))
legacy={label:dict(n=0,passed=0) for label in ('v6','Candidate')}
for row in metrics:
 if row['clip'] in old_indices and row['kind'] in ('recorded','quiet') and row['method'] in legacy:
  legacy[row['method']]['n']+=1;legacy[row['method']]['passed']+=row['passed']
noise_summary={}
for row in noise:
 if row['group']=='noise' and row['method'] in ('Previous','Revised'):
  noise_summary.setdefault(row['control'],{})[row['method']]=-row['level_change_db']
clean_ok=all(evaluation[k]['Candidate']['passed']==evaluation[k]['Candidate']['n'] for k in ('recorded','quiet'))
paired_ok=all(evaluation[k]['Candidate']['mean_si_sdr_db']>=evaluation[k]['Input']['mean_si_sdr_db'] for k in ('noise','hum','echo','bandwidth'))
noise_ok=all(v['Revised']>=v['Previous']-1. for v in noise_summary.values())
ready=clean_ok and paired_ok and noise_ok and training['best_step']>0
summary=dict(status='candidate passed declared promotion gates' if ready else 'experimental; full-recording promotion withheld',
 reference=str(rows[0]['source']),training=training,legacy_subset=legacy,previous_failure_windows=local_damage,evaluation=evaluation,noise_attenuation_db=noise_summary,
 native_verification=verification,promotion_gates=dict(all_clean_cases_pass=clean_ok,paired_sdr_not_worse_than_input=paired_ok,noise_within_1db_of_v6=noise_ok),
 ready_for_full_recording_render=ready,
 limitations=['Same event; no independent speaker/event generalization established.','Some test excerpts have been reused for development.','Synthetic echo and bandwidth tests are not proof of real-phone restoration.','No human-verified word-error rate or subjective listening result.','The model retains input phase and cannot recover fully missing words or arbitrary frequency content.'])
(r/'summary.json').write_text(json.dumps(summary,indent=2))
esc=html.escape
parts=['<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width"><title>Tech Unity reference-first restoration</title><style>body{font:16px/1.5 system-ui;max-width:1100px;margin:32px auto;padding:20px;background:#f4f6f9;color:#172635}section{padding:20px;background:white;margin:20px 0}td,th{padding:9px;border:1px solid #bac4cf}table{border-collapse:collapse}h1{line-height:1.2}</style><h1>Tech Unity is the ground truth</h1><p>The original recording is the authoritative waveform. Reference samples were checked directly against the original; no denoising, EQ, mastering, voice substitution, or inferred transcript changes the targets.</p>',f'<section><h2>Result</h2><p><strong>{esc(summary["status"])}.</strong></p><p>The revision adds a loss for brief local speech damage. It uses the same native Vulkan model architecture at full correction strength, without a dry mix or a file-specific bypass. Checkpoint step {training["best_step"]} of {training["steps"]} was selected using validation only.</p><p><a href="failure_audit/report.html">Where the previous model damaged the reference</a> · <a href="evaluation/report.html">Listen to all 47 reference excerpts and controlled corruptions</a> · <a href="suppression/report.html">Noise and speech-with-background checks</a> · <a href="lifetech/report.html">LifeTech listening comparisons</a></p></section>']
parts.append('<section><h2>Speech preservation</h2><table><tr><th>Check</th><th>Previous v6</th><th>Reference-first candidate</th></tr>')
for k,label in [('recorded','All 47 excerpts at recorded level'),('quiet','All 47 excerpts at quiet level')]:
 old,new=evaluation[k]['v6'],evaluation[k]['Candidate']
 parts.append(f'<tr><td>{label}: clean thresholds passed</td><td>{old["passed"]}/{old["n"]}</td><td>{new["passed"]}/{new["n"]}</td></tr><tr><td>{label}: mean waveform error</td><td>{100*old["mean_error"]:.2f}%</td><td>{100*new["mean_error"]:.2f}%</td></tr>')
parts.append(f'<tr><td>Previously audited 12 excerpts at recorded and quiet levels</td><td>{legacy["v6"]["passed"]}/{legacy["v6"]["n"]}</td><td>{legacy["Candidate"]["passed"]}/{legacy["Candidate"]["n"]}</td></tr></table><p>Pass requires gain within ±0.5 dB, waveform error ≤8%, and SI-SDR ≥25 dB. This is an engineering check, not a human listening judgment.</p></section>')
parts.append('<section><h2>Previously identified damage intervals</h2><p>The same 250 ms intervals identified in the earlier failure audit, measured on fresh renders. These are source times, not verified word boundaries.</p><table><tr><th>Source time</th><th>v6 waveform error</th><th>Candidate waveform error</th></tr>')
for window in local_damage:
 t=window['source_seconds'];e=window['relative_error']
 parts.append(f'<tr><td>{int(t//60):02d}:{t%60:06.3f}</td><td>{100*e["v6"]:.1f}%</td><td>{100*e["Candidate"]:.1f}%</td></tr>')
parts.append('</table></section>')
parts.append('<section><h2>Restoration of deliberately degraded reference audio</h2><p>Higher SI-SDR is better; the target is always the original Tech Unity waveform.</p><table><tr><th>Corruption</th><th>Untreated input</th><th>v6</th><th>Candidate</th></tr>')
for k in ('noise','hum','echo','bandwidth'):
 v=evaluation[k];parts.append(f'<tr><td>{k}</td><td>{v["Input"]["mean_si_sdr_db"]:.2f} dB</td><td>{v["v6"]["mean_si_sdr_db"]:.2f} dB</td><td>{v["Candidate"]["mean_si_sdr_db"]:.2f} dB</td></tr>')
parts.append('</table></section><section><h2>Noise attenuation</h2><table><tr><th>Control</th><th>v6</th><th>Candidate</th></tr>')
for k,v in noise_summary.items():parts.append(f'<tr><td>{esc(k)}</td><td>{v["Previous"]:.2f} dB</td><td>{v["Revised"]:.2f} dB</td></tr>')
parts.append('</table><p>Noise-only players use the same playback gain. A quieter output is not accepted as evidence of speech preservation.</p></section><section><h2>Limits and provenance</h2><ul>')
parts.extend('<li>'+esc(s)+'</li>' for s in summary['limitations'])
parts.append('</ul><p>The high-preservation-weight pilot was rejected on validation because it weakened suppression and restoration too much. The selected run used weight 0.1 and retained the predeclared validation guards. Original media and prior masters are unchanged.</p><p><a href="summary.json">Complete results</a> · <a href="evaluation/provenance.json">Native renderer and model hashes</a> · <a href="evaluation/protocol.json">Evaluation protocol</a></p></section></html>')
(r/'report.html').write_text('\n'.join(parts));print(json.dumps({k:v for k,v in summary.items() if k in ('status','legacy_subset','promotion_gates','ready_for_full_recording_render')},indent=2))
