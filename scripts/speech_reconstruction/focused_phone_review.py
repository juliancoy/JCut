"""A stereo, recording-specific WPE audition, separate from JCut's renderer.

prepare/report use nara-wpe==0.0.11; denoise uses the existing DFN container.
No learned bandwidth synthesis or automatic master replacement is performed.
"""
import argparse
import hashlib
import html
import json
import re
import subprocess
from pathlib import Path

import numpy as np
import soundfile as sf

RATE = 48000
CLIPS = [('strong', 155), ('quiet', 389), ('middle', 900),
         ('typical', 1764), ('late', 2400)]
SECONDS, CONTEXT = 18, 12
WPE = dict(size=2048, shift=512, taps=24, delay=3, iterations=3, wet=.7)
TONE = 'highpass=f=90:p=2,equalizer=f=300:t=q:w=0.7:g=-4,equalizer=f=2600:t=q:w=0.7:g=3'


def sha(path):
    with Path(path).open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def save(path, x):
    if path.exists():
        raise FileExistsError(path)
    if x.ndim != 2 or x.shape[1] != 2 or not np.isfinite(x).all():
        raise ValueError('Expected finite stereo audio')
    sf.write(path, x, RATE, subtype='FLOAT')


def prepare(a):
    from importlib.metadata import version
    from nara_wpe.utils import stft, istft
    from nara_wpe.wpe import wpe
    a.output.mkdir(parents=True, exist_ok=False)
    (a.output/'raw').mkdir()
    info = sf.info(a.source)
    if info.samplerate != RATE or info.channels != 2:
        raise ValueError('Expected original stereo 48 kHz source')
    records = []
    for label, start in CLIPS:
        x, sr = sf.read(a.source, start=(start-CONTEXT)*RATE,
                        frames=(SECONDS+2*CONTEXT)*RATE, always_2d=True)
        assert sr == RATE and x.shape == ((SECONDS+2*CONTEXT)*RATE, 2)
        spectrum = stft(x.T, size=WPE['size'], shift=WPE['shift'])
        roundtrip = istft(spectrum, size=WPE['size'], shift=WPE['shift']).T[:len(x)]
        error = float(np.max(np.abs(x-roundtrip)))
        if error > 1e-10:
            raise RuntimeError(f'STFT alignment/roundtrip failed: {error}')
        y = spectrum.transpose(2, 0, 1).copy()
        # Bound the delayed covariance buffer rather than allocating all bins.
        for lo in range(0, len(y), 16):
            y[lo:lo+16] = wpe(y[lo:lo+16], taps=WPE['taps'], delay=WPE['delay'],
                              iterations=WPE['iterations'], statistics_mode='valid')
        wet = istft(y.transpose(1, 2, 0), size=WPE['size'], shift=WPE['shift']).T[:len(x)]
        out = x + WPE['wet']*(wet-x)
        if np.max(np.abs(out)) > max(1., 2*np.max(np.abs(x))):
            raise RuntimeError('Unstable WPE output')
        save(a.output/'raw'/f'{label}_original.wav', x)
        save(a.output/'raw'/f'{label}_wpe.wav', out)
        records.append(dict(label=label, start_seconds=start, duration_seconds=SECONDS,
                            context_seconds=CONTEXT, roundtrip_max_error=error,
                            input_sha256=sha(a.output/'raw'/f'{label}_original.wav'),
                            wpe_sha256=sha(a.output/'raw'/f'{label}_wpe.wav')))
        print(json.dumps(dict(event='prepared', label=label, start_seconds=start)), flush=True)
    (a.output/'recipe.json').write_text(json.dumps(dict(source=str(a.source.resolve()),
        source_sha256=sha(a.source), source_frames=info.frames, sample_rate=RATE,
        wpe=WPE, tone=TONE, dfn_attenuation_limit_db=9, post_filter=False,
        nara_wpe_version=version('nara-wpe'), numpy_version=np.__version__,
        source_code_sha256=sha(__file__), clips=records,
        status='Experimental listening candidates; not accepted or promoted.'), indent=2))


