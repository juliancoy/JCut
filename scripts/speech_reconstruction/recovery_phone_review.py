"""Apply the frozen reconstruction cascade to existing LifeTech review excerpts."""
import argparse,hashlib,html,json,tempfile
from pathlib import Path
import soundfile as sf
from process import process
from recovery_recipe import load_recipe
from reference_evaluate import rms


def main():
    p=argparse.ArgumentParser();p.add_argument('--trial-root',type=Path,required=True)
    p.add_argument('--recipe',type=Path,required=True);p.add_argument('--binary',type=Path,required=True)
    p.add_argument('--output',type=Path,required=True);a=p.parse_args();a.output.mkdir(parents=True,exist_ok=False)
    recipe=load_recipe(a.recipe);sha=lambda p:hashlib.sha256(Path(p).read_bytes()).hexdigest()
    trials=[r for r in json.loads((a.trial_root/'analysis/trials.json').read_text()) if r['group']=='lifetech']
    parts=['<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width"><title>LifeTech echo and bandwidth reconstruction</title><style>body{font:16px/1.5 system-ui;max-width:1150px;margin:30px auto;padding:20px;background:#f4f6f9;color:#172635}section{background:white;padding:20px;margin:20px 0}.players{display:flex;flex-wrap:wrap;gap:20px}audio{display:block;width:250px}</style><h1>LifeTech: echo and bandwidth reconstruction</h1><p>The same frozen cascade is applied to the original audio and to the previous reference-first denoiser output. Every player in a row uses one common gain. These recordings have no aligned clean reference, so this page supports listening comparison; it does not prove exact voice recovery.</p><p><a href="../evaluation/report.html">Paired Tech Unity tests</a> · <a href="listening.json">Audio provenance</a></p>']
    records=[]
    for i,row in enumerate(trials):
        src=a.trial_root/row['input']
        if sha(src)!=row['sha256']:raise RuntimeError('LifeTech source hash mismatch')
        prev=a.trial_root/'analysis/techunity_reference_20261123/lifetech'/(row['id']+'.wav')
        variants=[]
        for label,path in [('Original',src),('Previous denoiser',prev)]:
            x,sr=sf.read(path,dtype='float32',always_2d=True);variants.append((label,x))
            y=x
            for stage in ('echo','bandwidth'):
                with tempfile.TemporaryDirectory(dir=a.output) as tmp:
                    y=process(a.binary.resolve(),Path(recipe['models'][stage]['prefix']),y,sr,Path(tmp),strength=recipe[stage+'_strength'],tile_frames=1024)
                sr=48000
            variants.append((label+' + reconstruction',y))
        gain=min(.03/rms(variants[0][1]),.7/max(float(abs(v).max()) for _,v in variants))
        parts.append(f'<section><h2>{html.escape(row["id"])}</h2><div class="players">')
        for j,(label,y) in enumerate(variants):
            name=f'{i}_{j}.wav';raw=f'{i}_{j}_raw.wav'
            sf.write(a.output/name,y*gain,48000,subtype='PCM_24');sf.write(a.output/raw,y,48000,subtype='FLOAT')
            records.append(dict(clip=i,kind='lifetech',method=label,audition_gain=gain,audition_file=name,raw_file=raw,
                original_sha256=row['sha256'],previous_denoiser_sha256=sha(prev),samples=len(y),channels=y.shape[1]))
            parts.append(f'<label>{html.escape(label)}<audio controls preload="none" src="{name}"></audio></label>')
        parts.append('</div></section>');print(row['id'],flush=True)
    (a.output/'metrics.json').write_text(json.dumps(records,indent=2))
    (a.output/'listening.json').write_text(json.dumps(dict(recipe=recipe,records=records),indent=2))
    (a.output/'report.html').write_text('\n'.join(parts)+'</html>')

if __name__=='__main__':main()
