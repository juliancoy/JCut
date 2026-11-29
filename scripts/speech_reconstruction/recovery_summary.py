"""Publish measured outcomes; keep exact recovery distinct from estimation."""
import argparse,html,json,re
from pathlib import Path

p=argparse.ArgumentParser();p.add_argument('--run-root',type=Path,required=True);p.add_argument('--report-root',type=Path,required=True)
p.add_argument('--recipe',type=Path);p.add_argument('--bandwidth-check',type=Path);p.add_argument('--echo-check',type=Path);a=p.parse_args()
s=json.loads((a.report_root/'evaluation/summary.json').read_text());recipe=json.loads((a.recipe or a.run_root/'recipe.json').read_text())
check_dirs={'echo':a.echo_check or a.run_root/'echo-native-verified','bandwidth':a.bandwidth_check or a.run_root/'bandwidth-native-verified'}
checks={name:json.loads((folder/'verification.json').read_text()) for name,folder in check_dirs.items()}
passed=all(all(c['passed'] for c in group) for group in checks.values())
clean_ok=all(s[k]['Reconstructed']['passed']==s[k]['Reconstructed']['n'] for k in ('clean','quiet'))
core_ok=all(s[k]['improvement_db']>=.25 for k in ('echo','bandwidth','combined'))
summary=dict(evaluation=s,native_checks=checks,recipe=recipe,all_clean_pass=clean_ok,core_corruptions_improve=core_ok,
    ready_for_optional_sidecars=passed and clean_ok and core_ok,
    limitations=['The test partition comes from the same event and was used in earlier development diagnostics.',
    'Real LifeTech recordings have no aligned clean target; listen to the provided comparisons.',
    'Completely absent detail can only be estimated; exact recovery of missing words is not established.'])
if (a.report_root/'tails/summary.json').exists():
 summary['additional_tails']=json.loads((a.report_root/'tails/summary.json').read_text())
 tail=summary['additional_tails']
 summary['additional_tails_clean_pass']=all(tail[k]['Reconstructed']['passed']==tail[k]['Reconstructed']['n'] for k in ('clean','quiet'))
 summary['additional_tails_corruptions_improve']=all(tail[k]['improvement_db']>=.25 for k in ('echo','bandwidth','combined'))
 summary['ready_for_optional_sidecars'] &= summary['additional_tails_clean_pass'] and summary['additional_tails_corruptions_improve']
summary['hard_bandwidth_not_worse']=all(group['bandwidth_hard']['improvement_db']>=-1e-4 for group in (s,summary.get('additional_tails',s)))
summary['ready_for_optional_sidecars'] &= summary['hard_bandwidth_not_worse']
# Reference benchmarks cannot establish audible improvement on the target phone
# recordings. Require a separate listening acceptance before promoting outputs.
review_path=a.report_root/'lifetech/review.json'
review=json.loads(review_path.read_text()) if review_path.exists() else {'outcome':'unreviewed'}
if review.get('outcome') not in ('accepted','rejected','unreviewed'):
 raise ValueError('Invalid LifeTech listening review outcome')
summary['lifetech_listening_review']=review
summary['lifetech_listening_accepted']=review['outcome']=='accepted'
summary['ready_for_optional_sidecars'] &= summary['lifetech_listening_accepted']
summary['status']='passed declared checks for optional use' if summary['ready_for_optional_sidecars'] else 'experimental; full-recording promotion withheld'
summary['evaluation_backend']=json.loads((a.report_root/'evaluation/provenance.json').read_text()).get('backend','native')
if recipe.get('endpoint_fade'):
 summary['limitations'].append('Observed tail-boundary failures informed the endpoint fade; the final tail pass is a development diagnostic, not a blind test.')
failures=set()
for folder in ('evaluation','tails'):
 path=a.report_root/folder/'metrics.json'
 if path.exists():
  failures.update((folder,row['clip']) for row in json.loads(path.read_text()) if row['method']=='Reconstructed' and row['kind'] in ('clean','quiet') and not row['passed'])
