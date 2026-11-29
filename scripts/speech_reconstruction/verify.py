"""Meaningful DSP/CPU/Vulkan parity and tiling regression checks."""
import argparse
import json
import subprocess
import tempfile
from pathlib import Path

import numpy as np
import torch
from model import SpeechRestorer, LoiaconoTransform, export_ncnn, restore


def main():
    p=argparse.ArgumentParser()
    p.add_argument('--binary',type=Path,required=True)
    p.add_argument('--output',type=Path,required=True)
    p.add_argument('--basis',type=Path,required=True)
    p.add_argument('--version',type=int,choices=(2,3),default=3)
    args=p.parse_args()
    torch.set_num_threads(4)
    torch.manual_seed(29)
    rng=np.random.default_rng(84)
    model=SpeechRestorer(version=args.version).eval()
    transform=LoiaconoTransform(args.basis)
    # A nonidentity network is necessary to detect channel/weight export errors.
    torch.nn.init.normal_(model.convs[-1].weight,std=.1)
    torch.nn.init.constant_(model.convs[-1].bias,-.25)
    results=[]
    with tempfile.TemporaryDirectory(dir=args.output.parent) as tmp:
        d=Path(tmp);export_ncnn(model,d/'test_model',transform)
        def run(name,x,extra):
            inp=d/(name+'.in');out=d/(name+'.out');np.asarray(x,dtype='<f4').tofile(inp)
            cmd=[str(args.binary.resolve()),'--model',str(d/'test_model'),'--input',str(inp),'--output',str(out)]+extra
            completed=subprocess.run(cmd,check=True,capture_output=True,text=True)
            y=np.fromfile(out,dtype='<f4');assert len(y)==len(x) and np.isfinite(y).all()
            return y,completed.stderr
        x=rng.normal(0,.08,96017).astype('float32')
        x[20000:40000]+= .1*np.sin(np.arange(20000)*2*np.pi*331/48000)
        for name,signal in [('short',x[:3]),('impulse',np.eye(1,9001,4500,dtype='float32')[0]),
                            ('dc',np.full(12000,.1,dtype='float32')),
                            ('nyquist',(.1*(-1.)**np.arange(12000)).astype('float32')),
                            ('long',x)]:
            y,_=run('identity_'+name,signal,['--identity'])
            err=float(np.max(abs(y-signal)));assert err<1e-5,(name,err)
            results.append(dict(check='identity_'+name,max_error=err))
        with torch.no_grad():expected=restore(model,torch.from_numpy(x)[None],transform)[0][0].numpy()
        assert float(np.max(abs(expected-x))) > .01, 'nonidentity fixture must change the audio'
        cpu,_=run('cpu',x,['--cpu','--tile-frames','37'])
        gpu,log=run('gpu',x,['--tile-frames','128'])
        gpu_small,_=run('gpu_small',x,['--tile-frames','19'])
        assert 'backend=Vulkan' in log
        for name,a,b in [('torch_cpu',expected,cpu),('torch_vulkan',expected,gpu),('tile_invariance',gpu,gpu_small)]:
            error=float(np.max(abs(a-b)));assert error<5e-5,(name,error)
            results.append(dict(check=name,max_error=error))
        silence,_=run('silence',np.zeros(48017,dtype='float32'),[])
        assert np.count_nonzero(silence)==0
        results.append(dict(check='digital_silence',nonzero_samples=0))
        if args.version == 3:
            quiet,_=run('level_invariance',x*.05,[])
            error=float(np.max(abs(quiet-gpu*.05)))
            assert error<5e-6, error
            results.append(dict(check='quiet_level_invariance',max_error=error))
        # Short signals must survive both the learned model and the dual bank.
        tiny,_=run('tiny_gpu',x[:3],[])
        assert len(tiny)==3
        bad=d/'nan.in';np.array([np.nan],dtype='<f4').tofile(bad)
        rejected=subprocess.run([str(args.binary.resolve()),'--model',str(d/'test_model'),'--identity','--input',str(bad),'--output',str(d/'bad.out')],capture_output=True)
        assert rejected.returncode!=0 and not (d/'bad.out').exists()
        results.append(dict(check='nonfinite_input_rejected',passed=True))
    args.output.write_text(json.dumps(results,indent=2))
    print(json.dumps(results,indent=2))


if __name__=='__main__':main()
