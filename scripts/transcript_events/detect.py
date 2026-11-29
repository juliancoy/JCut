"""CUDA AST audience-event scan; source-time evidence, no transcript mutation."""
import argparse
import json
from pathlib import Path
import time
import numpy as np
import soundfile as sf
import torch
from transformers import ASTFeatureExtractor, ASTForAudioClassification

MODEL = 'MIT/ast-finetuned-audioset-10-10-0.4593'
REVISION = 'f826b80d28226b62986cc218e5cec390b1096902'

def runs(rows, label, duration):
    result, current = [], []
    for row in rows + [{'time': duration + 100, label: 0}]:
        if current and (row['time'] - current[-1]['time'] > 1.5 or row[label] < .2):
            peak = max(x[label] for x in current)
            if peak >= .5 and len(current) >= 2:
                result.append({'start': max(0, current[0]['time'] - .7),
                               'end': min(duration, current[-1]['time'] + .7),
                               'label': label, 'confidence': peak})
            current = []
        if row[label] >= .2:
            current.append(row)
    return result

def main():
    p = argparse.ArgumentParser()
    p.add_argument('audio', type=Path)
    p.add_argument('output', type=Path)
    a = p.parse_args()
    if a.output.exists():
        raise SystemExit('Output exists; refusing to overwrite analysis')
    torch.set_num_threads(4)
    assert torch.cuda.is_available(), 'CUDA is required'
    processor = ASTFeatureExtractor.from_pretrained(MODEL, revision=REVISION, local_files_only=True)
    model = ASTForAudioClassification.from_pretrained(MODEL, revision=REVISION,
        local_files_only=True, attn_implementation='sdpa').eval().cuda()
    ids = {v: int(k) for k, v in model.config.id2label.items()}
    def score(clips):
        inputs = processor(clips, sampling_rate=16000, return_tensors='pt')
        with torch.inference_mode(), torch.autocast('cuda', dtype=torch.float16):
            values = model(**{k: v.cuda() for k, v in inputs.items()}).logits.sigmoid().float().cpu().numpy()
        return [{'Applause': float(max(v[ids['Applause']], v[ids['Clapping']])),
                 'Cheering': float(v[ids['Cheering']])} for v in values]
    started = time.monotonic()
    with sf.SoundFile(a.audio) as audio:
        assert audio.samplerate == 16000 and audio.channels == 1
        duration = len(audio) / 16000
        def read(start, seconds):
            offset = max(0, int(start * 16000)); audio.seek(offset)
            return audio.read(min(int(seconds * 16000), len(audio)-offset), dtype='float32')
        coarse = []
        times = list(np.arange(0, duration, 5.0))
        for i in range(0, len(times), 8):
            batch = times[i:i+8]
            coarse.extend(dict(start=float(t), end=min(float(t)+10, duration), **s)
                          for t,s in zip(batch, score([read(t,10) for t in batch])))
            if i % 80 == 0: print('Coarse',i+len(batch),'/',len(times),flush=True)
        a.output.with_suffix('.coarse.json').write_text(json.dumps(coarse, indent=2)+'\n')
        candidates = sorted({t for r in coarse if max(r['Applause'],r['Cheering']) >= .12
            for t in range(max(0,int(r['start'])-5), min(int(duration)+1,int(r['end'])+6)) if t < duration})
        refined = []
        for i in range(0,len(candidates),8):
            batch=candidates[i:i+8]
            refined.extend(dict(time=t,**s) for t,s in zip(batch,score([read(t-2.5,5) for t in batch])))
            if i % 80 == 0: print('Refined',i+len(batch),'/',len(candidates),flush=True)
    a.output.with_suffix('.refined.json').write_text(json.dumps(refined,indent=2)+'\n')
    events = sorted(runs(refined,'Applause',duration)+runs(refined,'Cheering',duration),key=lambda r:(r['start'],r['label']))
    result={'schema':'jcut.audience-events.v1','timeline':'source','model':MODEL,'revision':REVISION,
            'audio':str(a.audio),'duration_seconds':duration,'high_threshold':.5,'low_threshold':.2,
            'coarse_window_seconds':10,'coarse_hop_seconds':5,'refine_window_seconds':5,'refine_hop_seconds':1,
            'events':events,'elapsed_seconds':time.monotonic()-started}
    a.output.write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps({'events':events,'elapsed_seconds':result['elapsed_seconds']}),flush=True)

if __name__ == '__main__': main()
