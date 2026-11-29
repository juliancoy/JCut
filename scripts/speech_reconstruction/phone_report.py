"""Matched-volume phone restoration comparisons and verified full-recording links."""
import html
import json
import os
from pathlib import Path

import numpy as np
import soundfile as sf
from phone_restore import PROFILE, levels, master, sha

ROOT = Path('/mnt/Cancer/PanelVid2TikTok/LifeTech/restoration_trial_20261121')
DEST = ROOT/'analysis/phone_restored_20261123'
FULL = ROOT/'outputs/phone_restored_20261123'
DEST.mkdir(exist_ok=True)
manifest = json.loads((ROOT/'analysis/strength-previews/manifest.json').read_text())
trials = [t for t in json.loads((ROOT/'analysis/trials.json').read_text()) if t['group']=='lifetech']
records = []
previous_measurements = DEST/'measurements.json'
if previous_measurements.exists():
    saved = json.loads(previous_measurements.read_text())
    if saved['profile'] != PROFILE:
        raise RuntimeError('Previous preview profile differs; use a new report directory')
    records = saved['excerpts']
    for row in records:
        for variant in row['variants']:
            if sha(variant['source']) != variant['source_sha256'] or sha(variant['path']) != variant['sha256']:
                raise RuntimeError('Cached preview audio changed')
    if len(records) != len(trials):
        raise RuntimeError('Incomplete cached comparisons')
    print(json.dumps(dict(event='reuse_verified_previews', count=len(records))), flush=True)

for trial in ([] if records else trials):
    source = ROOT/trial['input']
    if sha(source) != trial['sha256']:
        raise RuntimeError('Original excerpt changed')
    ident = trial['id']
    key, row = next((k,r) for k,r in manifest['renders'].items()
                    if r['fingerprint']['spec']['source']==str(source)
                    and 'loiacono-nonspeech-v4' in r['fingerprint']['spec']['model'])
    cached = ROOT/'analysis/strength-previews'/key/'16.wav'
    if sha(cached) != row['files']['16.wav']:
        raise RuntimeError('Strength preview changed')
    raw = DEST/(ident+'_phone_input.wav')
    if not raw.exists():
        x, sr = sf.read(cached, dtype='float32')
        sf.write(raw, x/row['fingerprint']['spec']['gain'], sr, subtype='FLOAT')
    result = master(raw, DEST/(ident+'_phone_master.wav'))
    paths = [('Original phone', source), ('Existing DeepFilterNet master', ROOT/'outputs/master'/(ident+'.wav')),
             ('Speech-preserving v6', ROOT/'analysis/jcut_loiacono_preserving_20261122'/(ident+'.wav')),
             ('New phone treatment', Path(result['output']))]
    left = DEST/(ident+'_left_microphone.wav')
    if not left.exists():
        stereo, sr = sf.read(Path(trial['source']['directory'])/'original.wav', dtype='float32', always_2d=True)
        sf.write(left, stereo[:,0], sr, subtype='FLOAT')
    paths.append(('Original left microphone · comparison only', left))
    # Independent loudness matching here compares speech tone/clarity, while
    # raw masters retain their measured delivery level. It is not an SNR test.
    measurements = {label:levels(path) for label,path in paths}
    target = min([-23.] + [m['integrated_lufs']-m['true_peak_dbtp']-3 for m in measurements.values()])
    variants = []
    for index,(label,path) in enumerate(paths):
        gain_db = target-measurements[label]['integrated_lufs']
        audio = DEST/(ident+f'_listen_{index}.wav')
        x, sr = sf.read(path, dtype='float32', always_2d=True)
        y = x*10**(gain_db/20)
        if abs(y).max() >= 1:
            raise RuntimeError('Listening preview would clip')
        if not audio.exists():
            sf.write(audio, y, sr, subtype='PCM_24')
        verified = levels(audio)
        if abs(verified['integrated_lufs']-target)>.2 or verified['true_peak_dbtp']>-2.5:
            raise RuntimeError('Listening loudness match failed')
        variants.append(dict(label=label, source=str(path), source_sha256=sha(path), path=str(audio), sha256=sha(audio),
                             playback_gain_db=gain_db, verified=verified))
    records.append(dict(id=ident, source=trial['source'], target_lufs=target, variants=variants, master=result))
    print(json.dumps(dict(event='preview_complete', id=ident, matched_lufs=target)), flush=True)

def rel(path):
    return html.escape(os.path.relpath(path, DEST), quote=True)

word_audit = {}
audit_path = DEST/'word-audit.jsonl'
if audit_path.exists():
    audit_rows = [json.loads(line) for line in audit_path.read_text().splitlines()]
    if len(audit_rows)==2*len(trials):
        for row in audit_rows:
            word_audit.setdefault(row['id'], {})[row['method']] = row['text']

