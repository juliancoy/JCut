#pragma once

#include "video_color_management.h"
#include <chrono>
#include <string>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/pixdesc.h>
}

namespace jcut::color {

inline std::string colorDescription(AVColorTransferCharacteristic transfer,
                                    AVColorPrimaries primaries, AVColorRange range)
{
    const char* primaryName = av_color_primaries_name(primaries);
    const char* transferName = av_color_transfer_name(transfer);
    std::string result = "Source: ";
    result += transfer == AVCOL_TRC_SMPTE2084 ? "HDR (PQ)"
        : transfer == AVCOL_TRC_ARIB_STD_B67 ? "HDR (HLG)"
        : transfer == AVCOL_TRC_UNSPECIFIED ? "unspecified transfer" : transferName ? transferName : "unknown transfer";
    result += "\nPrimaries: ";
    result += primaryName ? primaryName : "unknown primaries";
    result += range == AVCOL_RANGE_JPEG ? "\nRange: full" : range == AVCOL_RANGE_MPEG ? "\nRange: limited" : "\nRange: unspecified";
    if (isHdr(transfer)) {
        result += "\nAutomatic HDR to SDR (Rec.709)\nApplied before grading and export.";

        result += transfer == AVCOL_TRC_SMPTE2084
            ? "\nHDR10+: checked per frame\nFallback: static / 1000 nits"
            : "\nHLG: 1000-nit reference display";
    } else {
        result += "\nColor handling: SDR passthrough (no HDR tone mapping).";
    }
    return result;
}

// Called off the UI thread. A deadline also bounds probing damaged/network files.
inline std::string probeSourceColor(const std::string& path)
{
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    AVFormatContext* format = avformat_alloc_context();
    if (!format) return "Source color metadata unavailable.";
    format->interrupt_callback = {[](void* opaque) -> int {
        return std::chrono::steady_clock::now() >
            *static_cast<std::chrono::steady_clock::time_point*>(opaque);
    }, &deadline};
    std::string result = "Source color metadata unavailable.";
    if (avformat_open_input(&format, path.c_str(), nullptr, nullptr) >= 0 &&
        avformat_find_stream_info(format, nullptr) >= 0) {
        const int index = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        if (index >= 0) {
            const auto* p = format->streams[index]->codecpar;
            result = colorDescription(p->color_trc, p->color_primaries, p->color_range);
            if (p->color_trc == AVCOL_TRC_SMPTE2084) {
                const AVCodec* decoder = avcodec_find_decoder(p->codec_id);
                AVCodecContext* codec = decoder ? avcodec_alloc_context3(decoder) : nullptr;
                AVPacket* packet = av_packet_alloc();
                AVFrame* frame = av_frame_alloc();
                std::string status = "\nHDR10+ sample: unavailable";
                if (codec && packet && frame && avcodec_parameters_to_context(codec, p) >= 0) {
                    codec->thread_count = 1;
                    if (avcodec_open2(codec, decoder, nullptr) >= 0) {
                        for (int count = 0; count < 64 && std::chrono::steady_clock::now() < deadline; ++count) {
                            const int read = av_read_frame(format, packet);
                            if (read >= 0 && packet->stream_index != index) { av_packet_unref(packet); continue; }
                            const int sent = avcodec_send_packet(codec, read >= 0 ? packet : nullptr);
                            av_packet_unref(packet);
                            if (sent < 0) break;
                            if (avcodec_receive_frame(codec, frame) >= 0) {
                                if (frame->color_trc == AVCOL_TRC_UNSPECIFIED) frame->color_trc = p->color_trc;
                                const auto scene = hdr10PlusParameters(frame);
                                status = scene.mode == 2 ? "\nHDR10+ sample: curve active\nTarget: SDR (100 nits)"
                                    : scene.mode == 1 ? "\nHDR10+ sample: scene peak\nNo authored curve"
                                    : av_frame_get_side_data(frame, AV_FRAME_DATA_DYNAMIC_HDR_PLUS)
                                        ? "\nHDR10+ sample: static fallback\nUnsupported/invalid metadata"
                                        : "\nHDR10+ sample: no scene metadata";
                                break;
                            }
                            if (read < 0) break;
                        }
                    }
                }
                result += status;
                av_frame_free(&frame);
                av_packet_free(&packet);
                avcodec_free_context(&codec);
            }
        }
    }
    avformat_close_input(&format);
    return result;
}

} // namespace jcut::color
