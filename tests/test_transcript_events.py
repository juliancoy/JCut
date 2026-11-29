import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

spec = importlib.util.spec_from_file_location('transcript_events', Path(__file__).resolve().parents[1] / 'scripts/transcript_events/merge.py')
events = importlib.util.module_from_spec(spec)
spec.loader.exec_module(events)


class TranscriptEventsTest(unittest.TestCase):
    def test_map_splits_at_removed_source_ranges(self):
        plan = dict(fps=30, kept=[dict(source_start_frame=300, source_end_frame=600, output_start_frame=0),
                                 dict(source_start_frame=900, source_end_frame=1200, output_start_frame=300)])
        mapped = events.map_events([dict(start=18, end=32, label='Applause', confidence=.8),
                                    dict(start=22, end=28, label='Cheering', confidence=.9)], plan)
        self.assertEqual([(e['start'], e['end']) for e in mapped], [(8, 10), (10, 12)])

    def test_preserves_word_references_edits_and_is_idempotent(self):
        word = dict(word='hello', start=12, end=13, skip=True, original_word_index=7)
        source = dict(segments=[dict(words=[word], custom='keep')], word_segments=[word], language='en')
        evidence = dict(timeline='source', events=[dict(start=1, end=3, label='Cheering', confidence=.7)])
        merged, count = events.merge(source, evidence, 'events.json')
        self.assertEqual(count, 1)
        self.assertEqual(merged['segments'][0], source['segments'][0])
        self.assertEqual(merged['word_segments'][0], word)
        self.assertEqual(len(source['segments']), 1)
        self.assertEqual(merged['segments'][1]['words'][0]['word'], '[Cheering]')
        merged['segments'][1]['words'][0]['skip'] = True
        self.assertEqual(events.merge(merged, evidence, 'events.json'), (merged, 0))

    def test_rejects_bad_clock_and_bounds(self):
        for start, end in [(3, 1), (-1, 3), (float('nan'), 3)]:
            with self.assertRaises(ValueError):
                events.validate_event(dict(start=start, end=end, label='Applause', confidence=.8))
        with self.assertRaises(ValueError):
            events.merge(dict(segments=[]), dict(timeline='reference', events=[]), 'events.json')

    def test_backup_and_stale_write_guard(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'source.json'
            original = b'{"segments": []}\n'
            path.write_bytes(original)
            report = events.write_updated(path, original, dict(segments=[dict(text='[Applause]')]))
            self.assertEqual(Path(report['backup']).read_bytes(), original)
            self.assertEqual(json.loads(path.read_bytes())['segments'][0]['text'], '[Applause]')
            with self.assertRaises(RuntimeError):
                events.write_updated(path, original, dict(segments=[]))


if __name__ == '__main__':
    unittest.main()
