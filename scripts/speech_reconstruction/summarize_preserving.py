"""Attach measured preservation and suppression changes without hiding tradeoffs."""
import argparse,html,json
from pathlib import Path

p=argparse.ArgumentParser()
p.add_argument('--output',type=Path,required=True)
p.add_argument('--training',type=Path,required=True)
a=p.parse_args()
controls=json.loads((a.output/'suppression/metrics.json').read_text())
comparison=json.loads((a.output/'comparison.json').read_text())
clean=json.loads((a.output/'clean/summary.json').read_text())
training=json.loads(a.training.read_text())
summary={'training':training,'clean':clean,'diagnostics':{},'noise_attenuation_db':{},'limitations':['One source event, not speaker- or event-disjoint validation.','Legacy synthetic diagnostics were reused during earlier development; not an independent final benchmark.','Screened speech and nonspeech labels are automatic and imperfect.','No human listening rating or verified transcript is claimed.','This is a phase-preserving gain model; it cannot invent missing words or fully recover missing frequency bands.']}
for label,method in [('Previous','previous_jcut_loiacono'),('Revised','jcut_loiacono_4096_vulkan')]:
 summary['diagnostics'][label]={r['group']:r for r in comparison if r['method']==method}
 summary['noise_attenuation_db'][label]={r['control']:-r['level_change_db'] for r in controls if r['method']==label and r['group']=='noise'}
 mixture=[r for r in controls if r['method']==label and r['group']=='mixture']
 summary['diagnostics'][label]['quiet_mixture']={key:sum(r[key] for r in mixture)/len(mixture) for key in ('speech_gain_db','speech_si_sdr_db','pause_attenuation_db')}
(a.output/'summary.json').write_text(json.dumps(summary,indent=2))
old,new=summary['diagnostics']['Previous'],summary['diagnostics']['Revised']
parts=['<section id="preservation-results"><h2>What changed</h2><p>Fine-tuned our existing Loiacono model with an uncorrupted speech copy on every training batch. The added objective penalizes relative waveform changes equally for normal and quiet voices. Checkpoint selection used validation data only. The transform, phase handling, and native Vulkan architecture are unchanged. These outputs use full model strength, without a dry mix or postprocessing gate.</p><h2>Measured comparison with the nonspeech model</h2><table><tr><th>Measure</th><th>Previous</th><th>Revised</th></tr>']
metrics=[('Clean controls passing all thresholds',f'{clean["Previous"]["passed"]}/{clean["Previous"]["n"]}',f'{clean["Revised"]["passed"]}/{clean["Revised"]["n"]}'),('Clean speech mean waveform error',f'{100*clean["Previous"]["mean_relative_waveform_error"]:.1f}%',f'{100*clean["Revised"]["mean_relative_waveform_error"]:.1f}%'),('Clean speech mean gain',f'{clean["Previous"]["mean_gain_db"]:.2f} dB',f'{clean["Revised"]["mean_gain_db"]:.2f} dB'),('Clean speech mean SI-SDR ↑',f'{clean["Previous"]["mean_si_sdr_db"]:.1f} dB',f'{clean["Revised"]["mean_si_sdr_db"]:.1f} dB'),('Legacy synthetic intelligibility (STOI) ↑',f'{old["paired_synthetic"]["stoi"]:.3f}',f'{new["paired_synthetic"]["stoi"]:.3f}'),('Legacy clean intelligibility (STOI) ↑',f'{old["clean_control"]["stoi"]:.3f}',f'{new["clean_control"]["stoi"]:.3f}'),('Quiet speech with background SI-SDR ↑',f'{old["quiet_mixture"]["speech_si_sdr_db"]:.1f} dB',f'{new["quiet_mixture"]["speech_si_sdr_db"]:.1f} dB')]
for title,previous,revised in metrics:parts.append(f'<tr><td>{title}</td><td>{previous}</td><td>{revised}</td></tr>')
parts.append('</table><h3>Noise attenuation</h3><p>Noise-only playback uses identical gain, so reduced volume remains audible. A preservation improvement can reduce suppression; the table shows both.</p><table><tr><th>Control</th><th>Previous attenuation</th><th>Revised attenuation</th></tr>')
for name,value in summary['noise_attenuation_db']['Revised'].items():
 previous=summary['noise_attenuation_db']['Previous'][name]
 parts.append(f'<tr><td>{html.escape(name)}</td><td>{previous:.1f} dB</td><td>{value:.1f} dB</td></tr>')
parts.append('</table><p>Clean controls use '+str(clean['unique_clips'])+' uniformly selected test clips at two levels. The other synthetic speech diagnostic still contains just three four-second clips. Neither establishes listening quality or general performance on other speakers and events.</p><p><a href="clean/report.html">Listen to good speech at normal and quiet levels</a> · <a href="suppression/report.html">Noise and speech-with-background controls</a> · <a href="summary.json">Full results</a></p></section>')
report=a.output/'report.html';text=report.read_text()
text=text.replace('<section><h2>','\n'.join(parts)+'\n<section><h2>',1)
report.write_text(text)
print(json.dumps({k:v for k,v in summary.items() if k not in ('training','limitations')},indent=2))
