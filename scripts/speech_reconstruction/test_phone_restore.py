"""Check chunk context against an existing whole-clip render, stereo and mastering."""
import json
import argparse
import tempfile
from pathlib import Path

import numpy as np
import soundfile as sf
from phone_restore import render, master

root = Path('/mnt/Cancer/PanelVid2TikTok/LifeTech/restoration_trial_20261121')
source = root/'inputs/20261117_184915_typical.wav'
manifest = json.loads((root/'analysis/strength-previews/manifest.json').read_text())
key, row = next((k,r) for k,r in manifest['renders'].items()
                if r['fingerprint']['spec']['source'] == str(source)
                and 'loiacono-nonspeech-v4' in r['fingerprint']['spec']['model'])
reference_path = root/'analysis/strength-previews'/key/'16.wav'
expected, _ = sf.read(reference_path, dtype='float32')
expected /= row['fingerprint']['spec']['gain']
x, rate = sf.read(source, dtype='float32')
p = argparse.ArgumentParser()
p.add_argument('--binary', type=Path, default=Path(__file__).resolve().parents[2]/'build/jcut_speech_restore')
binary = p.parse_args().binary.resolve()
model = Path(row['fingerprint']['spec']['model'])
with tempfile.TemporaryDirectory() as tmp:
    directory = Path(tmp)
    stereo = directory/'stereo.wav'
    sf.write(stereo, np.stack((x,x*.25),axis=1), rate, subtype='FLOAT')
    output = directory/'restored.wav'
    receipt = render(stereo, output, binary, model, chunk_samples=192000)
    actual, rate = sf.read(output, dtype='float32', always_2d=True)
    errors = [float(abs(actual[:,0]-expected).max()), float(abs(actual[:,1]-.25*expected).max())]
    assert actual.shape == (len(x),2) and rate == 48000 and max(errors)<5e-5, errors
    seams = [float(abs(actual[i-32:i+32,0]-expected[i-32:i+32]).max()) for i in (192000,384000)]
    assert max(seams)<5e-5, seams
    full = master(output, directory/'master.wav')
    assert full['samples'] == len(x) and full['channels'] == 2
    print(json.dumps(dict(chunk_vs_whole_max_error=errors,seam_max_errors=seams,
                         reference=str(reference_path), master=full['verified'], samples=len(x), channels=2), indent=2))
