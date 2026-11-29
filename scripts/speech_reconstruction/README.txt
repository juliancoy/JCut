JCut speech reconstruction: 4096-bin Loiacono / Vulkan
=======================================================

Focused 20261117_184915 phone trial (2026-11-23)
----------------------------------------------
focused_phone_review.py is a separate offline experiment, not part of the
Loiacono renderer described below. It keeps the original two microphone
channels and tests NARA-WPE 0.0.11 stereo dereverberation (STFT), gentle DFN3
denoising capped at 9 dB, and a fixed tonal correction. It uses no learned
bandwidth reconstruction. These are listening candidates, not accepted fixes.

The five 18-second passages start at 155, 389, 900, 1764 and 2400 seconds.
Each gets twelve seconds of surrounding context on either side. Original,
tone-only, denoise+tone, dereverb+tone and dereverb+denoise+tone players use
independently measured fixed gain to match integrated loudness within each
passage, with at least 2 dB true-peak headroom. Their source/gain/model hashes
and level checks are saved alongside the report. No existing media is replaced.

Artifacts and report:
  /mnt/DNA/climatesummit26/jcut-speech/phone-184915-focused-20261123/report.html

Preparation/report environment:
  /mnt/DNA/climatesummit26/jcut-speech/phone-184915-20261123-env/bin/python
  nara-wpe==0.0.11, numpy==1.26.4, bottleneck==1.4.2

The script has prepare, denoise and report stages. prepare requires --source
pointing to the original 48 kHz stereo WAV and --output pointing to a new
directory. denoise runs in the existing DFN CUDA container with /code and
/cache mounted read-only and the output mounted at /review. report takes
--output and verifies duration, channels, loudness and true peak. No native
build is required for this standalone trial. User listening acceptance remains
necessary before choosing a treatment for the full recording.

The user accepted the combined stereo dereverb + gentle denoise + tone treatment
and requested a full-volume sidecar. focused_phone_sidecar.py renders the whole
source using the accepted WPE/DFN settings, 18-second retained sections,
12-second context and complementary two-second crossfades. Its prepare,
denoise, assemble and master stages retain receipts and refuse mismatched
cached chunks. --wait-for-wpe lets the denoiser consume completed chunks while
preparation continues. The original preparation script is frozen with the run
so interrupted runs can resume with the same dependency hash.

Mastering adds linked slow leveling and 4:1 soft-knee compression, targets
approximately -14 LUFS, and sets the measured true peak to -0.10 dBTP.
verify_phone_sidecar.py checks the exact original frame count, 48 kHz stereo
24-bit output, finite/unclipped samples, reduced speech level variation and
stitching boundaries, then atomically creates a new adjacent sidecar. It never
replaces the MP4 or an existing WAV. The .audio.json receipt records peak,
loudness, original/output hashes and the verification report.

Full-recording work and receipts:
  /mnt/DNA/climatesummit26/jcut-speech/phone-184915-full-20261123/

The active reconstruction path uses 4,096 logarithmically spaced complex
Loiacono bins from 20 to 23,980 Hz at a 48 kHz sample rate. Each bin directly
accumulates a normalized sine/cosine projection under a frequency-dependent
Hann window. Window lengths follow 128 periods, capped at 2,048 samples and
ranging down to 256 samples. There is no FFT, STFT, Fourier-grid interpolation,
mel reduction, or 16 kHz bottleneck in training features or reconstruction.
A high bin count oversamples the bank; independent frequency resolution still
depends on window length, not just the number of bins.

Analysis follows the direct complex, variable-window Loiacono approach used
in JCut's audio_spectrum_loiacono.comp and the local Loiacono/JTune projects.
For waveform reconstruction, this implementation adds a frequency-quadrature-
weighted, regularized dual of the analysis bank. It reconstructs the central
128 samples of each 2,048-sample analysis frame, with global Hann overlap-add
at 64-sample hops. A one-time dense matrix solve builds the dual; it does not
use an FFT. The central region avoids the ill-conditioned outer edges of
variable-window frames. Unity gain still executes analysis and synthesis;
there is no dry-audio bypass in the reconstruction test.

