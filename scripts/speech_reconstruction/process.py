"""Process WAV audio with the native 4096-bin Loiacono/Vulkan model, preserving duration/channels."""
import argparse
import json
import math
import subprocess
import tempfile
from pathlib import Path

import numpy as np
import soundfile as sf
from scipy.signal import resample_poly


def process(binary, model, x, sr, directory, strength=1., cpu=False, tile_frames=None):
    if not np.isfinite(strength) or not 0 <= strength <= 1:
        raise ValueError('strength must be finite and between 0 and 1')
    if sr != 48000:
        g = math.gcd(sr, 48000)
        x = resample_poly(x, 48000//g, sr//g, axis=0).astype('float32')
    if x.ndim == 1:
        x = x[:, None]
    channels = []
    for c in range(x.shape[1]):
        inp, out = directory/f'in{c}.f32', directory/f'out{c}.f32'
        x[:, c].astype('<f4').tofile(inp)
        cmd = [str(binary), '--model', str(model), '--input', str(inp), '--output', str(out),
               '--strength', str(strength)]
        if cpu:
            cmd.append('--cpu')
        if tile_frames is not None:
            if not isinstance(tile_frames, int) or tile_frames < 1:
                raise ValueError('tile_frames must be a positive integer')
            cmd.extend(['--tile-frames', str(tile_frames)])
        subprocess.run(cmd, check=True)
        y = np.fromfile(out, dtype='<f4')
        if len(y) != len(x) or not np.isfinite(y).all():
            raise RuntimeError('Native reconstruction failed duration/finite validation')
        channels.append(y)
    return np.stack(channels, axis=1)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--binary', type=Path, default=Path(__file__).resolve().parents[2]/'build/jcut_speech_restore')
    p.add_argument('--model', type=Path, required=True, help='Model prefix, without .param/.bin suffix')
    p.add_argument('--input', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--strength', type=float, default=1., help='Scale learned log-gains before resynthesis (0: unity gains; 1: full model)')
    p.add_argument('--cpu', action='store_true', help='Explicit diagnostic CPU mode')
    args = p.parse_args()
    if not 0 <= args.strength <= 1:
        p.error('strength must be between 0 and 1')
    if args.output.exists() or args.output.with_suffix('.run.json').exists():
        p.error('output or receipt already exists')
    x, sr = sf.read(args.input, dtype='float32', always_2d=True)
    if not np.isfinite(x).all() or not len(x):
        p.error('input must contain finite audio')
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='speech-', dir=args.output.parent) as tmp:
        y = process(args.binary.resolve(), args.model.resolve(), x, sr, Path(tmp), args.strength, args.cpu)
    # Float WAV preserves above-full-scale samples for deliberate mastering; no
    # implicit limiter or loudness changes are part of this model.
    sf.write(args.output, y, 48000, subtype='FLOAT')
    record = dict(input=str(args.input),model=str(args.model),output=str(args.output),
                  transform='complex Loiacono',complex_bins=4096,fft_used=False,input_rate=sr,output_rate=48000,input_samples=len(x),output_samples=len(y),
                  channels=y.shape[1],strength=args.strength,strength_mode='log_gain_before_synthesis',backend='CPU' if args.cpu else 'Vulkan',
                  peak=float(np.max(np.abs(y))),above_full_scale_samples=int(np.count_nonzero(abs(y)>1)))
    args.output.with_suffix('.run.json').write_text(json.dumps(record, indent=2))
    print(json.dumps(record))


if __name__ == '__main__':
    main()