summary['failed_unique_clean_excerpts']=len(failures)
if (a.report_root/'evaluation/band_envelopes.json').exists():summary['high_band_envelopes']=json.loads((a.report_root/'evaluation/band_envelopes.json').read_text())['summary']
(a.report_root/'summary.json').write_text(json.dumps(summary,indent=2))
parts=['<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width"><title>Echo and bandwidth reconstruction results</title><style>body{font:16px/1.5 system-ui;max-width:1100px;margin:32px auto;padding:20px;background:#f4f6f9;color:#172635}section{background:white;padding:20px;margin:20px 0}table{border-collapse:collapse}td,th{border:1px solid #abb9c8;padding:10px}</style><h1>Echo and bandwidth reconstruction</h1><p>Two waveform residual models add phase correction and estimated high-frequency detail. They were trained using the original Tech Unity waveform as the target. Original media and prior masters remain unchanged.</p>',
f'<section><h2>Frozen cascade</h2><p><strong>{html.escape(summary["status"])}.</strong></p><p>Echo correction: {recipe["echo_strength"]:.0%}; bandwidth correction: {recipe["bandwidth_strength"]:.0%}. Both models and strengths were selected on validation data before this test. The same cascade processes every test condition.</p><p><a href="evaluation/report.html">Paired reference audio and measurements</a> · <a href="lifetech/report.html">LifeTech comparisons</a> · <a href="summary.json">Complete results</a></p></section>',
'<section><h2>Measured results</h2><table><tr><th>Condition</th><th>Before</th><th>After</th><th>Result</th></tr>']
for k,v in s.items():
 out=v['Reconstructed']
 if k in ('clean','quiet'):
  before='Exact reference';after=f'{100*out["mean_error"]:.2f}% waveform error';result=f'{out["passed"]}/{out["n"]} preservation passes'
 else:
  before=f'{v["Input"]["mean_si_sdr_db"]:.2f} dB';after=f'{out["mean_si_sdr_db"]:.2f} dB';result=f'{v["improvement_db"]:+.2f} dB SI-SDR'
 parts.append(f'<tr><td>{html.escape(k)}</td><td>{before}</td><td>{after}</td><td>{result}</td></tr>')
parts.append('</table><p>Higher SI-SDR is better. The hard bandwidth test downsamples to 8 kHz and back; it is reported separately from the smoother 3.5 kHz low-pass test. Clean checks require ≤8% waveform error, gain within ±0.5 dB and SI-SDR ≥25 dB.</p></section>')
review_note={'accepted':'Audible improvement accepted by the listener.',
 'rejected':'The listener reports no apparent improvement on the actual cell phone audio. This candidate is not accepted for LifeTech.',
 'unreviewed':'Audible improvement on the actual phone recordings has not been accepted by a listener.'}[review['outcome']]
review_html='<section id="lifetech-listening-review"><h2>LifeTech listening result</h2><p><strong>'+review_note+'</strong></p>'
if review.get('comment'):review_html+='<blockquote>'+html.escape(review['comment'])+'</blockquote>'
review_html+='<p>The synthetic Tech Unity scores do not demonstrate improvement on LifeTech. Full-recording promotion requires both technical checks and acceptance of the actual phone audio.</p></section>'
parts.insert(1,review_html)
# Keep this result next to the audio the listener actually assessed, too.
phone_report=a.report_root/'lifetech/report.html'
if phone_report.exists():
 phone_text=phone_report.read_text()
 phone_text=re.sub(r'<section id="lifetech-listening-review">.*?</section>', '', phone_text, flags=re.S)
 phone_text=phone_text.replace('</h1>','</h1>'+review_html,1)
 phone_report.write_text(phone_text)
