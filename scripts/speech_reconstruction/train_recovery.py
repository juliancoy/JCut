"""Train only on original Tech Unity train/validation audio; no test access."""
import argparse,hashlib,json,random,time
from pathlib import Path
import numpy as np
import torch
from torch.nn import functional as F
from recovery_model import RecoveryNet,RATE
from train import load_audio


def degrade(clean,rng,kind):
    """Direct FIR band limitation and independently sampled sparse room echoes."""
    y=clean.clone();b,n=y.shape
    if kind in ('bandwidth','combined'):
        taps=rng.choice((65,97,129))
        cut=torch.tensor([rng.uniform(2400,6500) for _ in range(b)],device=y.device)[:,None]
        k=torch.arange(-(taps//2),taps//2+1,device=y.device)[None]
        fir=2*cut/RATE*torch.sinc(2*cut/RATE*k)
        fir*=torch.hann_window(taps,periodic=False,device=y.device)[None];fir/=fir.sum(-1,keepdim=True)
        y=F.conv1d(y[None],fir[:,None],padding=taps//2,groups=b)[0]
    if kind in ('echo','combined'):
        dry=y.clone()
        for j in range(rng.randint(2,5)):
            delay=rng.randint(480,5760)
            gain=rng.uniform(.10,.38)/(1+j*.4)
            y[:,delay:]+=gain*dry[:,:-delay]
    return y


def measure(y,target):
    err=(y-target).square().mean(-1)
    power=target.square().mean(-1).clamp_min(1e-12)
    alpha=(y*target).sum(-1)/target.square().sum(-1).clamp_min(1e-12)
    sdr=10*torch.log10((alpha[:,None]*target).square().mean(-1).clamp_min(1e-12)/
                     (y-alpha[:,None]*target).square().mean(-1).clamp_min(1e-12))
    return dict(error=float((err/power).sqrt().mean()),sdr=float(sdr.mean()))


def loss(y,target,detail_weight=.1,high_band_weight=0.):
    # Sample-level phase and amplitude remain the primary target. First
    # differences also emphasize weak high-frequency detail without a GAN.
    base=(y-target).square().mean()
    delta=(y[...,1:]-y[...,:-1])-(target[...,1:]-target[...,:-1])
    detail_power=(target[...,1:]-target[...,:-1]).square().mean(-1).clamp_min(.01)
    value=base+detail_weight*(delta.square().mean(-1)/detail_power).mean()
    if high_band_weight:
        # Direct quadrature projections, not FFT bins. Magnitude envelopes
        # supervise estimated missing detail while waveform loss still anchors
        # phase and the original voice. No adversarial or transcript target.
        freq=torch.logspace(np.log10(4000),np.log10(16000),16,device=y.device)
        t=(torch.arange(1024,device=y.device)-511.5)/RATE
        window=torch.hann_window(1024,device=y.device)
        angle=2*torch.pi*freq[:,None]*t[None]
        bank=torch.cat((torch.cos(angle),torch.sin(angle)))*window[None]/window.sum()
        def envelope(x):
            z=F.conv1d(x[:,None],bank[:,None],stride=256)
            return (z[:,:16].square()+z[:,16:].square()+1e-10).sqrt()
        py,pc=envelope(y),envelope(target)
        value=value+high_band_weight*(torch.log(py+.001)-torch.log(pc+.001)).abs().mean()
    return value


def main():
    p=argparse.ArgumentParser();p.add_argument('--manifest',type=Path,required=True)
    p.add_argument('--output',type=Path,required=True);p.add_argument('--steps',type=int,default=12000)
    p.add_argument('--batch',type=int,default=8);p.add_argument('--initial',type=Path)
    p.add_argument('--edge-kernel',type=int,default=65)
    p.add_argument('--task',choices=('joint','echo','bandwidth'),default='joint')
    p.add_argument('--preservation-weight',type=float,default=8.)
    p.add_argument('--bandwidth-weight',type=float,default=4.)
    p.add_argument('--detail-weight',type=float,default=.1)
    p.add_argument('--learning-rate',type=float,default=3e-4)
    p.add_argument('--high-band-weight',type=float,default=0.)
    a=p.parse_args();a.output.mkdir(parents=True,exist_ok=False)
    torch.set_num_threads(4);torch.manual_seed(77123);rng=random.Random(77123)
    rows=[json.loads(l) for l in a.manifest.read_text().splitlines()]
    rows=[r for r in rows if r['split'] in ('train','validation')]
    if {r['source'] for r in rows}!={'/mnt/Cancer/PanelVid2TikTok/TechUnity/20260620_techunity.wav'}:raise ValueError('Unexpected source')
    # Input hashes are checked by load_audio; original targets are never enhanced.
    data={split:[load_audio(r).cuda() for r in rows if r['split']==split] for split in ('train','validation')}
    model=RecoveryNet(a.edge_kernel).cuda()
    if a.initial:model.load_state_dict(torch.load(a.initial,map_location='cuda',weights_only=True))
    opt=torch.optim.AdamW(model.parameters(),lr=a.learning_rate,weight_decay=1e-5)
    length=32768;margin=6144
    validation=[];vr=random.Random(31893)
    for i,x in enumerate(data['validation']):
        offset=(len(x)-length)//2;c=x[offset:offset+length][None]
        c=c/c.square().mean().sqrt().clamp_min(1e-7)
        validation.append((c,{k:degrade(c,vr,k) for k in ('clean','echo','bandwidth','combined')}))
    def validate():
        model.eval();groups={k:[] for k in ('clean','echo','bandwidth','combined')}
        with torch.no_grad():
            for c,conditions in validation:
                for k,x in conditions.items():
                    scale=x.square().mean(-1,keepdim=True).sqrt().clamp_min(1e-7)
                    y=model((x/scale)[:,None])[:,0]*scale
                    sl=slice(margin,-margin)
                    m=measure(y[:,sl],c[:,sl]);base=measure(x[:,sl],c[:,sl])
                    m['sdr_improvement']=m['sdr']-base['sdr'];m['relative_mse']=m['error']**2/max(base['error']**2,1e-12)
                    groups[k].append(m)
        model.train()
        return {k:{metric:float(np.mean([v[metric] for v in values])) for metric in values[0]} for k,values in groups.items()}
    baseline=validate();history=[dict(step=0,validation=baseline)];best=float('inf');best_step=0
    print(json.dumps(history[-1]),flush=True);start=time.monotonic();order=list(range(len(data['train'])));seen=set()
    for step in range(1,a.steps+1):
        batch=[]
        for _ in range(a.batch):
            if not order:order=list(range(len(data['train'])));rng.shuffle(order)
            i=order.pop();seen.add(i);v=data['train'][i];offset=rng.randrange(len(v)-length+1)
            batch.append(v[offset:offset+length])
        c=torch.stack(batch);c=c/c.square().mean(-1,keepdim=True).sqrt().clamp_min(1e-7)
        schedule=('clean','echo','bandwidth','combined') if a.task=='joint' else ('clean',a.task)
        kind=schedule[step%len(schedule)]
        x=degrade(c,rng,kind)
        # Mild noise is preserved here; the separately measured denoiser owns
        # noise rejection. This avoids turning reconstruction into a noise gate.
        if step%7==0:
            noise=torch.randn_like(x)*rng.uniform(.001,.03);x=x+noise;c=c+noise
        scale=x.square().mean(-1,keepdim=True).sqrt().clamp_min(1e-7)
        y=model((x/scale)[:,None])[:,0]*scale
        value=loss(y[:,margin:-margin],c[:,margin:-margin],a.detail_weight,a.high_band_weight)*({'clean':a.preservation_weight,'bandwidth':a.bandwidth_weight}.get(kind,1))
        if not torch.isfinite(value):raise RuntimeError('Nonfinite training loss')
        opt.zero_grad(set_to_none=True);value.backward();torch.nn.utils.clip_grad_norm_(model.parameters(),3);opt.step()
        if step%500==0 or step==a.steps:
            v=validate();selected=('echo','bandwidth','combined') if a.task=='joint' else (a.task,)
            score=sum(v[k]['relative_mse'] for k in selected)
            eligible=v['clean']['error']<=.04 and all(v[k]['sdr_improvement']>=.25 for k in selected)
            if eligible and score<best:
                best=score;best_step=step;torch.save(model.state_dict(),a.output/'best.pt')
            torch.save(model.state_dict(),a.output/'latest.pt')
            row=dict(step=step,validation=v,eligible=eligible,loss=float(value.detach()),elapsed=time.monotonic()-start)
            history.append(row);(a.output/'history.json').write_text(json.dumps(history,indent=2));print(json.dumps(row),flush=True)
    record=dict(architecture='waveform residual U-Net',task=a.task,edge_kernel=a.edge_kernel,steps=a.steps,best_step=best_step,train_clips_seen=len(seen),
        train_clips=len(data['train']),validation_clips=len(data['validation']),test_used=False,
        initial_checkpoint=str(a.initial) if a.initial else None,initial_sha256=hashlib.sha256(a.initial.read_bytes()).hexdigest() if a.initial else None,
        preservation_weight=a.preservation_weight,bandwidth_weight=a.bandwidth_weight,detail_weight=a.detail_weight,high_band_weight=a.high_band_weight,learning_rate=a.learning_rate,
        target='unmodified Tech Unity waveform; resampled to 48kHz, uniform gain only',
        manifest_sha256=hashlib.sha256(a.manifest.read_bytes()).hexdigest(),parameters=sum(p.numel() for p in model.parameters()),
        eligibility='clean relative RMS error <=4%; mean SI-SDR improvement >=0.25dB in selected task(s)',
        selection='minimum summed validation relative MSE among eligible checkpoints')
    (a.output/'training.json').write_text(json.dumps(record,indent=2));print(json.dumps(record),flush=True)

if __name__=='__main__':main()
