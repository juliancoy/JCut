"""Export conservative nonspeech negatives from the authorized reference.

Uses already cached VAD/event scores, with the same time splits and guards as
the speech manifest. Rejected speech is NOT automatically treated as noise.
"""
import argparse
import csv
import hashlib
import json
from pathlib import Path

import numpy as np
import soundfile as sf


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--trial-root', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    args = p.parse_args()
    prepared = args.trial_root/'training/techunity_speech'
    summary = json.loads((prepared/'summary.json').read_text())
    source = Path(summary['source'])
    with source.open('rb') as f:
        digest = hashlib.file_digest(f, 'sha256').hexdigest()
    if digest != summary['source_sha256']:
        raise RuntimeError('Reference source changed')
    v, e = np.load(prepared/'vad.npz'), np.load(prepared/'events.npz')
    if str(v['source_sha256']) != digest or str(e['source_sha256']) != digest:
        raise RuntimeError('Screening scores do not match reference')
    with (args.trial_root/'models/yamnet/yamnet_class_map.csv').open() as f:
        names = [r['display_name'] for r in csv.DictReader(f)]
    speech = [names.index(n) for n in ('Speech', 'Conversation', 'Narration, monologue')]
    probabilities, starts, scores = v['probabilities'], e['start_seconds'], e['scores']
    hop = float(v['hop_samples'])/float(v['sample_rate'])
    duration = summary['source_seconds']
    args.output.mkdir(parents=True, exist_ok=False)
    manifest = []
    with sf.SoundFile(source) as audio:
        for split, left, right in [('train', 0, duration*.7-10),
                                  ('validation', duration*.7+10, duration*.85-10),
                                  ('test', duration*.85+10, duration)]:
            for sec in np.arange(left, right-2.2, 2):
                # Require both detectors to see no speech, including 200 ms
                # around the candidate. This deliberately rejects ambiguity.
                a, z = int((sec-.2)/hop), int(np.ceil((sec+2.2)/hop))
                cover = (starts < sec+2.2) & (starts+float(e['window_seconds']) > sec-.2)
                if a < 0 or not cover.any():
                    continue
                vad_max = float(probabilities[a:z].max())
                speech_max = float(scores[cover][:, speech].max())
                if vad_max > .1 or speech_max > .1:
                    continue
                start = round(sec*audio.samplerate)
                audio.seek(start)
                x = audio.read(2*audio.samplerate, dtype='float32')
                if np.sqrt(np.mean(x.astype('float64')**2)) < 1e-5:
                    continue
                dest = args.output/split/f'noise_{start:010d}.wav'
                dest.parent.mkdir(exist_ok=True)
                sf.write(dest, x, audio.samplerate, subtype='PCM_16')
                manifest.append(dict(path=str(dest), split=split, source=str(source),
                    source_sha256=digest, start_sample=start, end_sample=start+len(x),
                    sample_rate=audio.samplerate, vad_max=vad_max, speech_max=speech_max,
                    dominant_event=names[scores[cover].mean(0).argmax()],
                    sha256=hashlib.sha256(dest.read_bytes()).hexdigest()))
    (args.output/'manifest.jsonl').write_text(''.join(json.dumps(r)+'\n' for r in manifest))
    print(json.dumps({s: sum(r['split']==s for r in manifest) for s in ('train','validation','test')}))


if __name__ == '__main__':
    main()
