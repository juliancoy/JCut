# White balance stabilization (ImGui)

In **Effects → White Balance Stabilization**, seek to a frame with the desired
color balance and enable the effect. The first enable analyzes the clip using
that frame as its reference. **Analyze using playhead** replaces the analysis
using a new reference. Analysis runs in the background with progress and cancel.
The toggle and strength slider apply immediately after analysis. Disable retains
the analysis; re-enable reuses it. Normal grading and its preview toggles remain
independent. Analysis, strength, and enable changes support undo and project saves.

The detector measures 25th/50th/75th percentile RGB histogram shifts in a 12×8
region grid. It compares red/green and blue/green ratios in linear light, rejecting
clipped, dark, and transparent pixels. Exposure-normalized spatial descriptors
match nearby regions, and consensus rejects inconsistent regions such as moving
colored objects. Corrections are temporally smoothed; uncertain samples hold the
last estimate. Detected scene cuts are refined to individual source frames and
never interpolated across. The selected reference anchors its shot; other shots
use their first analyzed frame. It stabilizes relative color, not absolute white.

Analysis samples every six timeline frames, with an adaptive cap of about 3600
samples for long clips. Small or very brief changes between samples may be missed.
Rapid motion, flat scenes, large reframing, and mixed lighting can defeat matching
or scene detection. True lighting changes and camera white-balance changes cannot
always be distinguished from rendered video. Use a lower strength or disable the
effect where preserving the original lighting is preferable.

Corrections are stored at source-frame positions, so trimming, splitting, moving,
and speed changes preserve their timing. Extending a clip beyond its analyzed
range holds the nearest available correction; analyze again to cover new footage.
Changing source identity or the HDR scene-metadata override bypasses stale analysis
until reanalysis. Analysis reads the original source before grading and effects.
RGB gain is applied in linearized SDR before grading, with neutral luminance
normalization. Alpha is preserved. This cannot recover clipped color information.
Channel ratios are bounded to 1/4–4× so strong warm casts are not truncated at 2×.

On supported NV12/P010/P016 CUDA-decoded video, ImGui's direct preview applies
white balance in the existing Vulkan conversion shader, after HDR-to-SDR conversion
and before creative grading. Only three gain values are sent from the CPU; no
frame download or CPU pixel correction is introduced. The existing CUDA/Vulkan
handoff includes a device-to-device copy, not a host transfer. HDR, histogram,
curves, and normal grading remain on this path.

Standalone export and composed preview apply the correction through the same
Vulkan conversion shader when CUDA surfaces can be imported, before their existing
RGBA readback/composition path. This moves the correction to GPU; it does not make
the entire existing export pipeline zero-copy. Software-only sources and auxiliary
difference-matte/echo frames retain the matching CPU fallback.

Analysis uses a background Vulkan compute pass on retained CUDA frames. Only
96 region descriptors (7.5 KiB per sampled frame) are read back for CPU matching
and temporal smoothing. Unsupported hardware decode/import falls back explicitly
to uploading a small software-decoded frame; histogram calculation still uses
Vulkan. Playback only evaluates the saved source-frame correction. The control is
exposed in the ImGui shell, not the legacy Qt inspector.


Analysis is atomically saved beside the original source as
`video.mp4.jcut-white-balance.json`. The versioned sidecar contains source path,
size and modification time, HDR override, reference source frame, backend and
all correction samples. Enabling validates and reuses it when it covers the
clip; stale, incompatible, malformed or incomplete caches trigger reanalysis.
Explicit **Analyze using playhead** replaces it using the new reference. Strength
and enable state remain project settings. A sidecar write failure is reported
and the new analysis is not applied. Project JSON retains samples for portability.

For calibrated reviews, `jcut_color_review` can render a list of timeline frames
and collect GPU histogram statistics from a normalized source region. Region
keyframes are JSON objects with `frame` and `bounds: [left, top, right, bottom]`;
they interpolate by default (`interpolate: false` on the next key holds the
previous bounds). A fixed neutral object can avoid contamination from changing
slides and moving people. The readback remains 96 descriptors, not image pixels.
This is a review/calibration tool; the inspector's normal analysis still uses
the full-frame relative matcher. `write-sidecar SOURCE EFFECT_JSON` explicitly
saves calibrated samples in the same validated sidecar format.
