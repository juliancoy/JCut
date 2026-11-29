#!/usr/bin/env python3
"""Local applause review with range streaming and versioned user annotations."""
import argparse
import hashlib
import json
import math
import mimetypes
import os
from pathlib import Path
import re
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import threading
from urllib.parse import urlsplit

ASSETS = Path(__file__).resolve().parent


def validated_intervals(values, duration):
    if not isinstance(values, list) or len(values) > 10000:
        raise ValueError('Expected an interval list with at most 10000 selections')
    result = []
    seen = set()
    for value in values:
        start, end = float(value['start']), float(value['end'])
        identity = str(value['id'])
        if not identity or len(identity) > 100 or identity in seen:
            raise ValueError('Selection IDs must be unique')
        if not math.isfinite(start + end) or not 0 <= start < end <= duration:
            raise ValueError('Selection boundaries must be finite and within the recording')
        seen.add(identity)
        result.append({'id': identity, 'start': start, 'end': end,
                       'label': str(value.get('label', 'Applause'))[:200]})
    return sorted(result, key=lambda row: row['start'])


def byte_range(header, size):
    match = re.fullmatch(r'bytes=(\d*)-(\d*)', header or '')
    if not match or not any(match.groups()) or size <= 0:
        raise ValueError('Invalid range')
    left, right = match.groups()
    if not left:
        length = int(right)
        if length <= 0:
            raise ValueError('Invalid suffix range')
        return max(0, size-length), size-1
    start = int(left)
    end = min(int(right), size-1) if right else size-1
    if start >= size or start > end:
        raise ValueError('Unsatisfiable range')
    return start, end


class ReviewState:
    def __init__(self, root):
        self.root = Path(root).resolve()
        self.alignment = self.root/'alignment'
        self.restoration = json.loads((self.alignment/'applause-restoration.json').read_text())
        self.duration = self.restoration['frames']/self.restoration['sample_rate']
        self.selection_path = self.alignment/'applause-user-selections.json'
        self.lock = threading.Lock()
        self.model_path = self.alignment/'jcut-alignment-validated.json'
        self.model_hash = hashlib.sha256(self.model_path.read_bytes()).hexdigest()
        self.media = {
            'restored': Path(self.restoration['output']),
            'cleaned': self.root/'20261112_ClimateSummit_deepfilternet.wav',
            'applause': Path(self.restoration['applause_track']),
            'original': self.root.parent/'2026-11-12 07-57-50.mp4',
        }

    def selections(self):
        raw = self.selection_path.read_bytes() if self.selection_path.exists() else b''
        return {'revision': hashlib.sha256(raw).hexdigest(),
                'intervals': json.loads(raw)['intervals'] if raw else []}

    def save(self, value):
        intervals = validated_intervals(value['intervals'], self.duration)
        with self.lock:
            if value.get('revision') != self.selections()['revision']:
                raise FileExistsError('Selections changed in another window. Reload before saving.')
            document = {'schema': 'jcut.applause-selections.v1', 'timeline': 'reference',
                        'duration_seconds': self.duration, 'alignment_sha256': self.model_hash,
                        'intervals': intervals}
            temporary = self.selection_path.with_suffix('.json.tmp')
            with temporary.open('w') as stream:
                json.dump(document, stream, indent=2)
                stream.write('\n')
                stream.flush()
                os.fsync(stream.fileno())
            temporary.replace(self.selection_path)
            return self.selections()

    def data(self):
        import numpy as np
        detected = [{'id': f'detected-{i}', 'start': r['reference_start_seconds'],
                     'end': r['reference_end_seconds'], 'confidence': r['peak_confidence'], 'label': 'Applause'}
                    for i, r in enumerate(self.restoration['intervals'])]
        model = json.loads(self.model_path.read_text())
        scores = json.loads((self.alignment/'applause-refined-scores.json').read_text())
        laughter_path = self.alignment/'laughter-intervals.json'
        laughter_scores_path = self.alignment/'laughter-refined-scores.json'
        laughter = json.loads(laughter_path.read_text())['intervals'] if laughter_path.exists() else []
        candidate_path = self.alignment/'laughter-candidates.json'
        if candidate_path.exists():
            laughter += json.loads(candidate_path.read_text())['intervals']
        laughter_scores = json.loads(laughter_scores_path.read_text()) if laughter_scores_path.exists() else []
        mapped_laughter = []
        mapped = []
        coverage = []
        timing_segments = []
        for segment in model['segments']:
            lo, hi = segment['reliable_reference_start_seconds'], segment['reliable_reference_end_seconds']
            knots = segment['knots']
            xs = [lo]+[k['reference_seconds'] for k in knots if lo < k['reference_seconds'] < hi]+[hi]
            ys = [segment['slope']*lo+segment['offset_seconds']]+[k['candidate_seconds'] for k in knots if lo < k['reference_seconds'] < hi]+[segment['slope']*hi+segment['offset_seconds']]
            coverage.append({'start': lo, 'end': hi})
            timing_segments.append({'reference': xs, 'video': ys})
            for index, event in enumerate(laughter):
                if ys[0] <= event['video_start_seconds'] < event['video_end_seconds'] <= ys[-1]:
                    detected.append({'id': f'laughter-{index}', 'label': 'Laughter',
                                     'start': float(np.interp(event['video_start_seconds'], ys, xs)),
                                     'end': float(np.interp(event['video_end_seconds'], ys, xs)),
                                     'confidence': event['peak_confidence'], 'tentative': event.get('tentative', False)})
            for row in laughter_scores:
                if ys[0] <= row['video_seconds'] <= ys[-1]:
                    mapped_laughter.append([round(float(np.interp(row['video_seconds'], ys, xs)), 3), row['confidence']])
            for row in scores:
                if ys[0] <= row['video_seconds'] <= ys[-1]:
                    mapped.append([round(float(np.interp(row['video_seconds'], ys, xs)), 3), row['confidence']])
        wave_path = self.alignment/'review-waveform.json'
        return {'duration': self.duration, 'detected': sorted(detected, key=lambda row: row['start']), 'scores': sorted(mapped),
                'laughter_scores': sorted(mapped_laughter), 'laughter_ready': laughter_path.exists(),
                'coverage': coverage, 'timing_segments': timing_segments, 'selections': self.selections(),
                'waveform': json.loads(wave_path.read_text()),
                'selection_file': str(self.selection_path)}


