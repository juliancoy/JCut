"""4096-bin complex Loiacono speech restoration; no FFT/STFT execution path.

Analysis directly accumulates normalized sinusoidal projections on logarithmic
frequencies with frequency-dependent Hann windows. A regularized dual extracts
the well-conditioned center of each frame for global overlap-add synthesis.
"""
import json
import struct
from pathlib import Path

import numpy as np
import torch
from torch import nn
from torch.nn import functional as F

RATE, FRAME, BINS, SYNTH, HOP, HALO = 48000, 2048, 4096, 128, 64, 16


def create_basis(path, device='cpu'):
    """Build the variable-window Loiacono bank and its center-sample dual.

    This is direct complex accumulation, not an FFT on a larger grid. Bin count
    oversamples the bank; physical resolution still depends on window length.
    Frequency-quadrature weights keep densely packed low bins from dominating
    the dual. The inversion is a one-time matrix solve, not a spectral FFT.
    """
    freq = np.geomspace(20., 23980., BINS)
    lengths = np.minimum(FRAME, np.maximum(4, np.rint(128*RATE/freq))).astype(int)
    k = np.arange(FRAME)[None, :] - (FRAME-1)/2
    w = np.where(abs(k) < lengths[:, None]/2,
                 .5+.5*np.cos(2*np.pi*k/lengths[:, None]), 0)
    angle = 2*np.pi*freq[:, None]*k/RATE
    a = np.concatenate([2*w*np.cos(angle)/w.sum(1)[:, None],
                        -2*w*np.sin(angle)/w.sum(1)[:, None]])
    A = torch.tensor(a, dtype=torch.float64, device=device)
    weight = torch.tensor(np.tile(np.gradient(freq), 2), dtype=torch.float64, device=device)
    normal = A.T @ (weight[:, None]*A)
    reg = normal.diag().mean()*1e-7
    identity = torch.eye(FRAME, dtype=torch.float64, device=device)
    select = identity[:, FRAME//2-SYNTH//2:FRAME//2+SYNTH//2]
    dual = (torch.linalg.solve(normal+identity*reg, select).T @ A.T)*weight[None]
    error = float((dual@A-select.T).abs().max())
    if not error < 2e-5:
        raise RuntimeError(f'Loiacono dual failed identity check: {error}')
    np.savez(path, analysis=a.astype('float32'), synthesis=dual.cpu().numpy().astype('float32'),
             frequencies=freq.astype('float32'), lengths=lengths,
             max_identity_matrix_error=error)


class LoiaconoTransform(nn.Module):
    def __init__(self, path):
        super().__init__()
        with np.load(path, allow_pickle=False) as data:
            a, d = data['analysis'], data['synthesis']
            if a.shape != (2*BINS, FRAME) or d.shape != (SYNTH, 2*BINS):
                raise ValueError('Incompatible Loiacono bank')
            if not np.isfinite(a).all() or not np.isfinite(d).all():
                raise ValueError('Nonfinite Loiacono bank')
            self.register_buffer('analysis', torch.from_numpy(a.copy()))
            self.register_buffer('synthesis', torch.from_numpy(d.copy()))
        self.register_buffer('window', torch.hann_window(SYNTH))

    def analyze(self, audio):
        frames = F.pad(audio, (FRAME//2, FRAME//2)).unfold(-1, FRAME, HOP)
        coefficients = frames @ self.analysis.T
        return torch.complex(coefficients[..., :BINS], coefficients[..., BINS:]).transpose(-1, -2)

    def synthesize(self, z, length):
        coefficients = torch.cat((z.real, z.imag), dim=-2).transpose(-1, -2)
        centers = coefficients @ self.synthesis.T
        count = centers.shape[1]
        width = (count-1)*HOP+SYNTH
        weighted = (centers*self.window).transpose(1, 2)
        out = F.fold(weighted, (1, width), (1, SYNTH), stride=(1, HOP))[:, 0, 0]
        weights = self.window[None, :, None].expand(1, -1, count)
        norm = F.fold(weights, (1, width), (1, SYNTH), stride=(1, HOP))[0, 0, 0]
        return (out/norm.clamp_min(1e-12))[:, SYNTH//2:SYNTH//2+length]


class SpeechRestorer(nn.Module):
    def __init__(self, version=2):
        super().__init__()
        if version not in (2, 3):
            raise ValueError('Unknown Loiacono model version')
        self.version = version
        self.halo = HALO if version == 2 else 54
        self.convs = nn.ModuleList()
        channels = [2, 16, 16, 16, 16, 1] if version == 2 else [2, 24, 24, 24, 24, 1]
        dilations = ([(1, 1), (1, 2), (2, 4), (4, 8), (1, 1)] if version == 2
                     else [(1, 1), (4, 4), (16, 16), (64, 32), (1, 1)])
        for i, dilation in enumerate(dilations):
            kernel = 3 if i < 4 else 1
            self.convs.append(nn.Conv2d(channels[i], channels[i+1], kernel,
                                      padding=dilation if kernel == 3 else 0,
                                      dilation=dilation))
        nn.init.zeros_(self.convs[-1].weight)
        nn.init.zeros_(self.convs[-1].bias)

    def forward(self, features):
        x = features
        for i, conv in enumerate(self.convs):
            x = conv(x)
            if i < 4:
                x = F.relu(x)
        return x[:, 0]


def features(z, version=2):
    magnitude = z.abs()
    if version == 3:
        # Frame-local normalization is independent of tile size and absolute
        # voice level. Wider convolutions can then learn spectral structure
        # rather than treating low input amplitude as evidence of nonspeech.
        scale = magnitude.square().mean(-2, keepdim=True).sqrt().clamp_min(1e-6)
        mag = torch.log1p(magnitude/scale)
    else:
        mag = torch.log1p(magnitude * 10)
    freq = torch.linspace(0, 1, z.shape[-2], device=z.device)[None, :, None].expand_as(mag)
    return torch.stack((mag, freq), dim=1)


def smooth_log_gain(log_gain):
    x = log_gain.clamp(-2.3, 1.1)
    # Replicate only at physical recording endpoints. Tiled inference retains a
    # model-specific halo, so this never resets at a chunk boundary.
    p = F.pad(x, (1, 1), mode='replicate')
    return (p[..., :-2] + 2*p[..., 1:-1] + p[..., 2:]) * .25


def restore(model, audio, transform, strength=1.):
    if not np.isfinite(strength) or not 0 <= strength <= 1:
        raise ValueError('strength must be finite and between 0 and 1')
    z = transform.analyze(audio)
    gain = (strength * smooth_log_gain(model(features(z, model.version)))).exp()
    out = transform.synthesize(z * gain, audio.shape[-1])
    return out, gain


def export_ncnn(model, prefix, transform):
    """Explicit FP32 ncnn export; no converter or quantization is involved."""
    prefix = Path(prefix)
    lines = ['Input input 0 1 features']
    weights = bytearray()
    previous = 'features'
    for i, conv in enumerate(model.convs):
        name = 'log_gain' if i == 4 else f'conv{i}'
        kh, kw = conv.kernel_size
        dh, dw = conv.dilation
        ph, pw = conv.padding
        w = conv.weight.detach().cpu().numpy().astype('<f4')
        b = conv.bias.detach().cpu().numpy().astype('<f4')
        lines.append(f'Convolution layer{i} 1 1 {previous} {name} 0={conv.out_channels} '
                     f'1={kw} 11={kh} 2={dw} 12={dh} 4={pw} 14={ph} '
                     f'5=1 6={w.size} 9={1 if i < 4 else 0}')
        weights += struct.pack('<I', 0) + w.tobytes() + b.tobytes()
        previous = name
    prefix.with_suffix('.param').write_text('7767517\n6 6\n' + '\n'.join(lines) + '\n')
    prefix.with_suffix('.bin').write_bytes(weights)
    prefix.with_suffix('.meta').write_text(f'JCUT_LOIACONO_V{model.version} {RATE} {FRAME} {BINS} {SYNTH} {HOP} {model.halo}\n')
    for name, matrix in [('analysis', transform.analysis), ('synthesis', transform.synthesis)]:
        matrix = matrix.detach().cpu().numpy().astype('<f4')
        Path(str(prefix)+f'.{name}.param').write_text(
            '7767517\n2 2\nInput input 0 1 data\n'
            f'InnerProduct projection 1 1 data coefficients 0={matrix.shape[0]} 1=0 2={matrix.size}\n')
        Path(str(prefix)+f'.{name}.bin').write_bytes(struct.pack('<I', 0)+matrix.tobytes())
    prefix.with_suffix('.json').write_text(json.dumps(dict(
        architecture=f'JCut complex Loiacono restorer v{model.version}',
        sample_rate=RATE, analysis_frame=FRAME, complex_bins=BINS, synthesis_frame=SYNTH,
        frequency_min_hz=20, frequency_max_hz=23980, window_periods=128,
        transform='direct variable-window complex Loiacono accumulation and regularized dual',
        fft_used=False, hop=HOP, halo_frames=model.halo,
        features='frame-normalized magnitude and frequency' if model.version == 3 else 'absolute magnitude and frequency',
        parameters=sum(p.numel() for p in model.parameters()),
        pretrained_weights=False, inference='ncnn Vulkan FP32',
        limitations=['No recovery of fully missing bands or words.',
                     'No speaker-disjoint validation from a single reference event.']), indent=2))