def denoise(a):
    import torch
    from df.enhance import init_df, enhance
    if not torch.cuda.is_available():
        raise RuntimeError('DFN preview requires CUDA')
    torch.set_num_threads(4)
    archive = Path('/code/models/DeepFilterNet3.zip')
    digest = sha(archive)
    modeldir = Path('/cache/bundled-models')/digest/'DeepFilterNet3'
    model, state, *_ = init_df(model_base_dir=str(modeldir), post_filter=False, log_file=None)
    records = []
    for label, _ in CLIPS:
        for kind in ('original', 'wpe'):
            source = a.output/'raw'/f'{label}_{kind}.wav'
            x, sr = sf.read(source, dtype='float32', always_2d=True)
            assert sr == RATE
            y = enhance(model, state, torch.from_numpy(np.ascontiguousarray(x.T)),
                        pad=True, atten_lim_db=9).numpy().T
            if y.shape != x.shape:
                raise RuntimeError('DFN length mismatch')
            dest = a.output/'raw'/f'{label}_{kind}_denoise.wav'
            save(dest, y)
            records.append(dict(input_sha256=sha(source), output=dest.name,
                                output_sha256=sha(dest)))
            print(json.dumps(dict(event='denoised', clip=label, input=kind)), flush=True)
    (a.output/'denoise.json').write_text(json.dumps(dict(model_sha256=digest,
        torch_version=torch.__version__, device=str(next(model.parameters()).device),
        attenuation_limit_db=9, post_filter=False, records=records), indent=2))


def level(path):
    r = subprocess.run(['ffmpeg', '-hide_banner', '-nostdin', '-i', str(path),
        '-af', 'ebur128=peak=true', '-f', 'null', '-'], capture_output=True, text=True, check=True)
    s = r.stderr[r.stderr.rfind('Summary:'):]
    return dict(lufs=float(re.search(r'I:\s*([-\d.]+) LUFS', s)[1]),
                true_peak=float(re.search(r'Peak:\s*([-\d.]+) dBFS', s)[1]))