The revised 16,105-parameter convolutional model is trained from random initialization
and estimates bounded gains on the 4,096 bins while retaining coefficient
phase. Gains are smoothed across three frames. Exact silence stays zero.
Frame-local magnitude normalization prevents lower playback level alone from
being interpreted as nonspeech. Dilated convolutions cover 171 frequency bins
and 107 time frames. Fifty-four context frames cover the neural receptive field and gain smoothing,
so tile boundaries do not reset the processing or overlap-add state.
Model metadata v3 selects these features and context. Earlier metadata v2
retains its original absolute-magnitude features, 7,281 parameters and 16-frame
halo, so old model files are not silently reinterpreted.

Analysis projections, neural inference, and dual synthesis all execute through
explicit Vulkan FP32 tensors in ncnn. CPU code handles framing, features,
gain multiplication and overlap-add. ncnn is the execution engine, not a
pretrained model. Training uses PyTorch/CUDA; it is not Vulkan training.
No UniPASE, Resemble, or DeepFilterNet weights are used. The model cannot
infer missing words or recover arbitrary lost bands/reverberation. It is an
experimental standalone offline treatment, not an automatic editor effect.

Build from the repository root:

  ./build.sh --target jcut_speech_restore

The native executable consumes mono little-endian float32 PCM at 48 kHz.
For WAV input, resampling, channel preservation and float WAV output:

  python3 scripts/speech_reconstruction/process.py \
    --model /mnt/DNA/audio-processing/jcut-speech/loiacono-nonspeech-v4-20261122/jcut_speech \
    --input input.wav --output reconstructed.wav

--strength 0.5 applies half the learned correction in log-gain space, then
resynthesizes the corrected complex Loiacono coefficients. It is not a dry/wet
mix. For each bin/frame, gain(s) = exp(s * smooth_log_gain). Strength 0 still
executes analysis and dual synthesis with unity gains; strength 1 preserves the
full model behavior. Valid strengths are finite numbers in [0, 1].

Offline report adjustment (2026-11-22):
  python3 scripts/speech_reconstruction/strength_review.py \
    --trial-root /mnt/Cancer/PanelVid2TikTok/LifeTech/restoration_trial_20261121

The report slider selects 21 independently resynthesized settings (0.05 steps).
The native --strength-grid 21 option shares analysis/prediction, but executes
synthesis separately at each strength. Phone model auditions share the original
player's gain; clean/noise controls retain their common gain. Every strength has
the same playback gain, with no post-render loudness matching or crossfading.
Strength 0 is a numerical transform round trip, not bit-exact source bypass.
Existing report scores remain measurements at strength 1. Receipts record input,
model, renderer and binary hashes, all output hashes, endpoint parity, midpoint
versus waveform-crossfade difference, and peak across all strengths.
test_strength.py checks all three models, arbitrary intermediate settings,
native/PyTorch parity, grid parity, unity, silence, tiling, stereo and invalid
inputs. Test/build receipts are appended to test-runs.jsonl.
--cpu explicitly selects diagnostic CPU execution. Vulkan is the default and
never silently falls back. Existing outputs are refused. There is no hidden
limiter or normalization; inspect the .run.json peak before integer mastering.
Each channel is limited to one hour, requiring about 4.2 GB for the native
in-memory input/output and overlap-add buffers, plus model/tile allocations.

The model prefix identifies .param, .bin, .meta, .analysis.param/.bin and
.synthesis.param/.bin. The active executable rejects FFT-v1 checkpoints.
Original v1 source and artifacts remain archived under:

  /mnt/DNA/audio-processing/jcut-speech/v1-20261122/source/

Training (NumPy, SciPy, SoundFile, PyTorch):

  python3 scripts/speech_reconstruction/train.py \
    --manifest /mnt/Cancer/PanelVid2TikTok/LifeTech/restoration_trial_20261121/training/techunity_speech/manifest.jsonl \
    --noise-manifest /mnt/DNA/audio-processing/jcut-speech/techunity-nonspeech-20261122/manifest.jsonl \
    --output /mnt/DNA/audio-processing/jcut-speech/NEW_RUN --steps 4000

