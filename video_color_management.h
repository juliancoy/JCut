#pragma once

#include "hdr10plus_tone_mapping.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/mastering_display_metadata.h>
#include <libswscale/swscale.h>
}

namespace jcut::color {

// The compositor and SDR export operate on display-encoded Rec.709 RGB.
// Keep these parameters and equations in sync with nv12_buffer_to_rgba.comp.
struct HdrParameters {
    int transfer = 0; // 0 = SDR passthrough, 1 = PQ, 2 = HLG
    int primaries = 0; // 0 = Rec.709, 1 = BT.2020, 2 = Display P3 (D65)
    float peakNits = 1000.0f;
    Hdr10PlusParameters hdr10Plus;
};

inline bool isHdr(AVColorTransferCharacteristic transfer)
{
    return transfer == AVCOL_TRC_SMPTE2084 || transfer == AVCOL_TRC_ARIB_STD_B67;
}

inline HdrParameters hdrParameters(const AVFrame* frame, bool ignoreHdr10PlusSceneInfo = false)
{
    HdrParameters p;
    if (!frame || !isHdr(frame->color_trc)) return p;
    p.transfer = frame->color_trc == AVCOL_TRC_SMPTE2084 ? 1 : 2;
    p.primaries = frame->color_primaries == AVCOL_PRI_BT2020 ? 1
        : frame->color_primaries == AVCOL_PRI_SMPTE432 ? 2 : 0;
    if (frame->color_primaries == AVCOL_PRI_UNSPECIFIED &&
        (frame->colorspace == AVCOL_SPC_BT2020_NCL ||
         frame->colorspace == AVCOL_SPC_BT2020_CL)) p.primaries = 1;
    // HLG uses the BT.2100 reference 1000-nit display/system gamma of 1.2.
    // Mastering-display chromaticities describe the monitor, not camera WB.
    if (p.transfer == 1) {
        const auto* mastering = av_frame_get_side_data(frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
        if (mastering && mastering->size >= sizeof(AVMasteringDisplayMetadata)) {
            const auto* m = reinterpret_cast<const AVMasteringDisplayMetadata*>(mastering->data);
            if (m->has_luminance && m->max_luminance.den > 0) {
                const double peak = av_q2d(m->max_luminance);
                if (std::isfinite(peak) && peak >= 100.0 && peak <= 10000.0)
                    p.peakNits = static_cast<float>(peak);
            }
        }
        const auto* light = av_frame_get_side_data(frame, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
        if (light && light->size >= sizeof(AVContentLightMetadata)) {
            const auto* m = reinterpret_cast<const AVContentLightMetadata*>(light->data);
            if (m->MaxCLL >= 100 && m->MaxCLL <= 10000) p.peakNits = float(m->MaxCLL);
        }
    }
    if (!ignoreHdr10PlusSceneInfo) p.hdr10Plus = hdr10PlusParameters(frame);
    if (p.hdr10Plus.mode) p.peakNits = p.hdr10Plus.peakNits;
    return p;
}

inline float pqToNits(float encoded)
{
    // ITU-R BT.2100 / SMPTE ST 2084 EOTF.
    const float v = std::pow(std::clamp(encoded, 0.0f, 1.0f), 1.0f / 78.84375f);
    return 10000.0f * std::pow(std::max(v - 0.8359375f, 0.0f) /
        std::max(18.8515625f - 18.6875f * v, 1e-6f), 1.0f / 0.1593017578125f);
}

inline float hlgToScene(float encoded)
{
    const float v = std::clamp(encoded, 0.0f, 1.0f);
    return v <= 0.5f ? v * v / 3.0f
        : (std::exp((v - 0.55991073f) / 0.17883277f) + 0.28466892f) / 12.0f;
}

inline float encode709(float linear)
{
    const float v = std::clamp(linear, 0.0f, 1.0f);
    return v < 0.018f ? 4.5f * v : 1.099f * std::pow(v, 0.45f) - 0.099f;
}

inline std::array<float, 3> hdrToSdr(std::array<float, 3> rgb, const HdrParameters& p)
{
    if (!p.transfer) return rgb;
    for (float& v : rgb) v = p.transfer == 1 ? pqToNits(v) / 100.0f : hlgToScene(v);
    if (p.transfer == 2) {
        const float luminance = std::max(0.2627f * rgb[0] + 0.6780f * rgb[1] + 0.0593f * rgb[2], 0.0f);
        const float ootf = 10.0f * std::pow(luminance, 0.2f);
        for (float& v : rgb) v *= ootf;
    }
    if (p.hdr10Plus.mode == 2) {
        // ST 2094-40 operates on source-gamut, normalized linear maxRGB.
        const float peak = p.peakNits / 100.0f;
        for (float& v : rgb) v = std::min(v / peak, 1.0f);
        const float signal = std::max({rgb[0], rgb[1], rgb[2]});
        const float scale = signal > 0.0f ? hdr10PlusCurve(signal, p.hdr10Plus) / signal : 0.0f;
        for (float& v : rgb) v *= scale;
    }
    const auto c = rgb;
    if (p.primaries == 1) {
        rgb = {1.660491f*c[0] - 0.587641f*c[1] - 0.072850f*c[2],
              -0.124550f*c[0] + 1.132900f*c[1] - 0.008349f*c[2],
              -0.018151f*c[0] - 0.100579f*c[1] + 1.118730f*c[2]};
    } else if (p.primaries == 2) {
        rgb = {1.224940f*c[0] - 0.224940f*c[1],
              -0.042057f*c[0] + 1.042057f*c[1],
              -0.019638f*c[0] - 0.078636f*c[1] + 1.098274f*c[2]};
    }
    // Bring negative out-of-gamut components toward neutral before mapping
    // highlights. One RGB scale preserves channel ratios through the shoulder.
    const float luminance = std::max(0.2126f*rgb[0] + 0.7152f*rgb[1] + 0.0722f*rgb[2], 0.0f);
    const float minimum = std::min({rgb[0], rgb[1], rgb[2]});
    if (minimum < 0.0f) {
        const float saturation = luminance / std::max(luminance - minimum, 1e-6f);
        for (float& v : rgb) v = luminance + (v - luminance) * saturation;
    }
    if (p.hdr10Plus.mode == 2) {
        // Fit the mapped wide-gamut color into SDR without clipping individual
        // channels or tone-mapping the authored curve a second time.
        const float neutral = std::clamp(luminance, 0.0f, 1.0f);
        float saturation = 1.0f;
        for (float v : rgb) {
            if (v > neutral) saturation = std::min(saturation, (1.0f - neutral) / (v - neutral));
            if (v < neutral) saturation = std::min(saturation, neutral / (neutral - v));
        }
        for (float& v : rgb) v = encode709(neutral + saturation * (v - neutral));
        return rgb;
    }
    const float signal = std::max({rgb[0], rgb[1], rgb[2], 0.0f});
    const float peak = std::max(p.peakNits / 100.0f, 1.0f);
    // Extended Reinhard: black stays black, source peak maps to SDR white.
    const float scale = (1.0f + signal / (peak * peak)) / (1.0f + signal);
    for (float& v : rgb) v = encode709(v * scale);
    return rgb;
}

inline void configureSwsColors(SwsContext* sws, const AVFrame* frame)
{
    int matrix = SWS_CS_ITU601;
    if (frame->colorspace == AVCOL_SPC_BT709 ||
        (frame->colorspace == AVCOL_SPC_UNSPECIFIED && (frame->height > 576 || frame->width >= 1280)))
        matrix = SWS_CS_ITU709;
    if (frame->colorspace == AVCOL_SPC_BT2020_NCL || frame->colorspace == AVCOL_SPC_BT2020_CL)
        matrix = SWS_CS_BT2020;
    const bool full = frame->color_range == AVCOL_RANGE_JPEG ||
        frame->format == AV_PIX_FMT_YUVJ420P || frame->format == AV_PIX_FMT_YUVJ422P ||
        frame->format == AV_PIX_FMT_YUVJ444P;
    sws_setColorspaceDetails(sws, sws_getCoefficients(matrix), full,
        sws_getCoefficients(SWS_CS_ITU709), 1, 0, 1 << 16, 1 << 16);
}

// Software fallback/export uses a 16-bit intermediate, retaining HDR precision
// until tone mapping; the GPU performs the same transform before RGBA8 storage.
inline bool convertHdrFrame(const AVFrame* frame, int width, int height,
                            std::uint8_t* destination, int stride,
                            bool ignoreHdr10PlusSceneInfo = false)
{
    if (!frame || !destination || width <= 0 || height <= 0 || !isHdr(frame->color_trc)) return false;
    SwsContext* sws = sws_getContext(frame->width, frame->height,
        static_cast<AVPixelFormat>(frame->format), width, height, AV_PIX_FMT_RGBA64LE,
        SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!sws) return false;
    configureSwsColors(sws, frame);
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(width) * height * 8);
    std::uint8_t* data[4] = {rgba.data(), nullptr, nullptr, nullptr};
    int lines[4] = {width * 8, 0, 0, 0};
    const int rows = sws_scale(sws, frame->data, frame->linesize, 0, frame->height, data, lines);
    sws_freeContext(sws);
    if (rows != height) return false;
    const auto p = hdrParameters(frame, ignoreHdr10PlusSceneInfo);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const auto* pixel = rgba.data() + (static_cast<std::size_t>(y) * width + x) * 8;
            const auto channel = [pixel](int i) { return float(pixel[i*2] | (unsigned(pixel[i*2+1]) << 8)) / 65535.0f; };
            const auto rgb = hdrToSdr({channel(0), channel(1), channel(2)}, p);
            auto* out = destination + y * stride + x * 4;
            for (int i = 0; i < 3; ++i) out[i] = static_cast<std::uint8_t>(std::lround(rgb[i] * 255.0f));
            out[3] = static_cast<std::uint8_t>(std::lround(channel(3) * 255.0f));
        }
    }
    return true;
}

} // namespace jcut::color
