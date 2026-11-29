"""Offline CPU ASR consistency audit; transcripts are not ground truth or WER."""
import hashlib
import importlib.metadata
import json
from pathlib import Path

from faster_whisper import WhisperModel

root = Path('/work')
dest = root/'analysis/phone_restored_20261123'
config = dict(model='/cache/hub/models--Systran--faster-whisper-large-v3/snapshots/edaa852ec7e145841d8ffdb056a99866b5f0a478',
              device='cpu',compute_type='int8',cpu_threads=8,
              settings=dict(language='en',beam_size=5,temperature=0,condition_on_previous_text=False,vad_filter=False),
              packages={p:importlib.metadata.version(p) for p in ('faster-whisper','ctranslate2')},
              limitation='Both variants are recognized with identical settings. Differences are review cues, not measured word errors; no human-verified transcript is available.')
def sha(path):
    with Path(path).open('rb') as f:
        return hashlib.file_digest(f,'sha256').hexdigest()
config['model_sha256'] = sha(Path(config['model'])/'model.bin')
if (dest/'word-audit.jsonl').exists():
    raise SystemExit('Audit exists; reuse its recorded result')
(dest/'word-audit-config.json').write_text(json.dumps(config,indent=2))
model = WhisperModel(config['model'],device='cpu',compute_type='int8',cpu_threads=8,local_files_only=True)
rows = json.loads((dest/'measurements.json').read_text())['excerpts']
with (dest/'word-audit.jsonl').open('x') as stream:
    for row in rows:
        for index in (0,3):
            variant = row['variants'][index]
            path = root/Path(variant['source']).relative_to('/mnt/Cancer/PanelVid2TikTok/LifeTech/restoration_trial_20261121')
            digest = sha(path)
            if digest != variant['source_sha256']:
                raise RuntimeError('Audited audio differs from review audio')
            segments, _ = model.transcribe(str(path),**config['settings'])
            segments = [dict(start=s.start,end=s.end,text=s.text) for s in segments]
            record = dict(id=row['id'],method=variant['label'],sha256=digest,text=' '.join(s['text'].strip() for s in segments),segments=segments)
            stream.write(json.dumps(record)+'\n');stream.flush()
            print(json.dumps(record),flush=True)
