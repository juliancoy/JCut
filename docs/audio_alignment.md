# Audio alignment and clock drift

Build the headless C++ aligner independently of the editor UI:

```bash
./build.sh --with-tests --target 'jcut_audio_align;test_audio_alignment'
./build/test_audio_alignment
./build/jcut_audio_align --reference recorder.wav --candidate camera.mp4 --output timing.json
```

The editor executable also dispatches `jcut --align-audio` with the same arguments
when built with `./build.sh --target editor`. The standalone executable and editor
entry point share one implementation. Neither invokes Python for alignment.
FFmpeg must be on PATH for streaming audio decoding; headless alignment requires
no display server or GPU. The process owns decoder lifetime and terminates a
stalled decoder after 120 seconds without output. Failures return a nonzero exit
status and no completed model. Existing output files are refused.

Reference audio time is authoritative. The JSON mapping is
`candidate_seconds = f(reference_seconds)`, expressed in seconds rather than
video frames. Each input is decoded to mono 16 kHz PCM. Hann-windowed RMS onset
features use 533-sample hops; the actual rate, 16000/533 Hz, is recorded to avoid
accumulating the error of pretending the cadence is exactly 30 Hz.

CPU FFT correlation supplies a coarse offset, followed by normalized local
60-second measurements every 120 seconds. Robust affine fitting rejects
ambiguous matches. Rejected windows are reacquired with a global search.
Consistent runs form separate timing segments; recording pauses are gaps, not
extreme time-stretch ratios. Competing runs are resolved by measurement support.
Each run records affine slope/offset, residual error, and median residual knots
for piecewise-linear correction of small local timing variations. The JSON
retains all measured anchors and their acceptance flags.

Use each segment's `reliable_reference_start_seconds` and
`reliable_reference_end_seconds` as the supported domain. Do not interpolate
between segments or silently extrapolate outside their anchor coverage. Knots
model timing only: they do not change audio themselves. A renderer can apply
the inverse mapping using pitch-preserving time stretching. Synthetic tests
cover offset direction, clock drift, recording pauses, outlier rejection,
silence, and unrelated audio. Test evidence is logged alongside the code by the
workspace test runner.

The initial matcher is intended for recordings with a dominant shared run and
clock differences below 2%. Music loops, heavy edits, or very little common
content may need manual alignment. Confidence scores are normalized correlation,
not calibrated probabilities. No GPU path is enabled: CPU profiling comes before
adding a second compute implementation. Applause classification can run on CUDA
independently of alignment.
