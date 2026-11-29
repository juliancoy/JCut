"""Add source-time audience detections to WhisperX transcripts without reindexing words."""
import argparse
import copy
import hashlib
import json
import math
import os
from pathlib import Path
import stat
import tempfile


def validate_event(event):
    if event['label'] not in ('Applause', 'Cheering'):
        raise ValueError('Unsupported audience label')
    start, end, confidence = (event[k] for k in ('start', 'end', 'confidence'))
    if not all(math.isfinite(x) for x in (start, end, confidence)):
        raise ValueError('Non-finite event')
    if start < 0 or end <= start or not 0 <= confidence <= 1:
        raise ValueError('Invalid event bounds or confidence')


def map_events(events, plan):
    """Intersect original video events with kept, half-open frame intervals."""
    fps = plan['fps']
    if not math.isfinite(fps) or fps <= 0:
        raise ValueError('Invalid frame rate')
    result = []
    for event in events:
        validate_event(event)
        for span in plan['kept']:
            lo = max(event['start'], span['source_start_frame'] / fps)
            hi = min(event['end'], span['source_end_frame'] / fps)
            if hi <= lo:
                continue
            offset = (span['output_start_frame'] - span['source_start_frame']) / fps
            result.append(dict(event, start=round(lo + offset, 6), end=round(hi + offset, 6),
                               original_video_start=lo, original_video_end=hi))
    return sorted(result, key=lambda e: (e['start'], e['label']))


def merge(document, evidence, evidence_path):
    if evidence.get('timeline') != 'source':
        raise ValueError('Evidence must be mapped to the transcript source timeline')
    result = copy.deepcopy(document)
    segments = result['segments']
    added = 0
    for event in evidence['events']:
        validate_event(event)
        label = '[' + event['label'] + ']'
        identity = json.dumps([event['label'], round(event['start'], 6), round(event['end'], 6)])
        event_id = hashlib.sha256(identity.encode()).hexdigest()[:24]
        existing_words = [w for s in segments for w in s.get('words', [])]
        if any(s.get('audience_event_id') == event_id for s in segments):
            continue
        if any(w.get('word', '').strip().casefold() == label.casefold()
               and abs(w.get('start', -1) - event['start']) < .01
               and abs(w.get('end', -1) - event['end']) < .01 for w in existing_words):
            continue
        word = dict(word=label, start=event['start'], end=event['end'],
                    score=event['confidence'], audience_event_id=event_id,
                    event_type=event['label'].lower())
        segments.append(dict(start=event['start'], end=event['end'], text=label,
                             words=[word], audience_event_id=event_id,
                             event_type=event['label'].lower(),
                             detection=dict(evidence=str(evidence_path), model=evidence.get('model'),
                                            revision=evidence.get('revision'), event=event)))
        if 'word_segments' in result:
            result['word_segments'].append(copy.deepcopy(word))
        added += 1
    return result, added


def write_updated(path, expected, document):
    """Back up exact input bytes, then replace atomically; reject stale input."""
    path = Path(path)
    before = hashlib.sha256(expected).hexdigest()
    if path.read_bytes() != expected:
        raise RuntimeError(f'Transcript changed while preparing update: {path}')
    backup = path.with_name(path.name + '.before-audience-events-' + before[:12] + '.bak')
    if backup.exists():
        if backup.read_bytes() != expected:
            raise RuntimeError(f'Conflicting backup: {backup}')
    else:
        with backup.open('xb') as stream:
            stream.write(expected)
            stream.flush()
            os.fsync(stream.fileno())
    payload = (json.dumps(document, ensure_ascii=False, indent=2, allow_nan=False) + '\n').encode()
    fd, temporary = tempfile.mkstemp(prefix=path.name + '.', suffix='.tmp', dir=path.parent)
    try:
        with os.fdopen(fd, 'wb') as stream:
            os.fchmod(stream.fileno(), stat.S_IMODE(path.stat().st_mode))
            stream.write(payload)
            stream.flush()
            os.fsync(stream.fileno())
        if path.read_bytes() != expected:
            raise RuntimeError(f'Transcript changed before replacement: {path}')
        os.replace(temporary, path)
    finally:
        if os.path.exists(temporary):
            os.unlink(temporary)
    return dict(path=str(path), backup=str(backup), before_sha256=before,
                after_sha256=hashlib.sha256(payload).hexdigest())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('evidence', type=Path)
    parser.add_argument('transcripts', type=Path, nargs='+')
    parser.add_argument('--apply', action='store_true', help='Write backed-up changes; default is a dry run')
    args = parser.parse_args()
    evidence = json.loads(args.evidence.read_text())
    for path in args.transcripts:
        original = path.read_bytes()
        result, added = merge(json.loads(original), evidence, args.evidence.resolve())
        report = dict(path=str(path), added=added, applied=False)
        if args.apply and added:
            report.update(write_updated(path, original, result), applied=True)
        print(json.dumps(report))


if __name__ == '__main__':
    main()
