"""Native/PyTorch parity, unity endpoint, non-crossfade semantics and grid parity."""
import json
import subprocess
import tempfile
from pathlib import Path

import numpy as np
import torch
from model import LoiaconoTransform, SpeechRestorer, restore
from process import process

ROOT = Path(__file__).resolve().parents[2]
BINARY = ROOT / 'build/jcut_speech_restore'
MODELS = Path('/mnt/DNA/audio-processing/jcut-speech')
torch.set_num_threads(4)
rng = np.random.default_rng(5349)
x = rng.normal(0, .035, 12017).astype('float32')
checks = []
with tempfile.TemporaryDirectory() as tmp:
    directory = Path(tmp)
    inp = directory / 'input.f32'
    x.tofile(inp)
    serial = 0

    def native(model_dir, strength, extra=(), signal=x):
        global serial
        serial += 1
        source = directory / f'in{serial}.f32'
        dest = directory / f'out{serial}.f32'
        np.asarray(signal, dtype='<f4').tofile(source)
        subprocess.run([str(BINARY), '--model', str(model_dir/'jcut_speech'),
                        '--input', str(source), '--output', str(dest),
                        '--strength', str(strength), *extra], check=True, capture_output=True)
        return np.fromfile(dest, dtype='<f4')

    for name, version in [('loiacono-v2-20261122', 2), ('loiacono-nonspeech-v4-20261122', 3),
                          ('loiacono-balanced-v6-20261122', 3)]:
        model_dir = MODELS / name
        model = SpeechRestorer(version).eval()
        model.load_state_dict(torch.load(model_dir/'best.pt', map_location='cpu', weights_only=True))
        transform = LoiaconoTransform(model_dir/'loiacono_basis.npz')
        rendered = {}
        for strength in (0., .37, .5, 1.):
            with torch.no_grad():
                expected = restore(model, torch.from_numpy(x)[None], transform, strength)[0][0].numpy()
            actual = native(model_dir, strength)
            error = float(abs(expected-actual).max())
            assert actual.shape == x.shape and np.isfinite(actual).all() and error < 5e-5, error
            rendered[strength] = actual
            checks.append(dict(model=name, strength=strength, pytorch_vulkan_max_error=error))
        identity_error = float(abs(rendered[0.]-x).max())
        assert identity_error < 2e-5, identity_error
        crossfade_error = float(np.sqrt(np.mean((rendered[.5]-(rendered[0.]+rendered[1.])*.5)**2)))
        assert crossfade_error > 1e-7, crossfade_error
        prefix = directory / f'{version}-{name}.grid'
        subprocess.run([str(BINARY), '--model', str(model_dir/'jcut_speech'), '--input', str(inp),
                        '--output', str(prefix), '--strength-grid', '3'], check=True, capture_output=True)
        for i, strength in enumerate((0., .5, 1.)):
            grid = np.fromfile(str(prefix)+f'.{i}', dtype='<f4')
            assert np.max(abs(grid-rendered[strength])) < 5e-6
        checks.append(dict(model=name, unity_max_error=identity_error, midpoint_vs_crossfade_rms=crossfade_error, grid_parity=True))

    cpu = native(model_dir, .37, ('--cpu',))
    tiled = native(model_dir, .37, ('--tile-frames', '19'))
    assert np.max(abs(cpu-rendered[.37])) < 5e-5
    assert np.max(abs(tiled-rendered[.37])) < 5e-5
    assert not np.count_nonzero(native(model_dir, .5, signal=np.zeros_like(x)))
    for invalid in ('nan', 'inf', '-.01', '1.01', '0.5junk'):
        result = subprocess.run([str(BINARY), '--model', str(model_dir/'jcut_speech'), '--input', str(inp),
                                 '--output', str(directory/'invalid'), '--strength', invalid], capture_output=True)
        assert result.returncode != 0 and not (directory/'invalid').exists()
    stereo = np.stack((x, x*.25), axis=1)
    wrapper_directory = directory/'wrapper'
    wrapper_directory.mkdir()
    wrapped = process(BINARY, model_dir/'jcut_speech', stereo, 48000, wrapper_directory, .37)
    assert wrapped.shape == stereo.shape and np.max(abs(wrapped[:, 0]-rendered[.37])) < 5e-6
    assert np.max(abs(wrapped[:, 1]-.25*rendered[.37])) < 5e-6
    checks.append(dict(cpu_vulkan_parity=True, tile_invariance=True, silence=True, invalid_inputs_rejected=True, stereo_wrapper=True))
print(json.dumps(checks, indent=2))
