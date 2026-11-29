"""Reference-first fine-tuning: Tech Unity is the unchanged waveform target.

Penalizes local damage that a whole-crop average can hide. Checkpoints are
selected using validation speech preservation, subject to explicit restoration
and noise-suppression regression limits. No test excerpts enter training.
"""
import argparse
import hashlib
import json
import random
import shutil
import time
from pathlib import Path

import torch
from model import SpeechRestorer, LoiaconoTransform, RATE, features, smooth_log_gain, export_ncnn
from train import degrade, load_audio, objective


def local_preservation_error(pred, clean, window=960, hop=480):
    """Relative error in active 20 ms windows; quiet consonants retain weight.

    Ignore windows below 1% of the clip mean energy to avoid division by silence.
    All thresholds are relative, preserving equal treatment of quiet speakers.
    """
    power = clean.unfold(-1, window, hop).square().mean(-1)
    error = (pred-clean).unfold(-1, window, hop).square().mean(-1)
    floor = clean.square().mean(-1, keepdim=True).clamp_min(1e-12)*.01
    active = power >= floor
    relative = torch.sqrt((error+1e-16)/power.clamp_min(1e-12))
    values = relative[active]
    if values.numel() == 0:
        return pred.sum()*0
    return values.topk(max(1, (values.numel()+3)//4)).values.mean()


def preservation_loss(model, clean, transform):
    z = transform.analyze(clean)
    log_gain = smooth_log_gain(model(features(z, model.version)))
    pred = transform.synthesize(z * log_gain.exp(), clean.shape[-1])
    # Relative waveform RMS gives quiet and loud voices equal importance.
    # The coefficient term discourages cancelling alterations in the redundant bank.
    wave = ((pred-clean).square().mean(-1)+1e-12).sqrt()/clean.square().mean(-1).sqrt().clamp_min(1e-6)
    coeff = (z.abs().square()*(log_gain.exp()-1).square()).mean((-1,-2))
    coeff = (coeff+1e-14).sqrt()/z.abs().square().mean((-1,-2)).sqrt().clamp_min(1e-6)
    return (wave + .25*coeff).mean() + .5*local_preservation_error(pred, clean), wave, pred


def main():
    p=argparse.ArgumentParser()
    p.add_argument('--manifest',type=Path,required=True)
    p.add_argument('--noise-manifest',type=Path,required=True)
    p.add_argument('--initial',type=Path,required=True)
    p.add_argument('--output',type=Path,required=True)
    p.add_argument('--steps',type=int,default=3000)
    p.add_argument('--preservation-weight',type=float,default=.1)
    p.add_argument('--max-restoration-regression',type=float,default=.05)
    p.add_argument('--max-noise-loss-db',type=float,default=1.0)
    a=p.parse_args()
    if a.steps<1 or a.preservation_weight<=0: p.error('Positive steps and preservation weight required')
    a.output.mkdir(parents=True,exist_ok=False)
    torch.set_num_threads(4)
    torch.manual_seed(20261123)
    rng=random.Random(20261123)
    gen=torch.Generator(device='cuda').manual_seed(20261123)
    rows=[json.loads(s) for s in a.manifest.read_text().splitlines()]
    negatives=[json.loads(s) for s in a.noise_manifest.read_text().splitlines()]
    rows=[r for r in rows if r['split'] in ('train','validation')]
    negatives=[r for r in negatives if r['split'] in ('train','validation')]
    allowed='/mnt/Cancer/PanelVid2TikTok/TechUnity/20260620_techunity.wav'
    if {r['source'] for r in rows+negatives}!={allowed}:raise RuntimeError('Unexpected training source')
    def data(items,split):return [load_audio(r).cuda() for r in items if r['split']==split]
    train,val=data(rows,'train'),data(rows,'validation')
    noise,val_noise=data(negatives,'train'),data(negatives,'validation')
    basis=a.initial/'loiacono_basis.npz'
    shutil.copy2(basis,a.output/'loiacono_basis.npz')
    transform=LoiaconoTransform(basis).cuda()
    model=SpeechRestorer(version=3).cuda()
    model.load_state_dict(torch.load(a.initial/'best.pt',map_location='cuda',weights_only=True))
    opt=torch.optim.AdamW(model.parameters(),lr=1e-4,weight_decay=1e-4)
    length=RATE//4
    # Fixed centered clean crops and fixed corruptions from every validation clip.
    validation=[]
    vg=torch.Generator(device='cuda').manual_seed(81203)
    for i in range(0,len(val),2):
        clean=torch.stack([v[(len(v)-length)//2:(len(v)-length)//2+length] for v in val[i:i+2]])
        clean=clean/clean.square().mean(-1,keepdim=True).sqrt().clamp_min(1e-6)*.03
        n=torch.stack([val_noise[j%len(val_noise)][:length] for j in range(i,i+len(clean))])
        noisy,target=degrade(clean,vg,n)
        validation.append((clean,noisy,target))
    def validate():
        model.eval()
        with torch.no_grad():
            base=identity=0.; errors=[];gains=[];local_errors=[]
            for clean,noisy,target in validation:
                base+=float(objective(model,noisy,target,transform))*len(clean)
                penalty,err,pred=preservation_loss(model,clean,transform)
                identity+=float(penalty)*len(clean)
                local_errors.append(float(local_preservation_error(pred,clean)))
                errors.extend(err.cpu().tolist())
                gains.extend((20*torch.log10((pred*clean).sum(-1).abs()/clean.square().sum(-1))).cpu().tolist())
            attenuation=[]
            for n in val_noise:
                n=n[:length][None];z=transform.analyze(n)
                y=transform.synthesize(z*smooth_log_gain(model(features(z,3))).exp(),length)
                attenuation.append(float(-10*torch.log10(y.square().mean()/n.square().mean())))
        model.train()
        return dict(local_error_mean=sum(local_errors)/len(local_errors),score=(base+a.preservation_weight*identity)/len(val),restoration_loss=base/len(val),preservation_loss=identity/len(val),clean_relative_error_mean=sum(errors)/len(errors),clean_relative_error_max=max(errors),clean_gain_db_mean=sum(gains)/len(gains),clean_gain_db_min=min(gains),noise_attenuation_db=attenuation)
    baseline=validate();best=baseline['preservation_loss'];best_step=0
    # Bounds fixed before training. Returning identity is not an acceptable win.
    def eligible(score):
        return (score['restoration_loss'] <= baseline['restoration_loss']*(1+a.max_restoration_regression)
            and all(new >= old-a.max_noise_loss_db for new,old in
                zip(score['noise_attenuation_db'],baseline['noise_attenuation_db'])))
    torch.save(model.state_dict(),a.output/'best.pt')
    history=[dict(step=0,**baseline)]
    print(json.dumps(history[-1]),flush=True)
    start=time.monotonic();order=list(range(len(train)));used=set()
    for step in range(1,a.steps+1):
        crops=[];ns=[]
        for _ in range(2):
            if not order:order=list(range(len(train)));rng.shuffle(order)
            i=order.pop();used.add(i);v=train[i];offset=rng.randint(0,len(v)-length)
            crops.append(v[offset:offset+length])
            v=rng.choice(noise);offset=rng.randint(0,len(v)-length);ns.append(v[offset:offset+length])
        clean=torch.stack(crops)
        # An uncorrupted copy is always retained, including when the corruption
        # sampler creates a noise-only example or masks speech with a pause.
        levels=10**((-38+22*torch.rand((2,1),device='cuda',generator=gen))/20)
        identity=clean/clean.square().mean(-1,keepdim=True).sqrt().clamp_min(1e-6)*levels
        noisy,target=degrade(clean,gen,torch.stack(ns))
        opt.zero_grad(set_to_none=True)
        reconstruction=objective(model,noisy,target,transform)
        preservation,_,_=preservation_loss(model,identity,transform)
        loss=reconstruction+a.preservation_weight*preservation
        if not torch.isfinite(loss):raise RuntimeError('Nonfinite loss')
        loss.backward();torch.nn.utils.clip_grad_norm_(model.parameters(),3);opt.step()
        if step%200==0 or step==a.steps:
            score=validate()
            if eligible(score) and score['preservation_loss']<best:
                best=score['preservation_loss'];best_step=step;torch.save(model.state_dict(),a.output/'best.pt')
            row=dict(step=step,eligible=eligible(score),training_loss=float(loss.detach()),elapsed_seconds=time.monotonic()-start,**score)
            history.append(row);(a.output/'history.json').write_text(json.dumps(history,indent=2));print(json.dumps(row),flush=True)
    model.load_state_dict(torch.load(a.output/'best.pt',weights_only=True));final=validate()
    model.eval();export_ncnn(model,a.output/'jcut_speech',transform)
    record=dict(revision='techunity-reference-first-v7',status='experimental',steps=a.steps,best_step=best_step,initial_checkpoint=str(a.initial/'best.pt'),initial_sha256=hashlib.sha256((a.initial/'best.pt').read_bytes()).hexdigest(),preservation_weight=a.preservation_weight,max_restoration_regression=a.max_restoration_regression,max_noise_loss_db=a.max_noise_loss_db,selection='minimum validation preservation loss subject to restoration/noise guards',reference_policy='Tech Unity unmodified waveform is ground truth; no target denoising or mastering',train_clips=len(train),train_clips_seen=len(used),validation_clips=len(val),train_noise_clips=len(noise),validation_noise_clips=len(val_noise),test_used_for_training=False,crop_seconds=.25,training_backend='PyTorch CUDA',fft_used=False,model_version=3,baseline=baseline,selected=final,elapsed_seconds=time.monotonic()-start,source_manifest_sha256=hashlib.sha256(a.manifest.read_bytes()).hexdigest(),noise_manifest_sha256=hashlib.sha256(a.noise_manifest.read_bytes()).hexdigest())
    (a.output/'training.json').write_text(json.dumps(record,indent=2))
    (a.output/'training_sources.json').write_text(json.dumps(rows,indent=2))
    (a.output/'noise_sources.json').write_text(json.dumps(negatives,indent=2))
    print(json.dumps(record),flush=True)

if __name__=='__main__':main()
