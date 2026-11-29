# Applause selector

Run from the JCut checkout:

```bash
python3 scripts/applause_review/server.py \
  --root /mnt/DNA/audio-processing/20261112_ClimateSummit \
  --host 0.0.0.0 --port 8768
```

Open http://compai.local:8768 (or http://localhost:8768 on the host).
The default host is loopback if `--host` is omitted. Python requires NumPy and
SoundFile from the host environment. No C++ rebuild is needed for this review tool.

The amber lane shows AI detections; green shows user annotations. Existing model
confidence scores follow the playhead during playback. They are precomputed,
not fresh model inference. Unaligned coverage is identified in the playback badge.

- Click an amber detection to audition it, then select it to accept it.
- Drag on empty timeline space to create an annotation. Drag a green edge to
  resize it, or its body to move it. Exact start/end timestamps are editable.
- Use I/O to mark in/out at the playhead; Space toggles playback.
- Save annotations to `alignment/applause-user-selections.json`, or export JSON.
  Saved annotations use the cleaned recording's reference timeline. They do not
  alter the audio or the AI detections, and are not applied to a new render yet.
- Restored mix, cleaned speech, and the video applause stem can be compared at
  the same playhead position. HTTP byte ranges allow seeking through large WAVs.

Unsaved edits have a browser-local recovery draft. A revision token prevents
silently overwriting annotations saved from another window. Server-side saves
validate bounds, write atomically, and reject cross-origin requests. Only the
three configured media files and review assets are served.

The server expects the existing alignment model, restoration manifest, and
refined detection scores in the recording's `alignment` folder. A cached waveform
is generated on first start. The current tool is specific to this restoration
artifact layout.

Backend tests: `python3 tests/test_applause_review.py`. Browser checks live in
`browser_checks.js` and use Playwright. Run tests through the workspace logged
test runner; evidence is kept alongside the tested files.

## Laughter review

Applause (amber) and laughter (purple) have separate lanes, live confidence
indicators, and filters. User annotations preserve their `Applause` or `Laughter`
label when saved or exported; the Type control can also relabel an annotation.

The current recording produced no laughter detections at the original 0.5
threshold. Three lower-confidence proposals are therefore labeled “possible”
for human review, stored separately in `laughter-candidates.json`. These are not
confirmed audience laughter: the model may also respond to a speaker laughing.
The GPU scan and refined scores are retained alongside the recording.

Choose **Original video audio (aligned)** to hear reactions that speech
enhancement may have removed. The player converts between video and reference
times using the alignment knots. It skips video gaps outside validated coverage;
it does not stretch across those gaps. Existing WAVs are unchanged by review.
