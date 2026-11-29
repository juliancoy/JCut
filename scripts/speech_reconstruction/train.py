"""Train JCut's own spectral restorer on the screened Tech Unity manifest.

Only train/validation rows are opened here. The test partition is reserved for
evaluate.py. All artifacts go to an explicit external output directory.
"""
import argparse
import hashlib
import json
import math
import random
import time
from pathlib import Path

import numpy as np
import soundfile as sf
from scipy.signal import resample_poly
import torch
from model import SpeechRestorer, LoiaconoTransform, create_basis, RATE, features, smooth_log_gain, export_ncnn


def load_audio(row):
    path = Path(row['path'])
    if hashlib.sha256(path.read_bytes()).hexdigest() != row['sha256']:
        raise RuntimeError('Training input hash mismatch: ' + str(path))
    x, sr = sf.read(path, dtype='float32', always_2d=True)
    x = x.mean(axis=1)
    if sr != RATE:
        g = math.gcd(sr, RATE)
        x = resample_poly(x, RATE//g, sr//g)
    if not np.isfinite(x).all():
        raise RuntimeError('Nonfinite training audio')
    return torch.tensor(x, dtype=torch.float32)


def degrade(clean, generator, recorded_noise=None, kinds=None):
    """Random phone proxy: attenuation, reflections, noise and mild clipping.

    Synthetic corruption is not a calibrated model of a particular handset.
    Recorded negatives must come from the same split as the speech targets.
    Noise-only examples have an independent level, never a silent-noise input.
    """
    b, n = clean.shape
    rand = lambda *shape: torch.rand(*shape, device=clean.device, generator=generator)
    kind = rand(b, 1) if kinds is None else kinds.reshape(b, 1)
    # Normalize before randomizing level, so quiet speakers are not implicitly
    # labeled noise. Clean identity examples span the same levels as mixtures.
    level = 10**((-38 + 22*rand(b, 1))/20)
    clean = clean / clean.square().mean(-1, keepdim=True).sqrt().clamp_min(1e-5) * level
    # 20% clean identity, 25% noise only, 55% noisy speech. These categories
    # must not overlap (the previous silence case was swallowed by identity).
    identity, noise_only = kind < .20, (kind >= .20) & (kind < .45)
    clean = torch.where(noise_only, torch.zeros_like(clean), clean)
    # Teach speech offsets/onsets with noise continuing through the pause.
    time_axis = torch.arange(n, device=clean.device)[None]/RATE
    edge = (.07+.11*rand(b, 1))
    envelope = ((time_axis-edge)/.015).clamp(0, 1)
    envelope = torch.where(rand(b, 1)<.5, envelope, 1-envelope)
    clean = torch.where((kind >= .45) & (kind < .60), clean*envelope, clean)
    # Direct time-domain FIR corruption; the training path contains no FFT.
    high = 3500 + 12500*rand(b, 1)
    taps = torch.arange(-15, 16, device=clean.device)[None]
    kernel = (2*high/RATE)*torch.sinc(2*high/RATE*taps)
    kernel *= torch.hann_window(31, periodic=False, device=clean.device)[None]
    kernel /= kernel.sum(-1, keepdim=True)
    lowpassed = torch.nn.functional.conv1d(clean[None], kernel[:, None], padding=15, groups=b)[0]
    slow = torch.nn.functional.avg_pool1d(clean[:, None], 129, stride=1, padding=64)[:, 0]
    y = .08*clean + .92*lowpassed - slow*(.2+.6*rand(b, 1))
    for j in range(3):
        delay = int((.012 + .025*j + float(rand(1))*.025)*RATE)
        reflection = torch.nn.functional.pad(y[:, :-delay], (delay, 0))
        y = y + reflection * ((.08+.22*rand(b, 1))/(j+1))
    noise = torch.randn(y.shape, device=y.device, generator=generator)
    color = torch.nn.functional.avg_pool1d(noise[:, None], 31, stride=1, padding=15)[:, 0]
    noise = torch.where(rand(b, 1)<.5, color, noise)
    # Bursts and independent tones expose the model to nonspeech beyond hiss.
    burst = (.08+.92*torch.sin(2*torch.pi*(2+20*rand(b, 1))*time_axis+6*rand(b, 1)).clamp_min(0).pow(4))
    noise = torch.where(rand(b, 1)<.35, noise*burst, noise)
    tone = torch.sin(2*torch.pi*(40+1600*rand(b, 1))*time_axis+6*rand(b, 1))
    noise = noise + (rand(b, 1)<.3)*tone*.3
    if recorded_noise is not None:
        real = recorded_noise/recorded_noise.square().mean(-1, keepdim=True).sqrt().clamp_min(1e-6)
        noise = torch.where(rand(b, 1)<.6, real, noise)
    noise = noise / noise.square().mean(-1, keepdim=True).sqrt().clamp_min(1e-8)
    noise_level = level*10**(-(-5+30*rand(b, 1))/20)
    y = y + noise*noise_level
    limit = y.square().mean(-1, keepdim=True).sqrt()*(2.5+5*rand(b, 1))
    y = torch.maximum(torch.minimum(y, limit), -limit)
    return torch.where(identity, clean, y), clean


def objective(model, noisy, clean, transform):
    nz, cz = transform.analyze(noisy), transform.analyze(clean)
    lg = smooth_log_gain(model(features(nz, model.version)))
    pred = nz*lg.exp()
    # Compressed spectra keep quiet consonants represented in the loss. The
    # complex term favors retaining the original phase rather than resynthesis.
    scale = nz.abs().square().mean((-2, -1), keepdim=True).sqrt().clamp_min(.001)
    p, c = pred/scale, cz/scale
    mag = (p.abs().clamp_min(1e-7).pow(.3)-c.abs().clamp_min(1e-7).pow(.3)).abs().mean()
    complex_loss = (p-c).abs().mean()
    smooth = (lg[..., 1:]-lg[..., :-1]).abs().mean()
    reconstructed = transform.synthesize(pred, clean.shape[-1])
    wave_scale = noisy.square().mean(-1, keepdim=True).sqrt().clamp_min(.001)
    wave_loss = ((reconstructed-clean)/wave_scale).abs().mean()
    # Explicit attenuation supervision teaches silence/noise decisions without
    # letting a few loud speech bins dominate. Ignore numerically empty bins.
    target = (cz.abs()/nz.abs().clamp_min(1e-8)).clamp_min(1e-8).log().clamp(-2.3, 1.1)
    weight = (nz.abs()/scale).clamp(0, 1)
    mask_loss = (torch.nn.functional.smooth_l1_loss(lg, target, reduction='none')*weight).mean()
    return mag + .12*complex_loss + .015*smooth + .15*wave_loss + .3*mask_loss


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--manifest', type=Path, required=True)
    p.add_argument('--noise-manifest', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--steps', type=int, default=1500)
    p.add_argument('--batch', type=int, default=2)
    p.add_argument('--device', default='cuda')
    args = p.parse_args()
    if args.steps < 1 or args.batch < 1:
        p.error('steps and batch must be positive')
    args.output.mkdir(parents=True, exist_ok=False)
    torch.set_num_threads(4)
    torch.manual_seed(20261122)
    random.seed(20261122)
    rng = random.Random(20261122)
    gen = torch.Generator(device=args.device).manual_seed(20261122)
    create_basis(args.output/'loiacono_basis.npz', args.device)
    transform = LoiaconoTransform(args.output/'loiacono_basis.npz').to(args.device)
    manifest = [json.loads(s) for s in args.manifest.read_text().splitlines()]
    selected = [r for r in manifest if r['split'] in ('train', 'validation')]
    if {r['source'] for r in selected} != {'/mnt/Cancer/PanelVid2TikTok/TechUnity/20260620_techunity.wav'}:
        raise RuntimeError('Expected only the authorized Tech Unity reference source')
    train_rows = [r for r in selected if r['split']=='train']
    val_rows = [r for r in selected if r['split']=='validation']
    train = [load_audio(r).to(args.device) for r in train_rows]
    val = [load_audio(r).to(args.device) for r in val_rows]
    negative_rows = [json.loads(s) for s in args.noise_manifest.read_text().splitlines()]
    negative_rows = [r for r in negative_rows if r['split'] in ('train', 'validation')]
    if {r['source'] for r in negative_rows} != {r['source'] for r in selected}:
        raise RuntimeError('Noise must come from the authorized reference source')
    train_noise = [load_audio(r).to(args.device) for r in negative_rows if r['split']=='train']
    val_noise = [load_audio(r).to(args.device) for r in negative_rows if r['split']=='validation']
    if not train_noise or not val_noise:
        raise RuntimeError('Need disjoint train and validation negatives')
    length = RATE//4
    if any(len(x)<length for x in train+val):
        raise RuntimeError('Reference crops must contain at least 250 ms')
    # Stable validation corruptions; no test data or listening samples used.
    vg = torch.Generator(device=args.device).manual_seed(81203)
    validation = []
    for i in range(0, len(val), args.batch):
        x = torch.stack([v[(len(v)-length)//2:(len(v)-length)//2+length] for v in val[i:i+args.batch]])
        noise = torch.stack([val_noise[j%len(val_noise)][:length] for j in range(i, i+len(x))])
        validation.append(degrade(x, vg, noise))
    model = SpeechRestorer(version=3).to(args.device)
    opt = torch.optim.AdamW(model.parameters(), lr=3e-4, weight_decay=1e-4)
    def validate():
        model.eval()
        with torch.no_grad():
            score = sum(float(objective(model, n, c, transform))*len(c) for n,c in validation)/len(val)
        model.train()
        return score
    baseline = best = validate()
    export_ncnn(model, args.output/'identity', transform)
    torch.save(model.state_dict(), args.output/'identity.pt')
    best_step = 0
    torch.save(model.state_dict(), args.output/'best.pt')
    history = []
    used = set()
    order = []
    start = time.monotonic()
    print(json.dumps(dict(event='start',train_clips=len(train),validation_clips=len(val),
                          baseline=baseline,parameters=sum(p.numel() for p in model.parameters()))), flush=True)
    for step in range(1, args.steps+1):
        crops = []
        for _ in range(args.batch):
            if not order:
                order = list(range(len(train)))
                rng.shuffle(order)
            i = order.pop()
            used.add(i)
            x = train[i]
            offset = rng.randint(0, len(x)-length)
            crops.append(x[offset:offset+length])
        noises = []
        for _ in crops:
            x = rng.choice(train_noise)
            offset = rng.randint(0, len(x)-length)
            noises.append(x[offset:offset+length])
        noisy, clean = degrade(torch.stack(crops), gen, torch.stack(noises))
        opt.zero_grad(set_to_none=True)
        loss = objective(model, noisy, clean, transform)
        if not torch.isfinite(loss):
            raise RuntimeError('Nonfinite training loss')
        loss.backward()
        torch.nn.utils.clip_grad_norm_(model.parameters(), 3)
        opt.step()
        if step%100==0 or step==args.steps:
            score = validate()
            if score < best:
                best, best_step = score, step
                torch.save(model.state_dict(), args.output/'best.pt')
            row = dict(step=step,loss=float(loss.detach()),validation=score,
                       elapsed_seconds=time.monotonic()-start)
            history.append(row)
            print(json.dumps(row), flush=True)
            (args.output/'history.json').write_text(json.dumps(history, indent=2))
    model.load_state_dict(torch.load(args.output/'best.pt', map_location=args.device, weights_only=True))
    model.eval()
    export_ncnn(model, args.output/'jcut_speech', transform)
    record = dict(status='experimental',training_backend=args.device,torch=torch.__version__,
                  source_manifest=str(args.manifest),source_manifest_sha256=hashlib.sha256(args.manifest.read_bytes()).hexdigest(),
                  train_clips=len(train),train_clips_seen=len(used),validation_clips=len(val),
                  test_used_for_training=False,crop_seconds=.25,transform='4096-bin complex Loiacono',
                  fft_used=False,steps=args.steps,best_step=best_step,
                  revision='nonspeech-v4-normalized',noise_manifest=str(args.noise_manifest),
                  noise_manifest_sha256=hashlib.sha256(args.noise_manifest.read_bytes()).hexdigest(),
                  train_noise_clips=len(train_noise),validation_noise_clips=len(val_noise),
                  training_mix=dict(clean_identity=.20,noise_only=.25,noisy_speech=.55),
                  baseline_validation_loss=baseline,best_validation_loss=best,
                  validation_reduction=(baseline-best)/baseline,seed=20261122,
                  elapsed_seconds=time.monotonic()-start,
                  limitations=['Synthetic phone proxy; no real paired phone/clean recording.',
                               'Time-disjoint, not speaker-disjoint, validation.',
                               'Phase-preserving correction cannot regenerate fully missing frequency bands.'])
    (args.output/'training.json').write_text(json.dumps(record, indent=2))
    (args.output/'training_sources.json').write_text(json.dumps(selected, indent=2))
    (args.output/'noise_sources.json').write_text(json.dumps(negative_rows, indent=2))
    print(json.dumps(record), flush=True)


if __name__ == '__main__':
    main()