The output directory must be new. The script builds the Loiacono bank and
its dual, verifies hashes of reference clips, and loads only the train and
validation partitions from the authorized Tech Unity source. Checkpoint
selection uses fixed validation corruptions. Training uses direct time-domain
FIR attenuation, echoes, colored/white noise, tones, bursts, clipping, clean
identity examples, noisy speech pauses, and nonzero noise-only examples.
The old generator incorrectly multiplied noise by zero clean RMS and then
selected the identity branch for all silence examples; it never taught actual
noise-only suppression. The revised categories are disjoint: 20% clean speech,
25% noise only, 55% noisy speech. Noise level is independent of clean silence.
Speech RMS is randomized over -38 to -16 dBFS and mixture SNR over -5 to 25 dB.
Explicit bounded gain supervision supplements coefficient and waveform loss.
There is no FFT in the degradation generator or training loss.
These are synthetic proxies, not measured phone transfer functions. Training
cycles across all 293 train clips using random 250 ms crops; validation uses
fixed 250 ms crops from 71 clips. All clips come from one event, so validation
is time-disjoint but not speaker-disjoint. The waveform loss uses actual
Loiacono dual synthesis, in addition to coefficient and smoothness losses.

Earlier model, provenance, basis, training results and exported Vulkan weights:

  /mnt/DNA/audio-processing/jcut-speech/loiacono-v2-20261122/

Revised nonspeech training run (native model format v3):

  /mnt/DNA/audio-processing/jcut-speech/loiacono-nonspeech-v4-20261122/

prepare_noise.py uses cached VAD and YAMNet results from the authorized Tech
Unity recording to export two-second nonspeech negatives. Both speech scores
must remain below 0.1, including 200 ms guard context. Merely being excluded
from the speech manifest is insufficient. Train/validation/test time boundaries
retain the original ten-second guards. There are 122 train, two validation,
and 29 test negatives; validation event diversity is consequently limited.
Automatic screening may still misclassify sounds. No test clips are loaded
by train.py, and clean speech targets still come only from the speech manifest.

The CUDA environment is local/deepfilternet:0.5.7-pre-pytorch2.14.1-cu126
(torch 2.14.1+cu126). This image supplies libraries only. No DeepFilterNet
code or weights participate. Mount the script directory read-only, reference
clips read-only at their original paths, and an off-drive output directory;
run train.py with the Python entrypoint, --gpus all, and --network none.

Correctness checks (requires a Vulkan GPU):

  python3 scripts/speech_reconstruction/verify.py \
    --binary build/jcut_speech_restore \
    --basis /mnt/DNA/audio-processing/jcut-speech/loiacono-v2-20261122/loiacono_basis.npz \
    --version 3 --output /tmp/speech-verification.json

Checks cover true analysis/synthesis identity for short signals, impulses,
noise, DC and Nyquist; nonidentity PyTorch/CPU/Vulkan agreement; independence
from tile size; exact silence; and rejection of nonfinite input. A separate
basis test bounds the center-region dual identity error. None of these checks
establishes listening quality.
Run --version 2 separately for backward compatibility. Version 3 also checks
that lowering input level by 26 dB leaves the inferred treatment unchanged.
test_training.py checks nonzero negatives, clean quiet speech, and pauses.

Generate listening comparisons and held-out diagnostics:

  python3 scripts/speech_reconstruction/evaluate.py \
    --binary build/jcut_speech_restore \
    --model /mnt/DNA/audio-processing/jcut-speech/loiacono-nonspeech-v4-20261122/jcut_speech \
    --trial-root /mnt/Cancer/PanelVid2TikTok/LifeTech/restoration_trial_20261121 \
    --output /mnt/DNA/audio-processing/jcut-speech/NEW_EVALUATION

