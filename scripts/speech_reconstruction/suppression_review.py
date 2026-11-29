"""Fixed-gain noise/quiet-speech controls for two native Vulkan checkpoints.

Noise-only attenuation alone can be gamed by muting everything, so always
report quiet clean speech and speech with pauses alongside it. No test scores
are used to select checkpoints. These limited controls are not listening ratings.
"""
import argparse
import hashlib
import html
import json
import math
import tempfile
from pathlib import Path

import numpy as np
import soundfile as sf
from scipy.signal import resample_poly
from process import process


def rms(x):
    return max(float(np.sqrt(np.mean(np.asarray(x, dtype='float64')**2))), 1e-12)


def db_ratio(a, b):
    return 20*math.log10(rms(a)/rms(b))


def read(row):
    path = Path(row['path'])
    if hashlib.sha256(path.read_bytes()).hexdigest() != row['sha256']:
        raise RuntimeError('Control source hash mismatch')
    x, sr = sf.read(path, dtype='float32', always_2d=True)
    x = x.mean(-1)
    g = math.gcd(sr, 48000)
    return resample_poly(x, 48000//g, sr//g) if sr != 48000 else x


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--binary', type=Path, required=True)
    p.add_argument('--model', type=Path, required=True)
    p.add_argument('--previous-model', type=Path, required=True)
    p.add_argument('--speech-manifest', type=Path, required=True)
    p.add_argument('--noise-manifest', type=Path, required=True)
    p.add_argument('--split', choices=('validation', 'test'), default='test')
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--previous-review', type=Path, help='Reuse identical prior controls after verifying input and model hashes')
    args = p.parse_args()
    if args.previous_review:
        provenance=json.loads((args.previous_review.parent/'model_provenance.json').read_text())
        for suffix, digest in provenance['artifacts'].items():
            if hashlib.sha256(Path(str(args.previous_model)+suffix).read_bytes()).hexdigest()!=digest:
                raise RuntimeError('Cached control checkpoint mismatch')
        if hashlib.sha256(args.binary.read_bytes()).hexdigest()!=provenance['binary_sha256']:
            raise RuntimeError('Cached control binary mismatch')
    args.output.mkdir(parents=True, exist_ok=False)
    noise = [json.loads(s) for s in args.noise_manifest.read_text().splitlines()]
    noise = [r for r in noise if r['split'] == args.split]
    # Deterministic coverage of different events, rather than cherry-picking
    # whichever examples happened to get the best attenuation.
    selected = []
    for event in sorted({r['dominant_event'] for r in noise}):
        selected.extend([r for r in noise if r['dominant_event']==event][:2])
    speech = [json.loads(s) for s in args.speech_manifest.read_text().splitlines()]
    speech = [r for r in speech if r['split']==args.split]
    speech = [speech[i] for i in np.linspace(0, len(speech)-1, 3).round().astype(int)]
    controls, sources = [], []
    for i, row in enumerate(selected):
        x = read(row)
        x = x/rms(x)*10**(-30/20)
        controls.append((f'noise_{i}_{row["dominant_event"]}', 'noise', x, None, None))
        sources.append(row)
    rng = np.random.default_rng(704119)
    n = rng.normal(size=96000).astype('float32')
    n *= 10**(-30/20)/rms(n)
    controls.append(('unseen_white_noise', 'noise', n, None, None))
    t = np.arange(96000)/48000
    n = (.8*np.sin(2*np.pi*60*t)+.2*np.sin(2*np.pi*180*t)).astype('float32')
    n *= 10**(-30/20)/rms(n)
    controls.append(('unseen_hum', 'noise', n, None, None))
    for i, row in enumerate(speech):
        x = read(row)[:96000]
        x = x/rms(x)*10**(-38/20)
        controls.append((f'quiet_clean_speech_{i}', 'speech', x, x, None))
        sources.append(row)
        # Explicit pause at each end, with 10 ms speech fades. Background
        # continues throughout; the quiet voice is 6 dB above background RMS.
        c = np.pad(x, (48000, 48000))
        c[48000:48480] *= np.linspace(0, 1, 480)
        c[-48480:-48000] *= np.linspace(1, 0, 480)
        n = read(selected[i%len(selected)])
        n = np.tile(n, int(np.ceil(len(c)/len(n))))[:len(c)]
        n = n/rms(n)*rms(x)*10**(-6/20)
        pause = np.r_[np.ones(36000, dtype=bool), np.zeros(len(c)-72000, dtype=bool), np.ones(36000, dtype=bool)]
        controls.append((f'quiet_speech_with_background_{i}', 'mixture', c+n, c, pause))
    results = []
    parts = ['<!doctype html><html lang="en"><meta charset="utf-8"><title>Nonspeech suppression review</title>',
             '<style>body{font:16px/1.5 system-ui;max-width:1100px;margin:30px auto;padding:20px} .grid{display:grid;grid-template-columns:repeat(3,1fr);gap:16px}audio{width:100%}section{margin:30px 0}td,th{padding:8px;border:1px solid #aaa}table{border-collapse:collapse}</style>',
             '<h1>Nonspeech suppression and quiet speech</h1><p>4096-bin Loiacono, native Vulkan. These controls use the same playback gain for the input and both models. Noise attenuation is not hidden by independently normalizing outputs. Quiet speech and mixtures are raised 12 dB for listening; noise-only clips use unity playback gain.</p>',
             '<p>Reference controls are from the '+args.split+' time partition. Automatic nonspeech screening is conservative but imperfect. All reference material comes from one event; this is not an independent-event test.</p>']
    for index, (name, group, x, target, pause) in enumerate(controls):
        sf.write(args.output/f'{index}_input.wav', x, 48000, subtype='FLOAT')
        parts.append('<section><h2>'+html.escape(name)+'</h2><div class="grid">')
        for method, model in [('Input', None), ('Previous', args.previous_model), ('Revised', args.model)]:
            if model is None:
                y = x
            elif method == 'Previous' and args.previous_review:
                cached_x, cached_sr=sf.read(args.previous_review/f'{index}_input.wav',dtype='float32')
                if cached_sr!=48000 or not np.array_equal(cached_x,x):
                    raise RuntimeError('Cached control input mismatch')
                y, cached_sr=sf.read(args.previous_review/f'{index}_revised_raw.wav',dtype='float32')
                if cached_sr!=48000 or y.shape!=x.shape or not np.isfinite(y).all():
                    raise RuntimeError('Invalid cached control output')
            else:
                with tempfile.TemporaryDirectory(dir=args.output) as tmp:
                    y = process(args.binary.resolve(), model.resolve(), x, 48000, Path(tmp))[:, 0]
            row = dict(control=name, group=group, method=method, split=args.split,
                       level_change_db=db_ratio(y, x), peak=float(abs(y).max()))
            if target is not None:
                active = slice(48000, -48000) if pause is not None else slice(None)
                ref, out = target[active].astype('float64'), y[active].astype('float64')
                gain = np.dot(out, ref)/max(np.dot(ref, ref), 1e-16)
                row['speech_gain_db'] = 20*math.log10(max(abs(gain), 1e-12))
                row['speech_si_sdr_db'] = db_ratio(gain*ref, out-gain*ref)
                row['relative_waveform_error'] = rms(out-ref)/rms(ref)
            if pause is not None:
                row['pause_attenuation_db'] = -db_ratio(y[pause], x[pause])
            results.append(row)
            raw = args.output/f'{index}_{method.lower()}_raw.wav'
            sf.write(raw, y, 48000, subtype='FLOAT')
            dest = args.output/f'{index}_{method.lower()}_listen.wav'
            audition = y*(1 if group=='noise' else 10**(12/20))
            if abs(audition).max() >= 1:
                raise RuntimeError('Control audition would clip')
            sf.write(dest, audition, 48000, subtype='PCM_24')
            metric = (f'Level change: {row["level_change_db"]:.1f} dB' if group=='noise'
                      else f'Speech gain: {row["speech_gain_db"]:.1f} dB; SI-SDR: {row["speech_si_sdr_db"]:.1f} dB')
            if pause is not None:
                metric += f'; pause attenuation: {row["pause_attenuation_db"]:.1f} dB'
            parts.append(f'<div><strong>{method}</strong><audio controls preload="none" src="{dest.name}"></audio><p>{metric}</p></div>')
        parts.append('</div></section>')
        print(json.dumps(results[-1]), flush=True)
    (args.output/'metrics.json').write_text(json.dumps(results, indent=2))
    (args.output/'sources.json').write_text(json.dumps(sources, indent=2))
    if args.previous_review:
        (args.output/'reused_previous.json').write_text(json.dumps(dict(
            source_review=str(args.previous_review.resolve()),
            model_provenance=provenance,
            input_check='Every cached input was compared sample-for-sample before reuse',
            output_hashes={p.name:hashlib.sha256(p.read_bytes()).hexdigest()
                           for p in args.previous_review.glob('*_revised_raw.wav')}),indent=2))
    parts.append('<p><a href="metrics.json">Raw measurements</a> · <a href="sources.json">Source provenance</a></p></html>')
    (args.output/'report.html').write_text('\n'.join(parts))


if __name__ == '__main__':
    main()
