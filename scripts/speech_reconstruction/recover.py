"""Offline echo/bandwidth waveform reconstruction, with explicit model receipts."""
import argparse,hashlib,json,tempfile,time
from pathlib import Path
import numpy as np
import soundfile as sf
from process import process
from recovery_recipe import load_recipe


def main():
    p=argparse.ArgumentParser();p.add_argument('--input',type=Path,required=True);p.add_argument('--output',type=Path,required=True)
    p.add_argument('--recipe',type=Path,required=True)
    p.add_argument('--binary',type=Path,default=Path(__file__).resolve().parents[2]/'build/jcut_speech_restore')
    a=p.parse_args();recipe=load_recipe(a.recipe);receipt=a.output.with_suffix('.recovery.json')
    if a.output.exists() or receipt.exists():p.error('Refusing to overwrite output or receipt')
    x,sr=sf.read(a.input,dtype='float32',always_2d=True)
    if len(x)==0 or not np.isfinite(x).all():p.error('Input must contain finite audio')
    a.output.parent.mkdir(parents=True,exist_ok=True);start=time.monotonic()
    sha=lambda path:hashlib.sha256(Path(path).read_bytes()).hexdigest()
    provenance=dict(input=str(a.input.resolve()),input_sha256=sha(a.input),binary_sha256=sha(a.binary),
        recipe=recipe,recipe_sha256=sha(a.recipe))
    for index,label in enumerate(('echo','bandwidth')):
        model=Path(recipe['models'][label]['prefix'])
        print(json.dumps(dict(stage=label,completed_stages=index,total_stages=2)),flush=True)
        with tempfile.TemporaryDirectory(dir=a.output.parent) as tmp:
            x=process(a.binary.resolve(),model.resolve(),x,sr,Path(tmp),strength=recipe[label+'_strength'],tile_frames=1024)
        sr=48000
    sf.write(a.output,x,48000,subtype='FLOAT')
    provenance.update(sample_rate=48000,samples=len(x),channels=x.shape[1],peak=float(abs(x).max()),
        output_sha256=sha(a.output),elapsed_seconds=time.monotonic()-start,
        method='native Vulkan waveform residual cascade: echo then bandwidth; no FFT; no loudness normalization',
        limitation='Missing detail is estimated from surviving audio; absent words are not verified.')
    receipt.write_text(json.dumps(provenance,indent=2));print(json.dumps(dict(stage='complete',output=str(a.output))),flush=True)

if __name__=='__main__':main()