Evaluation renders with Vulkan and compares six phone excerpts plus held-out
synthetic/clean/silence controls. Auditions are level-matched and remeasured
with FFmpeg. Legacy STOI/spectral metrics may use FFT internally for measurement
only; their results never generate or modify the audio. The test set is only
three four-second synthetic clips, and does not establish perceptual superiority.
--previous-output compares against an existing JCut evaluation without changing
its audio. suppression_review.py separately renders noise-only, quiet speech,
and speech-with-background controls through both checkpoints. It uses identical
playback gain within each comparison; independently matching noise-only outputs
would hide actual attenuation. It reports speech gain/distortion alongside noise
reduction to expose a model that simply turns everything down.

The nonspeech-model listening report:

  /mnt/Cancer/PanelVid2TikTok/LifeTech/restoration_trial_20261121/analysis/jcut_loiacono_nonspeech_20261122/report.html

Engine references:
https://github.com/Tencent/ncnn/wiki/param-and-model-file-structure
https://github.com/Tencent/ncnn/wiki/vulkan-notes

Nonspeech revision review
-------------------------
The revised model suppresses two held-out applause clips by 11-13 dB, two
music clips by 3-8 dB, white noise by 20 dB and hum by 18 dB. Quiet clean
speech loses about 1.1 dB on average. This is not an overall quality win:
legacy synthetic STOI falls from 0.881 to 0.831, while quiet speech/background
mixture SI-SDR improves from 5.8 to 7.5 dB. Treat this as an experimental
stronger-suppression option; assess consonants and tone before full use.
The fixed synthetic diagnostics have been reused during development.
summarize_review.py attaches these measured tradeoffs to the listening report;
recognize_review.py optionally adds offline ASR consistency transcripts.

Paired clean-speech preservation training
---------------------------------------
train_preserving.py fine-tunes our own v3-format checkpoint. Every batch keeps
an additional uncorrupted speech copy, independently of whether the degradation
sampler generates speech, a pause, or noise-only input. Relative waveform RMS
error and a coefficient-change penalty explicitly protect clean and quiet voices.
The combined validation objective selects the checkpoint; test audio is never
loaded by training. The native architecture, Loiacono bank, and phase handling
are unchanged. This is learned preservation, without a dry mix or residual gate.

The preservation weight matters: 2.0 collapsed toward identity on validation and
was rejected before test evaluation. The completed comparison uses 0.25. This
is a preservation/suppression tradeoff, not proof of a universally better model.

  python3 scripts/speech_reconstruction/train_preserving.py \
    --manifest /mnt/Cancer/PanelVid2TikTok/LifeTech/restoration_trial_20261121/training/techunity_speech/manifest.jsonl \
    --noise-manifest /mnt/DNA/audio-processing/jcut-speech/techunity-nonspeech-20261122/manifest.jsonl \
    --initial /mnt/DNA/audio-processing/jcut-speech/loiacono-nonspeech-v4-20261122 \
    --output /mnt/DNA/audio-processing/jcut-speech/NEW_RUN \
    --steps 3000 --preservation-weight 0.25

Use the same local CUDA container and read-only source mounts described above.
run_logged.py records command, UTC date, exit status and source/input fingerprints
in the adjacent test-runs.jsonl; pass manifests and model files with --input.
verify_checkpoint.py checks the actual trained export against PyTorch and CPU,
Vulkan tile independence, amplitude scaling and exact digital silence. It does
not regenerate exported weights, so incorrect export files are detectable.

clean_review.py samples 12 uniformly spaced test clips at -20 and -38 dBFS RMS.
Its engineering preservation criteria are gain within 0.5 dB, waveform RMS error
at most 8%, and SI-SDR at least 25 dB. It reports individual failures, not just
means. All audition versions in each row use identical gain. These criteria do
not constitute a human listening assessment. The single-event limitation remains.

review_preserving.py runs checkpoint verification, the existing phone/synthetic
comparison, noise controls, the expanded clean review, and the measured summary.
Previous noise outputs can be reused only after matching the checkpoint, binary,
and exact input samples. Each stage has a separate fingerprinted run record.

