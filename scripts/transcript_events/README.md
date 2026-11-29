# Audience events in source transcripts

`detect.py AUDIO.wav EVENTS.json` scans original mono 16 kHz audio with the
cached, revision-pinned AudioSet AST model on CUDA. It saves coarse scores,
refined scores, and source-time applause/cheering intervals. Clapping contributes
to applause. These are classifier detections with approximate boundaries, not
human-verified annotations. No interval is emitted below the configured confidence
and duration thresholds. Dependencies: torch, transformers, numpy, soundfile, and
the cached model named in the script. Use original audio: denoising can suppress
audience sounds.

`python3 scripts/transcript_events/merge.py EVENTS.json SOURCE.json [CUT.json ...]`
previews additions. Add `--apply` to back up and update each transcript. Evidence
must have `timeline: "source"` and `events` with `start`, `end`, `label`
(`Applause` or `Cheering`), and `confidence`. Times are seconds on the media clock
associated with that transcript. Do not feed recorder/reference timestamps to a
video transcript. `map_events` maps original video detections through a frame-based
edit plan's `kept` spans when a transcript belongs to a trimmed source.

Events become ordinary timed `[Applause]` / `[Cheering]` words, usable in JCut's
transcript and speech selections. Detection provenance is retained on each event
segment. Existing segments and words stay in their original array positions so
cut references remain valid; JCut displays words in time order. Existing speech,
skip flags, and unrelated metadata remain intact. Both segment words and flat
WhisperX `word_segments` receive the events. Repeated merges are idempotent, and
existing event edits remain intact. Each modified file gets an exact `.bak`
backup before replacement. Apply updates while no other writer is saving the
same transcript; stale-input checks are best effort, not a cross-process lock.

This is an offline utility, not an automatic hook into future transcription runs.
JCut's ImGui transcript view checks file changes and reloads the saved transcript.

Regression checks:

```sh
python3 -m unittest discover -s tests -p test_transcript_events.py
```
