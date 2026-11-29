"""Stereo phone restoration using the learned Loiacono model and fixed mastering.

Chunk context is discarded, not crossfaded. Each retained sample has the full
transform/model context, aligned to the global 64-sample frame grid.
"""
import argparse
import hashlib
import json
import math
import re
import subprocess
import tempfile
import time
from pathlib import Path

import numpy as np
import soundfile as sf
from process import process

PROFILE = dict(strength=.8, tone='highpass=f=75:p=2,equalizer=f=320:t=q:w=0.7:g=-2,equalizer=f=2700:t=q:w=0.7:g=3',
               compressor='acompressor=threshold=0.1:ratio=2.2:attack=10:release=180:knee=2.828:link=maximum:detection=rms:makeup=1',
               target_lufs=-16., true_peak_ceiling_dbtp=-1.5, chunk_samples=48000*120, context_samples=64*72)


def sha(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def levels(path, filters='anull'):
    cmd = ['ffmpeg', '-hide_banner', '-nostdin', '-threads', '1', '-i', str(path), '-af', filters+',ebur128=peak=true', '-f', 'null', '-']
    result = subprocess.run(cmd, capture_output=True, text=True, check=True)
    summary = result.stderr[result.stderr.rfind('Summary:'):]
    return dict(integrated_lufs=float(re.search(r'I:\s*([-\d.]+) LUFS', summary)[1]),
                true_peak_dbtp=float(re.search(r'Peak:\s*([-\d.]+) dBFS', summary)[1]),
                lra_lu=float(re.search(r'LRA:\s*([-\d.]+) LU', summary)[1]))


def fingerprint(binary, model):
    return dict(code=sha(__file__), process_code=sha(Path(__file__).with_name('process.py')), binary=sha(binary),
                model={s:sha(str(model)+s) for s in ('.meta','.param','.bin','.analysis.param','.analysis.bin','.synthesis.param','.synthesis.bin')}, profile=PROFILE)


def render(source, output, binary, model, chunk_samples=None):
    source, output = Path(source), Path(output)
    output.parent.mkdir(exist_ok=True, parents=True)
    chunk_samples = chunk_samples or PROFILE['chunk_samples']
    if chunk_samples % 64:
        raise ValueError('Chunk size must be aligned to the 64-sample transform hop')
    info = sf.info(source)
    if info.samplerate != 48000:
        raise ValueError('Use the original decoded 48 kHz float WAV')
    dependency = dict(source=str(source.resolve()), source_sha256=sha(source), **fingerprint(binary, model), chunk_samples=chunk_samples)
    receipt = output.with_suffix('.render.json')
    if output.exists():
        saved = json.loads(receipt.read_text())
        if saved['dependency'] != dependency or saved['sha256'] != sha(output):
            raise RuntimeError('Existing reconstruction does not match its receipt')
        return saved
    chunks = output.parent/(output.stem+'.chunks')
    chunks.mkdir(exist_ok=True)
    records = []
    with sf.SoundFile(source) as stream:
        for start in range(0, info.frames, chunk_samples):
            end = min(start+chunk_samples, info.frames)
            path = chunks/f'{start}.wav'
            record_path = path.with_suffix('.json')
            if path.exists() and record_path.exists():
                row = json.loads(record_path.read_text())
                if row['dependency'] != dependency or row['sha256'] != sha(path):
                    raise RuntimeError('Cached chunk changed')
                records.append(row)
                print(json.dumps(dict(event='reuse_chunk', source=source.name, start=start)), flush=True)
                continue
            lo = max(0, start-PROFILE['context_samples'])
            hi = min(info.frames, end+PROFILE['context_samples'])
            stream.seek(lo)
            x = stream.read(hi-lo, dtype='float32', always_2d=True)
            if not np.isfinite(x).all():
                raise RuntimeError('Nonfinite original input')
            attempts = []
            for attempt in range(2):
                begin = time.monotonic()
                try:
                    with tempfile.TemporaryDirectory(dir=chunks) as tmp:
                        y = process(binary, model, x, 48000, Path(tmp), PROFILE['strength'])
                    # A previous Vulkan invocation silently returned zeros. Reject
                    # whole dropped one-second regions before publishing a chunk.
                    for k in range(0, len(x), 48000):
                        before = np.sqrt(np.mean(x[k:k+48000].astype('float64')**2, axis=0))
                        after = np.sqrt(np.mean(y[k:k+48000].astype('float64')**2, axis=0))
                        if np.any((before>1e-5) & (after<before*1e-4)):
                            raise RuntimeError('Non-silent input produced a silent region')
                    attempts.append(dict(attempt=attempt+1, passed=True, seconds=time.monotonic()-begin))
                    break
                except (RuntimeError, subprocess.CalledProcessError) as error:
                    attempts.append(dict(attempt=attempt+1, passed=False, error=str(error), seconds=time.monotonic()-begin))
                    (chunks/f'{start}.attempts.json').write_text(json.dumps(attempts, indent=2))
                    if attempt == 1:
                        raise
            retained = y[start-lo:end-lo]
            if retained.shape != (end-start, info.channels):
                raise RuntimeError('Retained chunk duration/channel mismatch')
            sf.write(path, retained, 48000, subtype='FLOAT')
            row = dict(start=start, end=end, context_start=lo, context_end=hi, samples=len(retained), attempts=attempts,
                       peak=float(abs(retained).max()), sha256=sha(path), dependency=dependency)
            record_path.write_text(json.dumps(row, indent=2))
            records.append(row)
            print(json.dumps(dict(event='render_chunk', source=source.name, completed_seconds=end/48000, total_seconds=info.duration)), flush=True)
    temporary = output.with_name(output.stem+'.assembling.wav')
    with sf.SoundFile(temporary, 'w', samplerate=48000, channels=info.channels, subtype='FLOAT') as dest:
        for row in records:
            for block in sf.blocks(chunks/f'{row["start"]}.wav', blocksize=48000*10, dtype='float32', always_2d=True):
                dest.write(block)
    if sf.info(temporary).frames != info.frames:
        raise RuntimeError('Assembled duration differs')
    temporary.replace(output)
    saved = dict(dependency=dependency, output=str(output), sha256=sha(output), samples=info.frames, channels=info.channels, chunks=records)
    receipt.write_text(json.dumps(saved, indent=2))
    return saved


def master(source, output):
    source, output = Path(source), Path(output)
    info = sf.info(source)
    dependency = dict(source_sha256=sha(source), code=sha(__file__), profile=PROFILE)
    receipt = output.with_suffix('.master.json')
    if output.exists():
        saved = json.loads(receipt.read_text())
        if saved['dependency'] != dependency or saved['sha256'] != sha(output):
            raise RuntimeError('Existing master does not match its receipt')
        return saved
    output.parent.mkdir(exist_ok=True, parents=True)
    toned = levels(source, PROFILE['tone'])
    pregain = -23-toned['integrated_lufs']
    chain = PROFILE['tone']+f',volume={pregain:.6f}dB,'+PROFILE['compressor']
    compressed = levels(source, chain)
    gain = PROFILE['target_lufs']-compressed['integrated_lufs']
    attempts = []
    trim_command = None
    for attempt in range(4):
        ending = (f',aresample=192000,volume={gain:.6f}dB,alimiter=limit=0.7943282347:attack=5:release=100:level=0:latency=1,'
                  f'aresample=48000:osf=s32:output_sample_bits=24:dither_method=triangular,apad=whole_len={info.frames},atrim=end_sample={info.frames}')
        stage = output.with_name(output.stem+f'.pass-{attempt}.wav')
        cmd = ['ffmpeg','-hide_banner','-loglevel','error','-nostdin','-threads','1','-n','-i',str(source),'-af',chain+ending,'-c:a','pcm_s24le',str(stage)]
        subprocess.run(cmd, check=True)
        actual = levels(stage)
        attempts.append(dict(command=cmd, fixed_gain_db=gain, verified=actual))
        correction = PROFILE['target_lufs']-actual['integrated_lufs']
        if abs(correction)<=.2:
            break
        if actual['true_peak_dbtp']+correction<=-1.6:
            trimmed = output.with_name(output.stem+'.static-trim.wav')
            trim_command = ['ffmpeg','-hide_banner','-loglevel','error','-nostdin','-n','-i',str(stage),'-af',f'volume={correction:.6f}dB','-c:a','pcm_s24le',str(trimmed)]
            subprocess.run(trim_command, check=True)
            stage = trimmed
            actual = levels(stage)
            break
        # Solve for one fixed file gain through the same peak limiter. Never
        # raise the ceiling or use a level rider that boosts pauses.
        gain += correction
    check = sf.info(stage)
    if (check.frames, check.samplerate, check.channels, check.subtype) != (info.frames,48000,info.channels,'PCM_24'):
        raise RuntimeError('Master format/duration check failed')
    if actual['true_peak_dbtp'] > PROFILE['true_peak_ceiling_dbtp'] or abs(actual['integrated_lufs']-PROFILE['target_lufs'])>.6:
        raise RuntimeError(f'Master level check failed: {actual}')
    stage.replace(output)
    result = dict(dependency=dependency, output=str(output), sha256=sha(output), samples=check.frames, channels=check.channels,
                  toned_levels=toned, compressed_levels=compressed, pregain_db=pregain, fixed_gain_db=gain, command=cmd,
                  trim_command=trim_command, attempts=attempts, verified=actual)
    receipt.write_text(json.dumps(result, indent=2))
    print(json.dumps(dict(event='master_complete', output=str(output), **actual)), flush=True)
    return result


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--input', type=Path, required=True)
    p.add_argument('--output-dir', type=Path, required=True)
    p.add_argument('--binary', type=Path, default=Path(__file__).resolve().parents[2]/'build/jcut_speech_restore')
    p.add_argument('--model', type=Path, default=Path('/mnt/DNA/audio-processing/jcut-speech/loiacono-nonspeech-v4-20261122/jcut_speech'))
    p.add_argument('--master-only', action='store_true', help='Reuse an already verified reconstruction with its matching render receipt')
    args = p.parse_args()
    if args.master_only:
        prior = json.loads(args.input.with_suffix('.render.json').read_text())
        if sha(args.input) != prior['sha256']:
            raise RuntimeError('Reconstruction does not match its verified render receipt')
        stem = args.input.stem.removesuffix('_loiacono_restored_float')
        master(args.input, args.output_dir/(stem+'_loiacono_phone_master.wav'))
        return
    raw = args.output_dir/(args.input.stem+'_loiacono_restored_float.wav')
    render(args.input, raw, args.binary.resolve(), args.model.resolve())
    master(raw, args.output_dir/(args.input.stem+'_loiacono_phone_master.wav'))


if __name__ == '__main__':
    main()
