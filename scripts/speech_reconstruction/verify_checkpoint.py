"""Compare a saved trained checkpoint with its actual exported Vulkan weights."""
import argparse,json,subprocess,tempfile
from pathlib import Path
import numpy as np
import torch
from model import SpeechRestorer,LoiaconoTransform,restore

p=argparse.ArgumentParser()
p.add_argument('--model-dir',type=Path,required=True)
p.add_argument('--binary',type=Path,required=True)
p.add_argument('--output',type=Path,required=True)
a=p.parse_args()
if a.output.exists():raise SystemExit('Output exists')
torch.set_num_threads(4)
m=SpeechRestorer(version=3).eval()
m.load_state_dict(torch.load(a.model_dir/'best.pt',map_location='cpu',weights_only=True))
t=LoiaconoTransform(a.model_dir/'loiacono_basis.npz')
rng=np.random.default_rng(9918)
x=rng.normal(0,.04,24017).astype('float32')+.08*np.sin(np.arange(24017)*2*np.pi*227/48000).astype('float32')
checks=[]
with tempfile.TemporaryDirectory() as tmp:
 d=Path(tmp)
 def run(name,signal,extra=()):
  inp=d/(name+'.in');out=d/(name+'.out');np.asarray(signal,dtype='<f4').tofile(inp)
  r=subprocess.run([str(a.binary.resolve()),'--model',str(a.model_dir.resolve()/'jcut_speech'),'--input',str(inp),'--output',str(out),*extra],check=True,capture_output=True,text=True)
  y=np.fromfile(out,dtype='<f4')
  assert y.shape==signal.shape and np.isfinite(y).all()
  if '--cpu' not in extra:assert 'backend=Vulkan' in r.stderr
  return y
 with torch.no_grad():expected=restore(m,torch.from_numpy(x)[None],t)[0][0].numpy()
 gpu=run('vulkan',x)
 cpu=run('cpu',x,('--cpu',))
 tiled=run('small_tiles',x,('--tile-frames','19'))
 large_tiles=run('large_tiles',x,('--tile-frames','512'))
 for name,y in [('checkpoint_vulkan_parity',gpu),('checkpoint_cpu_parity',cpu)]:
  error=float(abs(expected-y).max());assert error<5e-5,(name,error)
  checks.append(dict(check=name,max_error=error,passed=True))
 error=float(abs(gpu-tiled).max());assert error<5e-5,error
 checks.append(dict(check='trained_tile_invariance',max_error=error,passed=True))
 error=float(abs(gpu-large_tiles).max());assert error<5e-5,error
 checks.append(dict(check='trained_large_tile_invariance',max_error=error,passed=True))
 quiet=run('quiet',x*.05);error=float(abs(quiet-gpu*.05).max());assert error<5e-6,error
 checks.append(dict(check='trained_level_invariance',max_error=error,passed=True))
 silence=run('silence',np.zeros(24017,dtype='float32'));assert not np.count_nonzero(silence)
 checks.append(dict(check='trained_silence',nonzero_samples=0,passed=True))
a.output.write_text(json.dumps(checks,indent=2));print(json.dumps(checks,indent=2))
