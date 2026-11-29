"""Run frozen-checkpoint verification and independent reference diagnostics."""
import argparse,json,subprocess,sys
from pathlib import Path
p=argparse.ArgumentParser()
p.add_argument('--run-root',type=Path,required=True)
p.add_argument('--report-root',type=Path,required=True)
p.add_argument('--trial-root',type=Path,required=True)
p.add_argument('--previous-model-dir',type=Path,required=True)
p.add_argument('--start-at',choices=('verify','evaluation','suppression','lifetech','summary','check'),default='verify')
a=p.parse_args();s=Path(__file__).resolve().parent
binary=s.parents[1]/'build/jcut_speech_restore'
model=a.run_root/'model';previous=a.previous_model_dir
manifest=a.trial_root/'training/techunity_speech/manifest.jsonl'
noise_source=previous.parent/'techunity-nonspeech-20261122/manifest.jsonl'
# Resolve moved clip paths in a separate evaluation manifest; preserve the
# original training manifest and all source hashes.
noise=a.run_root/'evaluation_noise_manifest.jsonl'
noise_rows=[json.loads(line) for line in noise_source.read_text().splitlines()]
for row in noise_rows:
    path=Path(row['path'])
    if not path.exists():
        row['path']=str(noise_source.parent/path.parent.name/path.name)
noise.write_text(''.join(json.dumps(row)+'\n' for row in noise_rows))
old=a.trial_root/'analysis/jcut_loiacono_preserving_20261122'
logs=a.run_root/'review_logs';logs.mkdir(exist_ok=True)
training=json.loads((model/'training.json').read_text())
if training['best_step']==0:raise SystemExit('No eligible new checkpoint; do not present the baseline as a new model')
stages=('verify','evaluation','suppression','lifetech','summary','check')
def run(stage,script,*args):
    if stages.index(stage)<stages.index(a.start_at):return
    command=[sys.executable,str(s/'run_logged.py'),'--output',str(logs/(script+'.log'))]
    for path in (manifest,noise,model/'best.pt',model/'training.json'):
        command+=['--input',str(path)]
    command+=['--',sys.executable,str(s/script),*map(str,args)]
    subprocess.run(command,check=True)
run('verify','verify_checkpoint.py','--model-dir',model,'--binary',binary,'--output',model/'verification.json')
run('evaluation','reference_evaluate.py','--manifest',manifest,'--previous-model',previous/'jcut_speech','--model',model/'jcut_speech','--binary',binary,'--output',a.report_root/'evaluation')
run('suppression','suppression_review.py','--binary',binary,'--model',model/'jcut_speech','--previous-model',previous/'jcut_speech','--speech-manifest',manifest,'--noise-manifest',noise,'--output',a.report_root/'suppression')
run('lifetech','evaluate.py','--binary',binary,'--model',model/'jcut_speech','--trial-root',a.trial_root,'--previous-output',old,'--output',a.report_root/'lifetech','--revision-label','Tech Unity reference-first')
life=a.report_root/'lifetech/report.html'
if life.exists():
    text=life.read_text().replace('href="clean/report.html"','href="../evaluation/report.html"').replace('href="suppression/report.html"','href="../suppression/report.html"')
    life.write_text(text)
run('summary','reference_summary.py','--run-root',a.run_root,'--report-root',a.report_root)
# Check all local links/audio and real browser playback; report logs separately.
if stages.index(a.start_at)<=stages.index('check'):
    for folder in ('evaluation','suppression','lifetech',''):
        path=a.report_root/folder/'report.html'
        command=[sys.executable,str(s/'check_reference_report.py'),'--report',str(path)]
        with (logs/('check-'+(folder or 'summary')+'.log')).open('w') as stream:
            subprocess.run(command,stdout=stream,stderr=subprocess.STDOUT,check=True)
print('Report:',a.report_root/'report.html',flush=True)