def prepare_waveform(state):
    import numpy as np
    import soundfile as sf
    path = state.alignment/'review-waveform.json'
    source = state.media['restored']
    identity = {'size': source.stat().st_size, 'mtime_ns': source.stat().st_mtime_ns}
    if path.exists() and json.loads(path.read_text()).get('source') == identity:
        return
    peaks = []
    with sf.SoundFile(source) as audio:
        hop = round(audio.samplerate/4)
        for block in audio.blocks(blocksize=hop*240, dtype='float32', always_2d=True):
            for start in range(0, len(block), hop):
                peaks.append(round(float(np.max(np.abs(block[start:start+hop]))), 4))
    path.write_text(json.dumps({'source': identity, 'hop_seconds': .25, 'peaks': peaks}))


def handler_for(state):
    class Handler(BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1'

        def json(self, status, value):
            raw = json.dumps(value).encode()
            self.send_response(status)
            self.send_header('Content-Type', 'application/json')
            self.send_header('Content-Length', str(len(raw)))
            self.send_header('Cache-Control', 'no-store')
            self.end_headers()
            self.wfile.write(raw)

        def do_POST(self):
            if self.path != '/api/selections':
                self.json(404, {'error': 'Not found'})
                return
            origin = self.headers.get('Origin')
            if origin and origin != 'http://'+self.headers.get('Host', ''):
                self.json(403, {'error': 'Cross-origin writes are disabled'})
                return
            try:
                length = int(self.headers.get('Content-Length', 0))
                if not 0 < length <= 2_000_000 or self.headers.get('Content-Type', '').split(';')[0] != 'application/json':
                    raise ValueError('Expected application/json, at most 2 MB')
                value = json.loads(self.rfile.read(length))
                self.json(200, state.save(value))
            except FileExistsError as error:
                self.json(409, {'error': str(error)})
            except (ValueError, TypeError, KeyError) as error:
                self.json(400, {'error': str(error)})

        def do_HEAD(self):
            self.do_GET(head=True)

        def do_GET(self, head=False):
            route = urlsplit(self.path).path
            if route == '/api/data':
                self.json(200, state.data())
                return
            assets = {'/': ASSETS/'index.html', '/app.js': ASSETS/'app.js', '/style.css': ASSETS/'style.css'}
            media = route.removeprefix('/media/') if route.startswith('/media/') else None
            path = state.media.get(media) if media else assets.get(route)
            if path is None or not path.is_file():
                self.json(404, {'error': 'Not found'})
                return
            size = path.stat().st_size
            start, end, status = 0, size-1, 200
            if self.headers.get('Range'):
                try:
                    start, end = byte_range(self.headers['Range'], size)
                    status = 206
                except ValueError:
                    self.send_response(416)
                    self.send_header('Content-Range', f'bytes */{size}')
                    self.send_header('Content-Length', '0')
                    self.end_headers()
                    return
            self.send_response(status)
            self.send_header('Content-Type', mimetypes.guess_type(str(path))[0] or 'application/octet-stream')
            self.send_header('Accept-Ranges', 'bytes')
            self.send_header('Content-Length', str(end-start+1))
            self.send_header('Cache-Control', 'no-cache')
            if status == 206:
                self.send_header('Content-Range', f'bytes {start}-{end}/{size}')
            self.end_headers()
            if head:
                return
            try:
                with path.open('rb') as stream:
                    stream.seek(start)
                    remaining = end-start+1
                    while remaining:
                        block = stream.read(min(256*1024, remaining))
                        if not block:
                            break
                        self.wfile.write(block)
                        remaining -= len(block)
            except (BrokenPipeError, ConnectionResetError):
                pass
    return Handler


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root', type=Path, required=True)
    p.add_argument('--host', default='127.0.0.1')
    p.add_argument('--port', type=int, default=8768)
    args = p.parse_args()
    state = ReviewState(args.root)
    prepare_waveform(state)
    server = ThreadingHTTPServer((args.host, args.port), handler_for(state))
    print(f'Applause review: http://{args.host}:{args.port}', flush=True)
    server.serve_forever()


if __name__ == '__main__':
    main()