Completed preservation comparison — 2026-11-22
--------------------------------------------
Model: /mnt/DNA/audio-processing/jcut-speech/loiacono-balanced-v6-20261122/jcut_speech
Report: /mnt/Cancer/PanelVid2TikTok/LifeTech/restoration_trial_20261121/analysis/jcut_loiacono_preserving_20261122/report.html

The 3,000-step fine-tune selected step 3,000 using validation only. Across 12
time-held-out clean clips at normal and quiet levels (24 cases), mean waveform
error fell from 20.8% to 5.3%; mean gain changed from -0.96 to -0.08 dB; mean
SI-SDR improved from 14.0 to 25.8 dB. Sixteen of 24 cases passed all declared
preservation thresholds, compared with zero for the aggressive nonspeech model.
Eight cases still fail: clean preservation is improved, not universally solved.

Hiss attenuation remains 19.4 dB (previously 19.9); hum is 14.6 dB (17.9).
Applause attenuation falls to 2.8-4.9 dB (11.0-13.5); music to 0.3-2.3 dB
(2.6-8.0). The legacy synthetic STOI rises from 0.831 to 0.866 but remains below
the unprocessed input's 0.881. Original v2 scored 0.881 on that diagnostic;
this revision is a speech-preserving alternative to the aggressive v4 model,
not evidence of universal superiority over every earlier model.

The actual trained export passed CPU/PyTorch/Vulkan parity (maximum Vulkan
error 4.5e-7), exact silence, level scaling and tile independence. Two loss
regressions passed. The report audit verified 132 playable audio files and
common playback gain for every clean-speech row. One Vulkan initialization
failure during suppression rendering was recorded; retry passed. Native source
and executable fingerprints match the earlier tested build, so its build and
transform checks were reused without rebuilding.

The retained training snapshot is under source/ in the model directory; final
review tools and the repository's current training CLI are under source-final/.
The explicit training command used --preservation-weight 0.25; this is also the
current CLI default. Original checkpoints, source media and prior WAVs remain.

Phone-recording restoration (2026-11-23)
--------------------------------------
phone_restore.py applies nonspeech v4 at log-gain strength 0.80 to the original
48 kHz float stereo decode. It retains both channels. Two-minute chunks include
4,608 context samples at each available edge, aligned to the 64-sample hop.
Only the valid centers are retained; there is no waveform crossfade at seams.
A new chunk is refused if non-silent input yields an effectively silent region.
One retry is recorded; verified chunks can be resumed using matching hashes.

Tone/mastering: 75 Hz two-pole high-pass, -2 dB at 320 Hz (Q 0.7), +3 dB at
2.7 kHz (Q 0.7), stereo-linked 2.2:1 RMS compression (10 ms attack, 180 ms
release), one fixed file gain, and a 192 kHz peak limiter before 24-bit delivery.
The gain is solved through the limiter to reach -16 LUFS; measured true peak
must remain at or below -1.5 dBTP. This is not a dedicated dereverberator.

Example:
  python3 scripts/speech_reconstruction/phone_restore.py \
    --input /path/to/original_48k_float.wav --output-dir /path/to/new_outputs

phone_native512.py is a pinned launcher for the already built native executable
with 512-frame tiles. Its exact binary checksum is checked before execution.
Pass --binary scripts/speech_reconstruction/phone_native512.py for long files.
The chunk/stereo check compares against the existing whole-clip native render;
maximum difference at seams was below 6.4e-8, including the larger tile size.

To repair mastering without reprocessing a verified reconstruction, use
--master-only --input <stem>_loiacono_restored_float.wav. This requires its
matching .render.json receipt. Earlier processing code is archived under
/mnt/DNA/audio-processing/jcut-speech/phone-restoration-20261123/source-first/.
The first full-file master missed the loudness target because of transient
peaks; the revised fixed-gain solve reuses that verified reconstruction.

Listening report:
  restoration_trial_20261121/analysis/phone_restored_20261123/report.html
Full stereo WAVs:
  restoration_trial_20261121/outputs/phone_restored_20261123/
phone_report.py reuses the six already verified, loudness-matched mono preview
comparisons when adding completed full stereo downloads. The separate original
left-microphone players are listening comparisons, not a claim that larger
channel amplitude means better intelligibility. No recordings were used to
retrain the model in this treatment. Original videos and older masters remain.

