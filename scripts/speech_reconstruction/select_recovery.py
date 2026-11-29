"""Choose cascade strengths on validation only; freeze before test rendering."""
import argparse,hashlib,json,random,tempfile
from pathlib import Path
import numpy as np
import torch
from recovery_model import RecoveryNet,restore,export_ncnn
from train import load_audio
from train_recovery import degrade,measure


def main():
    p=argparse.ArgumentParser();p.add_argument('--manifest',type=Path,required=True)
    p.add_argument('--run-root',type=Path,required=True);p.add_argument('--bandwidth-dir',type=Path);p.add_argument('--output',type=Path)
    p.add_argument('--endpoint-fade',action='store_true')
    p.add_argument('--fixed-echo-strength',type=float,help='Revalidate an existing strength without changing it')
    a=p.parse_args();torch.set_num_threads(4)
    folders={label:a.run_root/('model-'+label) for label in ('echo','bandwidth')}
    if a.bandwidth_dir:folders['bandwidth']=a.bandwidth_dir
    output=a.output or a.run_root/'recipe.json'
    if output.exists():raise RuntimeError('Refusing to overwrite frozen recipe')
    stem='jcut_recovery_fade' if a.endpoint_fade else 'jcut_recovery'
    models=[]
    for label in ('echo','bandwidth'):
        folder=folders[label];record=json.loads((folder/'training.json').read_text())
        if not record['best_step']:raise RuntimeError('No eligible '+label+' checkpoint')
        m=RecoveryNet(record['edge_kernel']).cuda().eval();m.load_state_dict(torch.load(folder/'best.pt',weights_only=True))
        with tempfile.TemporaryDirectory(dir=folder) as tmp:
            prefix=Path(tmp)/stem;export_ncnn(m,prefix,endpoint_fade=a.endpoint_fade)
            for suffix in ('.param','.bin','.meta'):
                dest=folder/(stem+suffix);data=prefix.with_suffix(suffix).read_bytes()
                if dest.exists():
                    if dest.read_bytes()!=data:raise RuntimeError('Refusing to replace a different exported model')
                else:dest.write_bytes(data)
        models.append(m)
    rows=[json.loads(l) for l in a.manifest.read_text().splitlines() if json.loads(l)['split']=='validation']
    strengths=(a.fixed_echo_strength,) if a.fixed_echo_strength is not None else (.25,.5,.75,1.)
    if any(not 0<=s<=1 for s in strengths):raise ValueError('Invalid fixed strength')
    rng=random.Random(31893);scores={s:{k:[] for k in ('clean','echo','bandwidth','combined')} for s in strengths}
    # Match the declared validation corruption seed, then evaluate the complete
    # cascade. Input targets remain the original source for every condition.
    with torch.no_grad():
        for row in rows:
            c=load_audio(row).cuda();n=32768;start=(len(c)-n)//2;c=c[start:start+n][None]
            c=c/c.square().mean().sqrt().clamp_min(1e-7)
            for kind in ('clean','echo','bandwidth','combined'):
                x=degrade(c,rng,kind);echo=restore(models[0],x,32768,endpoint_fade=a.endpoint_fade)
                sl=slice(6144,-6144);baseline=measure(x[:,sl],c[:,sl])
                for strength in scores:
                    first=x+strength*(echo-x);out=restore(models[1],first,32768,endpoint_fade=a.endpoint_fade)
                    m=measure(out[:,sl],c[:,sl]);m['improvement_db']=m['sdr']-baseline['sdr']
                    m['relative_mse']=m['error']**2/max(baseline['error']**2,1e-12);scores[strength][kind].append(m)
    summaries={str(s):{k:{metric:float(np.mean([m[metric] for m in values])) for metric in values[0]} for k,values in kinds.items()} for s,kinds in scores.items()}
    eligible={s:v for s,v in summaries.items() if v['clean']['error']<=.04 and v['echo']['improvement_db']>=.25 and v['bandwidth']['improvement_db']>=.25 and v['combined']['improvement_db']>=.25}
    output.with_suffix('.validation.json').write_text(json.dumps(dict(scores=summaries,eligible=list(eligible)),indent=2))
    if not eligible:raise RuntimeError('No cascade meets clean/echo/bandwidth/combined validation guards')
    selected=min(eligible,key=lambda s:sum(eligible[s][k]['relative_mse'] for k in ('echo','bandwidth','combined')))
    recipe=dict(version=1,echo_strength=float(selected),bandwidth_strength=1.,endpoint_fade=a.endpoint_fade,selection_split='validation',
        selection=('fixed previously selected strength, revalidated' if a.fixed_echo_strength is not None else 'minimum summed relative MSE')+'; clean error <=4%, each corrupted category improves mean SI-SDR >=0.25dB',
        models={label:dict(prefix=str((folders[label]/stem).resolve()),
            hashes={suffix:hashlib.sha256((folders[label]/(stem+suffix)).read_bytes()).hexdigest() for suffix in ('.param','.bin','.meta')}) for label in ('echo','bandwidth')},
        validation=eligible[selected],test_used=False)
    output.write_text(json.dumps(recipe,indent=2));print(json.dumps(recipe,indent=2))

if __name__=='__main__':main()