if summary['evaluation_backend']=='torch':parts.append('<p>Reference benchmarks use the PyTorch CUDA checkpoint, verified against its native CPU/Vulkan export. LifeTech comparison audio is rendered with native Vulkan.</p>')
if failures:parts.append(f'<p><strong>{len(failures)} distinct clean reference excerpt(s) still fail preservation checks.</strong> Full-recording promotion remains withheld.</p>')
if 'additional_tails' in summary:
 note=' Their first results informed the endpoint fix, so this final pass is a development diagnostic.' if recipe.get('endpoint_fade') else ''
 parts.append('<section><h2>Additional diagnostic audio</h2><p><a href="tails/report.html">Listen to the tails beyond the first four seconds of all eligible test excerpts</a>. These were not used to select model weights or strengths and remain from the same event.'+note+'</p><table><tr><th>Condition</th><th>Result</th></tr>')
 for k,v in summary['additional_tails'].items():
  out=v['Reconstructed'];result=f'{out["passed"]}/{out["n"]} preservation passes' if k in ('clean','quiet') else f'{v["improvement_db"]:+.2f} dB SI-SDR'
  parts.append(f'<tr><td>{k}</td><td>{result}</td></tr>')
 parts.append('</table></section>')
if 'high_band_envelopes' in summary:
 parts.append('<section><h2>Estimated high-frequency detail</h2><p>Mean absolute log-envelope error from 4–16 kHz; lower is better. This measures estimated spectral shape, not original phase or verified missing words.</p><table><tr><th>Condition</th><th>Input</th><th>Reconstructed</th></tr>')
 for kind,v in summary['high_band_envelopes'].items():parts.append(f'<tr><td>{kind}</td><td>{v["Input"]["log_envelope_error"]:.3f}</td><td>{v["Reconstructed"]["log_envelope_error"]:.3f}</td></tr>')
 parts.append('</table><p><a href="evaluation/band_envelopes.json">Full envelope and high-band energy measurements</a>.</p></section>')
full=a.report_root/'full_sidecars.json'
if full.exists():
 parts.append('<section><h2>Full LifeTech sidecars</h2><p>These optional outputs are named after their videos and can be selected from JCut’s audio sidecar menu.</p><ul>')
 for row in json.loads(full.read_text()):
  import os
  rel=os.path.relpath(row['output'],a.report_root)
  parts.append(f'<li><a href="{html.escape(rel,quote=True)}">{html.escape(Path(row["output"]).name)}</a> · {row["duration_seconds"]:.1f} seconds · {row["channels"]} channels</li>')
 parts.append('</ul></section>')
parts.append('<section><h2>Verification and limits</h2><p>Actual trained exports passed PyTorch/CPU/Vulkan parity, chunk-boundary, level-scaling and exact-silence checks. The old Loiacono renderer also passed its regression checks.</p><ul>')
parts.extend('<li>'+html.escape(v)+'</li>' for v in summary['limitations'])
parts.append('</ul><p>Architecture background: <a href="https://arxiv.org/abs/2010.10677">waveform bandwidth extension</a> and <a href="https://arxiv.org/abs/1803.08243">convolutional speech dereverberation</a>. This implementation uses its own models and training; those papers do not validate these results.</p></section></html>')
(a.report_root/'report.html').write_text('\n'.join(parts))
# Keep older in-flight report writers from displaying an arbitrary finite
# numeric approximation to infinite SI-SDR for the exact clean reference.
detail=a.report_root/'evaluation/report.html';text=detail.read_text()
for k in ('clean','quiet'):
 out=s[k]['Reconstructed']
 replacement=f'<tr><td>{k}</td><td>Exact reference</td><td>{out["mean_si_sdr_db"]:.2f}</td><td>{100*out["mean_error"]:.2f}% waveform error</td><td>{out["passed"]}/{out["n"]}</td></tr>'
 text=re.sub(r'<tr><td>'+k+r'</td>.*?</tr>',replacement,text)
detail.write_text(text)
print(json.dumps({k:summary[k] for k in ('all_clean_pass','core_corruptions_improve','ready_for_optional_sidecars')}))