parts = ['<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">'
         '<title>LifeTech phone audio restoration</title><style>body{font:16px/1.5 system-ui;max-width:1200px;margin:24px auto;padding:20px;background:#f4f6f9;color:#142536}.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(240px,1fr));gap:14px}.card{padding:16px;background:white;border:1px solid #c9d2dc}audio{width:100%;margin-top:12px}section{margin:30px 0}.note{background:#e9f4ff;border-left:4px solid #286397;padding:16px}h1{line-height:1.2}small{display:block}</style>'
         '<h1>LifeTech phone audio restoration</h1><p>23 November 2026 · New Loiacono phone treatment</p>'
         '<div class="note"><strong>What changed:</strong> aggressive nonspeech model v4 at reconstruction strength 0.80, 75 Hz rumble filtering, a 2 dB reduction around 320 Hz, a broad 3 dB presence lift around 2.7 kHz, linked stereo compression and fixed output gain. Full recordings target −16 LUFS with at least 1.5 dB true-peak headroom.</div>'
         '<p>The excerpt players are matched in loudness so extra volume does not decide the comparison. Model comparisons use the same mono input; full recordings retain both stereo channels and the exact source sample count. The left-microphone example is separate and is not used for the main render.</p>'
         '<p>This is noise cleanup, tone correction and mastering with the existing model. It is not a newly trained model or a dedicated room-echo removal stage.</p>'
         '<h2>Full recordings</h2><div class="grid">']
full_records = []
for stem in ('20261117_184915','20261117_193343','20261117_193343_1'):
    path = FULL/(stem+'_loiacono_phone_master.wav')
    if path.exists() and path.with_suffix('.master.json').exists():
        record = json.loads(path.with_suffix('.master.json').read_text())
        if sha(path) != record['sha256']:
            raise RuntimeError('Full master hash changed')
        source = ROOT.parent/'audio_review_20261121/originals'/(stem+'.wav')
        original, final = sf.info(source), sf.info(path)
        if (original.frames,original.samplerate,original.channels) != (final.frames,final.samplerate,final.channels):
            raise RuntimeError('Full master does not preserve source format and duration')
        full_records.append(record)
        measured = record['verified']
        parts.append(f'<div class="card"><strong>{stem}</strong><small>{final.duration/60:.2f} minutes · stereo · 48 kHz / 24-bit</small><audio controls preload="none" src="{rel(path)}"></audio><p>{measured["integrated_lufs"]:.1f} LUFS · {measured["true_peak_dbtp"]:.1f} dBTP</p><a download href="{rel(path)}">Download restored WAV</a></div>')
    else:
        parts.append(f'<div class="card"><strong>{stem}</strong><p>Full recording render pending.</p></div>')
parts.append('</div><h2>Matched-volume speech excerpts</h2>')
for row in records:
    parts.append(f'<section><h3>{html.escape(row["id"])}</h3><p>Source starts at {row["source"]["start_seconds"]} seconds · all previews {row["target_lufs"]:.1f} LUFS</p><div class="grid">')
    for variant in row['variants'][:4]:
        parts.append(f'<div class="card"><strong>{html.escape(variant["label"])}</strong><audio controls preload="none" src="{rel(variant["path"])}"></audio></div>')
    left = row['variants'][4]
    parts.append(f'</div><details><summary>Compare the original left microphone</summary><audio controls preload="none" src="{rel(left["path"])}"></audio><p>Matched in loudness to the row above. Stronger channel level alone does not prove better intelligibility.</p></details>')
    if row['id'] in word_audit:
        words = word_audit[row['id']]
        parts.append('<details><summary>Automatic transcript comparison · listening aid</summary><p>Both versions use identical offline recognition settings. Differences flag passages to listen to; these are not human-verified transcripts or word-error measurements.</p><p><strong>Original:</strong> '+html.escape(words['Original phone'])+'</p><p><strong>New phone treatment:</strong> '+html.escape(words['New phone treatment'])+'</p></details>')
    parts.append('</section>')
parts.append('<p><a href="measurements.json">Settings, measurements and file hashes</a> · <a href="../jcut_loiacono_4096_20261122/report.html">Reconstruction-strength and pass-through report</a></p></html>')
(DEST/'measurements.json').write_text(json.dumps(dict(profile=PROFILE, full_recordings=full_records, excerpts=records,
    word_audit='word-audit.jsonl' if word_audit else None), indent=2))
(DEST/'report.html').write_text('\n'.join(parts))
for name in ('4096','nonspeech','preserving'):
    report = ROOT/f'analysis/jcut_loiacono_{name}_20261122/report.html'
    text = report.read_text()
    if 'id="phone-restoration-successor"' not in text:
        banner = '<p id="phone-restoration-successor" style="padding:16px;border:2px solid #286397;background:#e9f4ff"><strong>Phone audio restoration:</strong> <a href="../phone_restored_20261123/report.html">New phone treatment, matched-volume comparisons and restored full recordings</a>.</p>'
        text = text.replace('<h1>', banner+'<h1>', 1)
        report.write_text(text)
print(json.dumps(dict(report=str(DEST/'report.html'), full_recordings=len(full_records), excerpts=len(records))), flush=True)
