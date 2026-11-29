# HDR input color handling

JCut automatically converts video tagged with PQ (SMPTE ST 2084) or HLG
(ARIB STD-B67) into the SDR Rec.709 RGB used by the compositor and exports.
The conversion precedes creative grading and remains active when grading
preview is disabled. Ordinary SDR inputs bypass HDR tone mapping.

The clip inspector's **Grade → Source color** section shows the source transfer
function, primaries, range, and automatic conversion policy. Metadata is probed
asynchronously so selecting a clip does not block the inspector.

The conversion includes:

- Source YUV matrix and full/limited range interpretation.
- PQ decoding into absolute luminance, or HLG decoding with the reference
  1000-nit display and system gamma 1.2.
- Linear-light BT.2020 or Display P3 (D65) to Rec.709 gamut conversion.
- For static HDR: desaturation of negative out-of-gamut components toward neutral, followed by
  an RGB-ratio-preserving extended Reinhard highlight curve and Rec.709 encoding.
- PQ peak selection from valid MaxCLL, then mastering-display maximum luminance,
  then 1000 nits. Values outside 100–10000 nits are treated as invalid.

The Vulkan hardware import shader and the software rendering fallback use the
same equations. Software HDR conversion retains a 16-bit intermediate before
producing the compositor's 8-bit RGBA. The direct preview and GPU export share
the hardware import path. The standalone renderer also applies this conversion.

HDR10+ scene metadata is read from each decoded frame, including after seeking.
For single-window ST 2094-40 application versions 0 and 1, scene MaxSCL (or the
highest supplied MaxRGB percentile when MaxSCL is zero) supplies the scene peak.
An authored knee and Bezier curve replace the static Reinhard curve. The curve
is adapted from its authored target display to JCut's 100-nit SDR output using
libplacebo's ST 2094-40 display adaptation, then applied to normalized linear
maxRGB in the source gamut. Conversion to Rec.709 compresses out-of-gamut colors
toward neutral to fit both black and white bounds. There is no second Reinhard
pass over the authored curve. Without an authored curve, valid scene peak data
still takes precedence over static metadata.

Missing, malformed, unknown-version, multi-window, display-peak-grid, and
optional saturation-mapping metadata use the static fallback. Regional window
blending, display peak grids, and optional saturation mapping are not implemented.
The color converter does not cache metadata from a previous frame; it uses each
AVFrame's side data. FFmpeg may propagate HEVC scene metadata until replaced.
The Grade tab probes the first decodable frame and labels this as a sample;
rendering always uses the metadata on the actual frame, not the UI probe.

In `jcut_imgui`, **Grade → Source color → Ignore HDR10+ scene info** is a
per-clip override, off by default. It is saved with the project and supports undo.
When checked, preview and export ignore dynamic scene curves and scene peak
statistics, using static mastering/MaxCLL metadata (or the 1000-nit fallback)
instead. HDR transfer decoding and gamut conversion remain enabled.

This is SDR output, not HDR passthrough. Source mastering
white-point coordinates describe the mastering display and are not camera white
balance controls; no additional camera white balance correction is inferred.

Previously generated proxies or rendered files are not rewritten. Regenerate
proxies created from HDR footage if they already contain incorrectly converted
SDR pixels. Source selection uses each decoded file's own metadata, avoiding
double tone mapping of correctly tagged SDR proxies.

Transfer-function reference: [ITU-R BT.2100](https://www.itu.int/rec/R-REC-BT.2100).
Scene curve reference: [SMPTE ST 2094-40:2020, section 8.7 and Annex B](https://pub.smpte.org/pub/st2094-40/st2094-40-2020.pdf).
Display adaptation is adapted from [libplacebo tone_mapping.c](https://github.com/haasn/libplacebo/blob/master/src/tone_mapping.c),
licensed LGPL-2.1-or-later (license in `docs/libplacebo-LGPL-2.1.txt`).
JCut's SDR/gamut rendering policy is not a claim of HDR10+ certification or a
camera white-balance correction.

Validation:

```sh
./build.sh --target jcut
./build.sh --target jcut_imgui
./build.sh --target test_media_color_passthrough
QT_QPA_PLATFORM=offscreen ./build/tests/test_media_color_passthrough
# CUDA/Vulkan host: compare real hardware rendering against software output.
QT_QPA_PLATFORM=offscreen JCUT_TEST_HDR_GPU=1 ./build/tests/test_media_color_passthrough
# Optional real-file check at source frame 300 (use a 30 fps HDR10+ clip):
QT_QPA_PLATFORM=offscreen JCUT_TEST_HDR_GPU=1 \
  JCUT_TEST_HDR10PLUS_SOURCE=/path/to/hdr10plus.mp4 \
  JCUT_TEST_HDR10PLUS_OUTPUT=/tmp/hdr10plus-render.png \
  ./build/tests/test_media_color_passthrough
```

Tests include analytic Bezier reference values, display adaptation, malformed
metadata, and a real three-frame HEVC SEI fixture with two different scene curves
and a frame with unusable scene statistics requiring static fallback. The fixture is decoded in both forward and backward
order and compared across software conversion and CUDA/Vulkan rendering.
