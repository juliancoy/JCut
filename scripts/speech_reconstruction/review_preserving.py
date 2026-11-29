"""Render and log a completed preservation candidate in dependency order."""
import argparse,subprocess,sys
from pathlib import Path
p=argparse.ArgumentParser()
p.add_argument('--model-dir',type=Path,required=True)
p.add_argument('--trial-root',type=Path,required=True)
p.add_argument('--previous-model-dir',type=Path,required=True)
p.add_argument('--previous-report',type=Path,required=True)
p.add_argument('--noise-manifest',type=Path,required=True)
p.add_argument('--output',type=Path,required=True)
p.add_argument('--start-at',choices=('verify','evaluate','suppression','clean','summary'),default='verify')
p.add_argument('--attempt',default='',help='Suffix for new logs when resuming a failed stage')
a=p.parse_args()
s=Path(__file__).resolve().parent
binary=s.parents[1]/'build/jcut_speech_restore'
model=a.model_dir/'jcut_speech'
previous=a.previous_model_dir/'jcut_speech'
manifest=a.trial_root/'training/techunity_speech/manifest.jsonl'
logs=a.model_dir/'review-logs';logs.mkdir(exist_ok=True)
inputs=[a.model_dir/'best.pt',a.model_dir/'training.json',manifest,a.noise_manifest,a.trial_root/'analysis/trials.json',a.previous_report/'model_provenance.json']
for base in (model,previous):
 inputs += [Path(str(base)+suffix) for suffix in ('.param','.bin','.meta','.analysis.param','.analysis.bin','.synthesis.param','.synthesis.bin')]

def run(name,script,*args):
 stages=('verify','evaluate','suppression','clean','summary')
 if stages.index(name)<stages.index(a.start_at):return
 suffix='-'+a.attempt if a.attempt else ''
 command=[sys.executable,str(s/'run_logged.py'),'--output',str(logs/(name+suffix+'.log'))]
 for path in inputs:command+=['--input',str(path)]
 command+=['--',sys.executable,str(s/script),*map(str,args)]
 subprocess.run(command,check=True)

run('verify','verify_checkpoint.py','--model-dir',a.model_dir,'--binary',binary,'--output',a.model_dir/'verification.json')
run('evaluate','evaluate.py','--binary',binary,'--model',model,'--trial-root',a.trial_root,'--previous-output',a.previous_report,'--output',a.output,'--revision-label','speech preservation')
run('suppression','suppression_review.py','--binary',binary,'--model',model,'--previous-model',previous,'--speech-manifest',manifest,'--noise-manifest',a.noise_manifest,'--previous-review',a.previous_report/'suppression','--output',a.output/'suppression')
run('clean','clean_review.py','--binary',binary,'--model',model,'--previous-model',previous,'--manifest',manifest,'--output',a.output/'clean','--count','12')
run('summary','summarize_preserving.py','--output',a.output,'--training',a.model_dir/'training.json')
print('Report:',a.output/'report.html',flush=True)