Tech Unity as authoritative waveform reference — 2026-11-23
----------------------------------------------------------
train_reference.py adds a local preservation loss: the worst quarter of active
20 ms windows receive additional weight, alongside whole-crop waveform and
coefficient error. Every reference target remains the original Tech Unity
speech, with only declared uniform level changes and model-rate resampling.
No enhanced audio or automatic transcript replaces a reference target.

The training input remains 293 train and 71 validation excerpts with the
existing time guards. The 47 test excerpts are excluded from training and
checkpoint selection. Validation selects minimum preservation loss subject to
at most 5% restoration-loss regression and at most 1 dB lost attenuation on
each validation noise control. Those two noise controls have limited coverage.
A weight-0.5 pilot was rejected on validation; the completed run uses 0.1.

Run artifacts (the parent directory was relocated during this run):
  /mnt/DNA/climatesummit26/jcut-speech/techunity-reference-20261123/

reference_audit.py checks the previous 12-excerpt review against exact source
samples, identifies the four unique failing excerpts, and exposes their worst
active 250 ms intervals with common-gain players and band measurements. These
intervals are not human-verified word boundaries.

reference_evaluate.py evaluates a frozen checkpoint against all 47 held-out
excerpts at recorded and quiet levels. Every fourth excerpt additionally gets
fixed noise, hum, reflections and low-pass corruption, retaining the original
as the paired target. It stores raw float output, common-gain listening WAVs,
per-case metrics, source locations, model hashes and a declared protocol.
The native renderer uses 512-frame tiles after actual-checkpoint parity checks.
No silent CPU fallback is permitted. One explicitly logged retry is allowed for
a failed native render or an unexpected near-silent bounded-gain result.

reference_review.py orchestrates native verification, the expanded reference
benchmark, speech/noise controls, LifeTech comparisons, the summary and browser
playback checks. reference_summary.py reports every promotion gate. A complete
recording should not be promoted merely because a training loss improved:
all clean cases must pass the existing preservation thresholds, each paired
corruption category must not worsen mean SI-SDR relative to untreated input,
and noise attenuation must remain within 1 dB of v6 on every reported control.

Report:
  /mnt/Cancer/PanelVid2TikTok/LifeTech/restoration_trial_20261121/analysis/techunity_reference_20261123/report.html

The expanded evaluation is still from one event; earlier test subsets were
reused during development. It is not an independent-event benchmark, a
human-verified transcript test, or proof of reconstructing missing words.

Completed reference-first results: checkpoint 2400/3000; 46/47 clean excerpts
pass at each level versus 29/47 for v6. Mean relative waveform error falls from
5.268% to 3.411%; the previously audited subset improves from 16/24 to 22/24.
White-noise paired SI-SDR is 12.47 dB versus 12.84 dB for v6 (input 6.00 dB);
hum improves to 20.79 dB versus 18.38 dB (input 6.00 dB). Synthetic echo is
essentially unchanged from input; bandwidth loss is not restored. Noise-only
attenuation weakens, including applause from 4.91 to 3.61 dB on one control.
All three promotion gates fail, so this checkpoint remains experimental and
does not replace the existing full LifeTech renders.

Native CPU/Vulkan parity, tile/level invariance, silence, four focused unit
tests, and report link/audio/browser checks pass. A transient Vulkan device
initialization failure interrupted the first suppression run; its partial
outputs and log are retained, and the repeated stage completed successfully.
No CPU fallback was used. final_review_source/ retains the evaluation scripts
and their checksums; review_logs/ and the report JSON retain measurements.

Echo and bandwidth waveform reconstruction — 2026-11-23
------------------------------------------------------
recovery_model.py adds an independent waveform residual U-Net: strided
convolutions, seven dilated context layers, encoder skips, and transposed
convolutions. Each specialist has 191,520 parameters. Unlike the old gain-only
model, it can change phase and predict a waveform correction. Bias-free layers
preserve digital silence. The native implementation is FP32 ncnn/Vulkan with
64-sample alignment and 12,288-sample halos. It contains no FFT/STFT stage.

