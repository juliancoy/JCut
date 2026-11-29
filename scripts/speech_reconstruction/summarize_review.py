"""Attach measured tradeoffs and optional ASR transcripts to a completed review."""
import argparse
import html
import json
import re
from pathlib import Path


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--output', type=Path, required=True)
    args = p.parse_args()
    controls = json.loads((args.output/'suppression/metrics.json').read_text())
    comparisons = json.loads((args.output/'comparison.json').read_text())
    mean = lambda rows, key: sum(r[key] for r in rows)/len(rows)
    summary = {}
    for method in ('Previous', 'Revised'):
        noise = [r for r in controls if r['method']==method and r['group']=='noise']
        speech = [r for r in controls if r['method']==method and r['group']=='speech']
        mixture = [r for r in controls if r['method']==method and r['group']=='mixture']
        summary[method] = dict(noise_attenuation_db={r['control']:-r['level_change_db'] for r in noise},
            quiet_speech_gain_db=mean(speech, 'speech_gain_db'),
            quiet_speech_si_sdr_db=mean(speech, 'speech_si_sdr_db'),
            pause_attenuation_db=mean(mixture, 'pause_attenuation_db'),
            mixture_speech_si_sdr_db=mean(mixture, 'speech_si_sdr_db'))
        metric_method = 'previous_jcut_loiacono' if method=='Previous' else 'jcut_loiacono_4096_vulkan'
        for group in ('paired_synthetic','clean_control'):
            summary[method][group] = next(r for r in comparisons if r['method']==metric_method and r['group']==group)
    summary['limitations'] = [
        'Single reference event, time-disjoint rather than speaker/event-disjoint controls.',
        'Fixed synthetic diagnostics are reused across development iterations; not an independent final benchmark.',
        'Nonspeech labels are automatic and imperfect.',
        'No human listening score or verified transcript is claimed.',
        'Stronger noise attenuation does not establish an overall restoration quality improvement.']
    (args.output/'summary.json').write_text(json.dumps(summary, indent=2))
    old, new = summary['Previous'], summary['Revised']
    parts = ['<section id="nonspeech-results"><h2>Measured tradeoffs</h2>',
             '<p><strong>Experimental: stronger suppression, with measurable speech distortion.</strong> The training fix adds actual noise-only inputs and real nonspeech examples. Level-normalized features and wider context reduce the tendency to mistake a quiet voice for noise.</p>',
             '<table><tr><th>Control</th><th>Previous attenuation</th><th>Revised attenuation</th></tr>']
    for name, value in new['noise_attenuation_db'].items():
        parts.append(f'<tr><td>{html.escape(name)}</td><td>{old["noise_attenuation_db"][name]:.1f} dB</td><td>{value:.1f} dB</td></tr>')
    parts.append('</table>')
    parts.append(f'<p>Quiet clean speech: average gain {new["quiet_speech_gain_db"]:.1f} dB; SI-SDR {old["quiet_speech_si_sdr_db"]:.1f} → {new["quiet_speech_si_sdr_db"]:.1f} dB (higher is better). Quiet speech mixed with background: SI-SDR {old["mixture_speech_si_sdr_db"]:.1f} → {new["mixture_speech_si_sdr_db"]:.1f} dB, with {new["pause_attenuation_db"]:.1f} dB average suppression during pauses.</p>')
    parts.append(f'<p>On the three legacy synthetic phone clips, STOI falls from {old["paired_synthetic"]["stoi"]:.3f} to {new["paired_synthetic"]["stoi"]:.3f}. These clips include severe bandwidth loss and echoes. The model suppresses more background, but the result is not an overall quality win. Review consonants, voice tone, and the quiet question before using it on a full recording.</p>')
    parts.append('<p><a href="suppression/report.html">Listen to fixed-gain controls</a> · <a href="summary.json">Summary measurements and limitations</a>. Original clips and earlier model files are retained.</p>')
    recognition = args.output/'recognition.jsonl'
    if recognition.exists():
        rows = [json.loads(s) for s in recognition.read_text().splitlines()]
        if len(rows) != 18:
            raise RuntimeError('ASR comparison incomplete')
        parts.append('<details><summary>Offline ASR consistency check</summary><p>These are machine transcripts, not verified truth or a word-error-rate measurement.</p>')
        for clip in dict.fromkeys(r['id'] for r in rows):
            parts.append('<h3>'+html.escape(clip)+'</h3>')
            for row in rows:
                if row['id']==clip:
                    parts.append('<p><strong>'+html.escape(row['method'])+':</strong> '+html.escape(row['text'])+'</p>')
        parts.append('</details>')
    parts.append('</section><!-- nonspeech-results -->')
    notice = '\n'.join(parts)
    report = args.output/'report.html'
    text = report.read_text()
    if '<section id="nonspeech-results">' in text:
        text = re.sub(r'<section id="nonspeech-results">.*?</section><!-- nonspeech-results -->', lambda _:notice, text, flags=re.S)
    else:
        text = text.replace('<section><h2>', notice+'\n<section><h2>', 1)
    report.write_text(text)


if __name__ == '__main__':
    main()