def report(a):
    (a.output/'audio').mkdir(exist_ok=False)
    variants = [('Original', 'original', False), ('Tone only', 'original', True),
                ('Gentle denoise + tone', 'original_denoise', True),
                ('Stereo dereverb + tone', 'wpe', True),
                ('Stereo dereverb + gentle denoise + tone', 'wpe_denoise', True)]
    records = []
    parts = ['<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width"><title>184915 — focused audio trial</title><style>body{font:17px/1.5 system-ui;max-width:1050px;margin:32px auto;padding:20px;background:#edf1f5;color:#172635}section{background:white;padding:22px;margin:22px 0;border-radius:10px}label{display:block;margin:15px 0}audio{width:100%;display:block}button{padding:8px 16px;margin:4px;font:inherit}small{display:block}strong{color:#284c72}</style><h1>20261117_184915.mp4</h1><p>Five passages from this recording, using both original microphone channels. Start with “typical” at 29:24, then check quiet speech at 06:29. Each treatment has its own player. “Switch here” continues at the current position in that passage.</p><p><strong>New listening candidates, not a verified fix.</strong> The rejected learned reconstruction is excluded. No missing words or frequency bands are synthesized. Original files and current sidecars are unchanged.</p><p>All candidates within a passage are matched to the same measured integrated loudness using fixed gain only, with at least 2 dB true-peak headroom. This compares clarity rather than volume. Gain changes and processing details are recorded in <a href="audition.json">the audit</a>.</p>']
    for label, start in CLIPS:
        made = []
        for index, (name, kind, tone) in enumerate(variants):
            source = a.output/'raw'/f'{label}_{kind}.wav'
            raw = a.output/'raw'/f'{label}_candidate_{index}.wav'
            chain = (TONE+',' if tone else '') + f'atrim=start_sample={CONTEXT*RATE}:end_sample={(CONTEXT+SECONDS)*RATE},asetpts=PTS-STARTPTS'
            subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-nostdin', '-n',
                '-i', str(source), '-af', chain, '-c:a', 'pcm_f32le', str(raw)], check=True)
            made.append((name, raw, level(raw)))
        target = min(-23., *(v['lufs']-v['true_peak']-2 for _, _, v in made))
        parts.append(f'<section><h2>{label} · {start//60:02}:{start%60:02}</h2><small>18 seconds · stereo · matched to {target:.1f} LUFS</small>')
        for index, (name, raw, before) in enumerate(made):
            gain = target-before['lufs']; dest = a.output/'audio'/f'{label}_{index}.wav'
            subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-nostdin', '-n',
                '-i', str(raw), '-af', f'volume={gain:.8f}dB', '-c:a', 'pcm_s24le', str(dest)], check=True)
            after = level(dest);info=sf.info(dest)
            if abs(after['lufs']-target) > .2 or after['true_peak'] > -1.9:
                raise RuntimeError('Loudness/peak match failed')
            if (info.frames, info.channels, info.samplerate) != (SECONDS*RATE, 2, RATE):
                raise RuntimeError('Audition duration/channel mismatch')
            records.append(dict(clip=label, start_seconds=start, method=name,
                file=str(dest.relative_to(a.output)), sha256=sha(dest), raw_sha256=sha(raw),
                gain_db=gain, before=before, after=after, target_lufs=target))
            parts.append(f'<label>{html.escape(name)}<button type="button">Switch here</button><audio controls preload="metadata" src="audio/{dest.name}"></audio></label>')
        parts.append('</section>')
        print(json.dumps(dict(event='audition_ready', clip=label, target_lufs=target)), flush=True)
    parts.append('<p>Dereverberation: <a href="https://github.com/fgnt/nara_wpe">NARA-WPE</a>, fitted separately to each stereo passage with surrounding context; 70% processed / 30% original. Tone: 90 Hz high-pass, −4 dB at 300 Hz, +3 dB at 2.6 kHz. Optional denoising: DeepFilterNet3, capped at 9 dB attenuation. This is a separate offline experiment using STFT, not a change to JCut’s Loiacono renderer.</p><p><a href="recipe.json">Source and settings</a> · <a href="denoise.json">Denoiser provenance</a></p>')
    parts.append('''<script>
const players=[...document.querySelectorAll('audio')];
let active=null;
for(const player of players){player.addEventListener('play',()=>{for(const other of players)if(other!==player)other.pause();active=player;});}
for(const button of document.querySelectorAll('button'))button.onclick=async()=>{
 const next=button.nextElementSibling,section=button.closest('section');
 const old=active&&active.closest('section')===section?active:null;
 const position=old?old.currentTime:0;
 if(active)active.pause();
 if(next.readyState<1)await new Promise((resolve,reject)=>{next.addEventListener('loadedmetadata',resolve,{once:true});next.addEventListener('error',reject,{once:true});next.load();});
 next.currentTime=Math.min(position,Math.max(0,next.duration-.05));
 try{await next.play();}catch(e){console.error(e);}
};
</script></html>''')
    (a.output/'audition.json').write_text(json.dumps(dict(records=records,
        quality_claim='None; acceptance requires listening to the actual recording.'), indent=2))
    (a.output/'report.html').write_text('\n'.join(parts))


if __name__ == '__main__':
    p=argparse.ArgumentParser();p.add_argument('stage', choices=['prepare','denoise','report'])
    p.add_argument('--source', type=Path);p.add_argument('--output', type=Path, required=True)
    a=p.parse_args()
    if a.stage=='prepare' and a.source is None:p.error('prepare requires --source')
    {'prepare':prepare,'denoise':denoise,'report':report}[a.stage](a)
