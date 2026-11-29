"""Optional offline ASR consistency audit; never a training objective or WER."""
import argparse
import hashlib
import importlib.metadata
import json
from pathlib import Path


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--asr-model', type=Path, required=True)
    p.add_argument('--trial-root', type=Path, required=True)
    p.add_argument('--previous-output', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True, help='Completed revised evaluation directory')
    args = p.parse_args()
    dest = args.output/'recognition.jsonl'
    if dest.exists():
        p.error('recognition output already exists')
    from faster_whisper import WhisperModel
    model = WhisperModel(str(args.asr_model), device='cuda', compute_type='float16',
                         local_files_only=True, cpu_threads=4)
    settings = dict(language='en', beam_size=5, temperature=0,
                    condition_on_previous_text=False, vad_filter=False)
    (args.output/'asr_config.json').write_text(json.dumps(dict(
        model=str(args.asr_model), settings=settings,
        packages={k:importlib.metadata.version(k) for k in ('faster-whisper','ctranslate2')},
        limitation='ASR consistency only; no human-verified transcript, not word error rate.'), indent=2))
    trials = json.loads((args.trial_root/'analysis/trials.json').read_text())
    with dest.open('x') as out:
        for trial in trials:
            if trial['group'] != 'lifetech':
                continue
            for method, path in [('Original', args.trial_root/trial['input']),
                                 ('Previous', args.previous_output/(trial['id']+'.wav')),
                                 ('Revised', args.output/(trial['id']+'.wav'))]:
                segments, _ = model.transcribe(str(path), **settings)
                segments = [dict(start=s.start, end=s.end, text=s.text) for s in segments]
                record = dict(id=trial['id'], method=method, path=str(path),
                    sha256=hashlib.sha256(path.read_bytes()).hexdigest(),
                    text=' '.join(s['text'].strip() for s in segments), segments=segments)
                out.write(json.dumps(record)+'\n');out.flush()
                print(json.dumps(record), flush=True)


if __name__ == '__main__':
    main()
