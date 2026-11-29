"""Exercise nonzero residuals, real exported weights, endpoints and native tiles."""
import argparse,json,subprocess,tempfile
from pathlib import Path
import numpy as np
import torch
from recovery_model import RecoveryNet,restore,export_ncnn


def main():
    p=argparse.ArgumentParser();p.add_argument('--binary',type=Path,required=True)
    p.add_argument('--checkpoint',type=Path);p.add_argument('--output',type=Path,required=True)
    p.add_argument('--endpoint-fade',action='store_true')
    a=p.parse_args();a.output.mkdir(parents=True,exist_ok=False)
    torch.set_num_threads(4);torch.manual_seed(9181)
    model=RecoveryNet().eval()
    if a.checkpoint:model.load_state_dict(torch.load(a.checkpoint,map_location='cpu',weights_only=True))
    else:torch.nn.init.normal_(model.head.weight,std=.002)
    prefix=a.output/'jcut_recovery';export_ncnn(model,prefix,endpoint_fade=a.endpoint_fade)
    rng=np.random.default_rng(87113);x=rng.normal(0,.03,33127).astype('float32')
    with torch.no_grad():expected=restore(model,torch.from_numpy(x)[None],16384,endpoint_fade=a.endpoint_fade)[0].numpy()
    results=[]
    def native(x,label,tile=256,cpu=False):
        inp=a.output/(label+'.in.f32');out=a.output/(label+'.out.f32');x.tofile(inp)
        command=[str(a.binary.resolve()),'--model',str(prefix),'--input',str(inp),'--output',str(out),'--tile-frames',str(tile)]
        if cpu:command.append('--cpu')
        with (a.output/(label+'.log')).open('w') as log:subprocess.run(command,stdout=log,stderr=log,check=True)
        y=np.fromfile(out,dtype='float32');assert y.shape==x.shape and np.isfinite(y).all()
        return y
    def check(name,x,y,limit=2e-5):
        err=float(np.max(abs(x-y)));results.append(dict(check=name,max_error=err,passed=err<limit));assert err<limit,results[-1]
    gpu=native(x,'gpu');check('pytorch_vulkan',gpu,expected)
    if a.endpoint_fade:
        assert gpu[0]==x[0] and gpu[-1]==x[-1]
        results.append(dict(check='recording_endpoints_exact',passed=True))
    check('pytorch_cpu',native(x,'cpu',cpu=True),expected)
    check('tile_boundaries',native(x,'tile',tile=128),gpu)
    check('level_invariance',native(x*.1,'quiet'),gpu*.1)
    silent=native(np.zeros(1057,dtype='float32'),'silence')
    assert np.count_nonzero(silent)==0;results.append(dict(check='silence',passed=True))
    (a.output/'verification.json').write_text(json.dumps(results,indent=2));print(json.dumps(results,indent=2))

if __name__=='__main__':main()