train_recovery.py trains on the 293 original Tech Unity training excerpts and
selects checkpoints on the 71 validation excerpts. Echo delays, amplitudes,
reflection counts, low-pass cutoffs and lengths vary during training. Separate
echo and bandwidth specialists outperform the attempted joint objective on
validation; both joint pilots are retained as unsuccessful experiments.
Targets remain original source speech, resampled and uniformly scaled only.
The high-band experiment additionally supervises direct quadrature magnitude
envelopes; it does not use a GAN, pretrained voice, or generated transcript.

select_recovery.py selects cascade strengths using validation only. Recipes
pin every native model artifact by SHA-256. Export must spell floating-point
ncnn array values explicitly (1.0, not 1); trained-checkpoint parity caught and
fixed this distinction. verify_recovery.py checks actual trained exports on
CPU and Vulkan, chunk boundaries, level scaling, and exact silence. The old
Loiacono checkpoint also retains its parity, tile and silence checks.

The native executable reads JCUT_WAVEFORM_V1/V2 metadata automatically. V2
fades the correction over the 256 ms of missing context at recording endpoints;
it never fades internal tile boundaries, and preserves the exact first/last
samples. This addressed the additional tail's boundary failure; those results
then became development diagnostics, not an independent blind test. For this
model type, --strength scales the predicted waveform residual; the existing
Loiacono metadata still selects log-gain scaling. Both stages are offline
preparation of selectable audio sidecars; they are not installed in an audio
callback. Build verification: ./build.sh --target jcut_speech_restore

Run artifacts and immutable training source snapshots:
  /mnt/DNA/climatesummit26/jcut-speech/echo-bandwidth-20261123/

To process a WAV with a frozen, checksum-verified recipe (never overwrites):
  python3 scripts/speech_reconstruction/recover.py \
    --recipe /mnt/DNA/climatesummit26/jcut-speech/echo-bandwidth-20261123/recipe-endpoints.json \
    --input /path/to/source.wav --output /path/to/source_echo_bandwidth_estimate.wav

This preserves channels and duration at 48 kHz and writes a float WAV plus a
.recovery.json receipt. Put the output beside the matching video to make it
available in JCut's filename-based sidecar selector. No implicit mastering,
peak limiting, or loudness normalization is part of reconstruction.

evaluate_recovery.py tests the same frozen cascade on every condition. Its
--unused-tails option additionally evaluates all >=2-second tails beyond the
first four seconds of test excerpts, without selecting models on those tails.
band_envelope_audit.py reports estimated 4–16 kHz envelopes separately from
sample-level fidelity; matching a spectral envelope does not prove recovery of
original missing phase. Completely absent words are not recoverable with
certainty from a different clean recording of a voice. LifeTech has no aligned
clean target, so recovery_phone_review.py supplies common-gain comparisons.

Final measured outcome remains experimental: main echo SI-SDR improves by
1.00 dB, smooth bandwidth limitation by 0.21 dB, and the 8 kHz missing-band
case by only 0.003 dB. Main clean preservation passes 46/47 excerpts at each
level; additional tails pass 7/7 at each level after endpoint handling. One
distinct clean excerpt still fails. Hard-bandwidth tails regress by 0.07 dB.
Full-recording promotion is withheld and existing LifeTech masters are intact.
This implements and verifies an echo/bandwidth reconstruction path, but does
not establish successful recovery of genuinely absent frequency content.

Final report:
  /mnt/Cancer/PanelVid2TikTok/LifeTech/restoration_trial_20261121/analysis/echo_bandwidth_endpoints_20261123/report.html
The final 203-case reference sweep uses explicitly selected PyTorch CUDA,
after verifying that checkpoint exports match the native artifacts. Actual
trained V2 CPU/Vulkan parity, exact endpoints, silence, level scaling and tile
checks pass; LifeTech comparisons are native Vulkan renders. Provenance names
the evaluation backend. Earlier native sweeps and rejected runs are retained.
