"""Render native spectral-strength previews and attach an offline report control.

All 21 settings are independently synthesized from z * exp(s * log_gain).
Analysis/prediction are shared by the native grid renderer, never output blends.
Receipts allow interrupted renders to resume only with identical dependencies.
"""
import argparse
import hashlib
import html
import json
import math
import os
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

import numpy as np
import soundfile as sf
from scipy.signal import resample_poly


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def read48(path):
    x, rate = sf.read(path, dtype='float32', always_2d=True)
    if rate != 48000:
        g = math.gcd(rate, 48000)
        x = resample_poly(x, 48000//g, rate//g, axis=0).astype('float32')
    return x


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--trial-root', type=Path, required=True)
    p.add_argument('--binary', type=Path, default=Path(__file__).resolve().parents[2]/'build/jcut_speech_restore')
    a = p.parse_args()
    base = a.trial_root.resolve()
    analysis = base/'analysis'
    directories = [analysis/f'jcut_loiacono_{name}_20261122' for name in ('4096', 'nonspeech', 'preserving')]
    latest = directories[-1]
    modelroot = Path('/mnt/DNA/audio-processing/jcut-speech')
    models = [modelroot/name/'jcut_speech' for name in ('loiacono-v2-20261122', 'loiacono-nonspeech-v4-20261122', 'loiacono-balanced-v6-20261122')]
    destination = analysis/'strength-previews'
    destination.mkdir(exist_ok=True)
    reports = [d/'report.html' for d in directories] + [latest/'clean/report.html', latest/'suppression/report.html', directories[1]/'suppression/report.html']
    specs, aliases = {}, {}

    def add(alias, source, model, gain, previous):
        spec = dict(source=str(source.resolve()), model=str(model.resolve()), gain=float(gain), previous=str(previous.resolve()))
        key = hashlib.sha256(json.dumps(spec, sort_keys=True).encode()).hexdigest()[:20]
        specs[key] = spec
        aliases[str(alias.resolve())] = key

    for row in json.loads((latest/'source-controls/provenance.json').read_text()):
        for model, variant in zip(models, row['variants'][1:]):
            add(Path(variant['audition']), Path(row['input']), model, row['common_playback_gain'], Path(variant['source_file']))
    for source in sorted((latest/'clean').glob('*_original_raw.wav')):
        audition = Path(str(source).replace('_raw.wav', '.wav'))
        raw, listening = read48(source), read48(audition)
        gain = float(np.sum(raw.astype('float64')*listening)/np.sum(raw.astype('float64')**2))
        for method, model in zip(('previous', 'revised'), models[1:]):
            alias = Path(str(audition).replace('_original.wav', f'_{method}.wav'))
            add(alias, source, model, gain, alias.with_name(alias.stem+'_raw.wav'))
    trials = {t['id']:t for t in json.loads((analysis/'trials.json').read_text())}
    for i, directory in enumerate(directories):
        rows = json.loads((directory/'listening.json').read_text())
        for row in rows:
            method = row['method']
            if not ('JCut' in method or 'Loiacono' in method):
                continue
            revision = i-1 if method == 'Previous JCut model' else i
            original = next(r for r in rows if r['id'] == row['id'] and r['method'] == 'Original')
            add(directory/row['path'], base/trials[row['id']]['input'], models[revision],
                10**(original['gain_db']/20), directories[revision]/(row['id']+'.wav'))
    for revision, directory in ((2, latest/'suppression'), (1, directories[1]/'suppression')):
        metrics = json.loads((directory/'metrics.json').read_text())
        controls = [r for r in metrics if r['method'] == 'Input']
        for i, row in enumerate(controls):
            for method, model in (('previous', models[revision-1]), ('revised', models[revision])):
                add(directory/f'{i}_{method}_listen.wav', directory/f'{i}_input.wav', model,
                    1 if row['group'] == 'noise' else 10**(12/20), directory/f'{i}_{method}_raw.wav')

    binary_hash = digest(a.binary)
    code_hash = digest(__file__)
    model_hashes = {str(m): {suffix:digest(str(m)+suffix) for suffix in
                    ('.meta', '.param', '.bin', '.analysis.param', '.analysis.bin', '.synthesis.param', '.synthesis.bin')} for m in models}
    receipts = {}
    for index, (key, spec) in enumerate(specs.items()):
        output = destination/key
        output.mkdir(exist_ok=True)
        receipt = output/'receipt.json'
        fingerprint = dict(spec=spec, binary_sha256=binary_hash, renderer_sha256=code_hash,
                           input_sha256=digest(spec['source']), previous_sha256=digest(spec['previous']),
                           model_sha256=model_hashes[spec['model']], strength_mode='log_gain_before_synthesis', steps=21)
        if receipt.exists():
            saved = json.loads(receipt.read_text())
            if saved['fingerprint'] != fingerprint or any(digest(output/name) != h for name,h in saved['files'].items()):
                raise RuntimeError(f'Existing preview differs: {output}')
            receipts[key] = saved
            print(f'{index+1}/{len(specs)} reused {key}', flush=True)
            continue
        x = read48(spec['source'])
        rendered = np.empty((21, *x.shape), dtype='float32')
        with tempfile.TemporaryDirectory(dir=destination) as tmp:
            tmp = Path(tmp)
            for channel in range(x.shape[1]):
                inp, out = tmp/f'{channel}.in', tmp/f'{channel}.out'
                x[:, channel].astype('<f4').tofile(inp)
                result = subprocess.run([str(a.binary.resolve()), '--model', spec['model'], '--input', str(inp),
                                         '--output', str(out), '--strength-grid', '21'], capture_output=True, text=True)
                (output/f'channel-{channel}.log').write_text(result.stdout+result.stderr)
                result.check_returncode()
                if 'backend=Vulkan' not in result.stderr:
                    raise RuntimeError('Expected explicit Vulkan backend')
                for step in range(21):
                    rendered[step, :, channel] = np.fromfile(str(out)+f'.{step}', dtype='<f4')
        previous = read48(spec['previous'])
        identity_error = float(abs(rendered[0]-x).max())
        full_error = float(abs(rendered[-1]-previous).max())
        if not np.isfinite(rendered).all() or identity_error > 5e-5 or full_error > 5e-5:
            raise RuntimeError(f'Endpoint check failed: identity={identity_error}, full={full_error}')
        midpoint_vs_crossfade = float(np.sqrt(np.mean((rendered[10]-(rendered[0]+rendered[20])*.5)**2)))
        peak = float(abs(rendered).max())*spec['gain']
        if peak >= .99:
            raise RuntimeError(f'Common playback gain would clip: {key}, {peak}')
        for step, samples in enumerate(rendered):
            sf.write(output/f'{step}.wav', samples*spec['gain'], 48000, subtype='PCM_24')
        saved = dict(fingerprint=fingerprint, samples=len(x), channels=x.shape[1],
                     unity_max_error=identity_error, full_model_max_error=full_error,
                     midpoint_vs_waveform_crossfade_rms=midpoint_vs_crossfade, all_strengths_peak=peak,
                     files={f'{i}.wav':digest(output/f'{i}.wav') for i in range(21)})
        receipt.write_text(json.dumps(saved, indent=2))
        receipts[key] = saved
        print(f'{index+1}/{len(specs)} rendered {key} identity={identity_error:.2g} full={full_error:.2g}', flush=True)

    shutil.copyfile(Path(__file__).with_suffix('.js'), destination/'strength_review.js')
    for report in reports:
        text = report.read_text()
        relative = lambda path: html.escape(os.path.relpath(path, report.parent), quote=True)
        count = [0]

        def player(match):
            tag = match.group(0)
            original = re.search(r'data-strength-original="([^"]+)"', tag) or re.search(r'src="([^"]+)"', tag)
            if original is None:
                return tag
            source = (report.parent/html.unescape(original.group(1))).resolve()
            if str(source) not in aliases:
                return tag
            key = aliases[str(source)]
            tag = re.sub(r' (?:src|data-strength-base|data-strength-original|data-strength)="[^"]*"', '', tag)
            count[0] += 1
            return tag[:-1] + f' src="{relative(destination/key/"20.wav")}" data-strength-base="{relative(destination/key)}" data-strength="1.00" data-strength-original="{relative(source)}">'

        text = re.sub(r'<audio\b[^>]*>', player, text)
        panel = ('<section id="strength-control" style="position:sticky;top:0;z-index:10;padding:16px;background:#eef6ff;border:2px solid #286397;box-shadow:0 3px 12px #0002">'
                 '<label for="reconstruction-strength"><strong>Reconstruction strength</strong></label> '
                 '<output id="reconstruction-strength-value" for="reconstruction-strength">1.00</output>'
                 '<input id="reconstruction-strength" type="range" min="0" max="1" step="0.05" value="1" style="display:block;width:100%;margin:12px 0" aria-describedby="strength-help">'
                 '<div style="display:flex;justify-content:space-between"><span>0 · unity reconstruction</span><span>1 · full learned correction</span></div>'
                 '<p id="strength-help">Each 0.05 step is resynthesized with the selected spectral correction. Applies to all Loiacono model players on this page. Original and other reference players stay fixed. Playback gain stays fixed across strengths.</p>'
                 '<p id="reconstruction-strength-status" role="status">Enable JavaScript to adjust strength. Current audio is full reconstruction (1.00).</p>'
                 '<details><summary>How strength works</summary><p>Corrected coefficients = original coefficients × exp(strength × smoothed model log-gain). Phase is retained. Every preview runs the dual-bank synthesis; 0 is a unity-gain transform round trip, subject to numerical reconstruction error. Scores below describe strength 1.00. Phone model previews now share the original player’s gain; other reference methods retain their existing loudness matching.</p></details></section><!-- strength-control -->')
        pattern = r'<section id="strength-control".*?</section><!-- strength-control -->'
        if re.search(pattern, text, re.S):
            text = re.sub(pattern, lambda _:panel, text, flags=re.S)
        else:
            text = text.replace('</h1>', '</h1>'+panel, 1)
        text = re.sub(r'<script id="strength-script"[^>]*></script>', '', text)
        script = f'<script id="strength-script" src="{relative(destination/"strength_review.js")}"></script>'
        text = text.replace('</html>', script+'</html>') if '</html>' in text else text+script
        text = text.replace('All listening variants below are independently verified at a common loudness target, with at least 3 dB peak headroom.',
                            'Loiacono previews use the original player’s fixed gain at every reconstruction strength. Other listening references retain their original loudness matching.')
        text = text.replace('Existing measured outputs are reused; no models were rerun.',
                            'The full-strength measurements are retained. Strength previews were resynthesized from the same inputs and checkpoints.')
        temporary = report.with_suffix('.html.tmp')
        temporary.write_text(text)
        temporary.replace(report)
        print(f'Updated {report}: {count[0]} adjustable players', flush=True)
    manifest = dict(semantics='z * exp(strength * smooth_log_gain); independent native resynthesis at all 21 strengths',
                    aliases=aliases, renders=receipts, reports=[str(r) for r in reports])
    (destination/'manifest.json').write_text(json.dumps(manifest, indent=2))
    print(json.dumps(dict(renders=len(receipts), aliases=len(aliases), reports=len(reports))), flush=True)


if __name__ == '__main__':
    main()
