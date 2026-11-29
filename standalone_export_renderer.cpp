#include "standalone_export_renderer.h"
#include "gpu_export_pipeline.h"
#include "speech_filter_core.h"
#include "speech_video_crossfade_core.h"

#include "export_timing.h"
#include "ffmpeg_compat.h"
#include "audio_time_stretch_core.h"
#include "standalone_audio_mixer.h"
#include "standalone_timeline_renderer.h"
#include "timeline_fps.h"
#include "master_output_audio_delay.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <memory>
#include <limits>
#include <sstream>
#include <set>
#include <string>
#include <string_view>
#include <system_error>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libavutil/hwcontext.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace {

struct AvFormatOutputContextDeleter {
    void operator()(AVFormatContext* value) const
    {
        if (!value) {
            return;
        }
        if (!(value->oformat->flags & AVFMT_NOFILE) && value->pb) {
            avio_closep(&value->pb);
        }
        avformat_free_context(value);
    }
};

struct AvCodecContextDeleter {
    void operator()(AVCodecContext* value) const
    {
        avcodec_free_context(&value);
    }
};

struct AvFrameDeleter {
    void operator()(AVFrame* value) const
    {
        av_frame_free(&value);
    }
};

struct AvPacketDeleter {
    void operator()(AVPacket* value) const
    {
        av_packet_free(&value);
    }
};

struct SwsContextDeleter {
    void operator()(SwsContext* value) const
    {
        sws_freeContext(value);
    }
};

struct SwrContextDeleter {
    void operator()(SwrContext* value) const
    {
        swr_free(&value);
    }
};

std::string avErrorToString(int errorCode)
{
    char buffer[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(errorCode, buffer, sizeof(buffer));
    return buffer;
}

int timelineLastFrame(const jcut::EditorDocumentCore& document)
{
    int endFrame = 0;
    for (const jcut::EditorClip& clip : document.clips) {
        endFrame = std::max(
            endFrame,
            clip.startFrame + std::max(1, clip.durationFrames) - 1);
    }
    return endFrame;
}

bool documentHasEnabledAudio(const jcut::EditorDocumentCore& document)
{
    return std::any_of(
        document.clips.cbegin(),
        document.clips.cend(),
        [](const jcut::EditorClip& clip) {
            return clip.hasAudio && clip.audioEnabled;
        });
}

std::vector<jcut::EditorExportRange> exportRanges(
    const jcut::EditorDocumentCore& document)
{
    std::vector<jcut::EditorExportRange> ranges =
        document.exportRanges;
    if (ranges.empty()) {
        ranges.push_back({
            document.exportRequest.exportStartFrame,
            document.exportRequest.exportEndFrame,
        });
    }
    const std::int64_t extent =
        std::max<std::int64_t>(0, timelineLastFrame(document));
    for (auto& range : ranges) {
        range.startFrame =
            std::clamp<std::int64_t>(range.startFrame, 0, extent);
        range.endFrame =
            std::clamp<std::int64_t>(range.endFrame, 0, extent);
        if (range.endFrame < range.startFrame) {
            std::swap(range.startFrame, range.endFrame);
        }
    }
    std::stable_sort(
        ranges.begin(),
        ranges.end(),
        [](const auto& left, const auto& right) {
            if (left.startFrame == right.startFrame) {
                return left.endFrame < right.endFrame;
            }
            return left.startFrame < right.startFrame;
        });
    ranges.erase(
        std::unique(
            ranges.begin(),
            ranges.end(),
            [](const auto& left, const auto& right) {
                return left.startFrame == right.startFrame &&
                    left.endFrame == right.endFrame;
            }),
        ranges.end());
    return ranges;
}

std::int64_t totalFramesToRender(
    const jcut::EditorDocumentCore& document,
    const std::vector<jcut::EditorExportRange>& ranges)
{
    std::int64_t result = 0;
    for (const auto& range : ranges) {
        result += jcut::export_timing::outputFrameCountForTimelineRange(
            range.startFrame,
            range.endFrame,
            document.exportRequest.outputFps,
            document.exportRequest.playbackSpeed);
    }
    return std::max<std::int64_t>(1, result);
}

const AVCodec* pickVideoEncoder(const AVOutputFormat* outputFormat,
                                const std::string& requestedFormat)
{
    if (requestedFormat == "mov_mjpeg") {
        return avcodec_find_encoder(AV_CODEC_ID_MJPEG);
    }
    if (requestedFormat == "webm") {
        // Generic codec-ID lookup can select a device-only V4L2/QSV encoder
        // that is registered but unusable on the current host. Prefer the
        // portable encoders required for a dependable WebM export.
        if (const AVCodec* codec = avcodec_find_encoder_by_name("libvpx-vp9")) {
            return codec;
        }
        return avcodec_find_encoder_by_name("libvpx");
    }
    if (requestedFormat == "mp4") {
        if (const AVCodec* codec =
                avcodec_find_encoder_by_name("h264_nvenc")) {
            return codec;
        }
    }
    if (outputFormat && outputFormat->video_codec != AV_CODEC_ID_NONE) {
        if (const AVCodec* codec = avcodec_find_encoder(outputFormat->video_codec)) {
            return codec;
        }
    }
    if (const AVCodec* codec = avcodec_find_encoder_by_name("libx264")) {
        return codec;
    }
    if (const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_H264)) {
        return codec;
    }
    return avcodec_find_encoder(AV_CODEC_ID_MPEG4);
}

const AVCodec* pickAudioEncoder(const std::string& requestedFormat)
{
    if (requestedFormat == "webm") {
        if (const AVCodec* codec = avcodec_find_encoder_by_name("libopus")) {
            return codec;
        }
        if (const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_OPUS)) {
            return codec;
        }
        return avcodec_find_encoder(AV_CODEC_ID_VORBIS);
    }
    return avcodec_find_encoder(AV_CODEC_ID_AAC);
}

struct AudioOutput {
    explicit AudioOutput(int masterOutputAudioDelayMs)
        : masterDelay(
              masterOutputAudioDelayMs,
              jcut::standalone_render::audio::kSampleRate,
              jcut::standalone_render::audio::kChannelCount)
    {
    }

    AVStream* stream = nullptr;
    std::unique_ptr<AVCodecContext, AvCodecContextDeleter> codecContext;
    std::unique_ptr<SwrContext, SwrContextDeleter> resampler;
    std::unique_ptr<AVFrame, AvFrameDeleter> frame;
    std::unique_ptr<AVPacket, AvPacketDeleter> packet;
    std::int64_t nextPts = 0;
    std::vector<float> pendingInterleaved;
    std::size_t pendingFrameOffset = 0;
    jcut::audio::MasterOutputAudioDelay masterDelay;

    void appendRetimed(const float* samples, std::size_t frameCount)
    {
        const std::vector<float> shifted = masterDelay.process(samples, frameCount);
        pendingInterleaved.insert(
            pendingInterleaved.end(), shifted.begin(), shifted.end());
    }

    bool initialize(AVFormatContext* formatContext,
                    const std::string& requestedFormat,
                    std::string* errorOut)
    {
        const AVCodec* codec = pickAudioEncoder(requestedFormat);
        if (!codec) {
            if (errorOut) {
                *errorOut = requestedFormat == "webm"
                    ? "WebM export requires an Opus or Vorbis audio encoder"
                    : "export requires an AAC audio encoder";
            }
            return false;
        }
        stream = avformat_new_stream(formatContext, codec);
        codecContext.reset(avcodec_alloc_context3(codec));
        if (!stream || !codecContext) {
            if (errorOut) {
                *errorOut = "failed to allocate audio output stream";
            }
            return false;
        }
        codecContext->codec_id = codec->id;
        codecContext->codec_type = AVMEDIA_TYPE_AUDIO;
        codecContext->sample_rate =
            jcut::standalone_render::audio::kSampleRate;
        codecContext->time_base = AVRational{
            1, jcut::standalone_render::audio::kSampleRate};
        codecContext->bit_rate = 192'000;
        codecContext->sample_fmt = codec->sample_fmts
            ? codec->sample_fmts[0]
            : AV_SAMPLE_FMT_FLTP;
#if LIBAVUTIL_VERSION_MAJOR >= 57
        av_channel_layout_default(
            &codecContext->ch_layout,
            jcut::standalone_render::audio::kChannelCount);
#else
        codecContext->channels = jcut::standalone_render::audio::kChannelCount;
        codecContext->channel_layout = AV_CH_LAYOUT_STEREO;
#endif
        if (formatContext->oformat->flags & AVFMT_GLOBALHEADER) {
            codecContext->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        }
        const int openResult = avcodec_open2(codecContext.get(), codec, nullptr);
        if (openResult < 0) {
            if (errorOut) {
                *errorOut = "failed to open audio encoder: " +
                    avErrorToString(openResult);
            }
            return false;
        }
        if (avcodec_parameters_from_context(
                stream->codecpar, codecContext.get()) < 0) {
            if (errorOut) {
                *errorOut = "failed to copy audio codec parameters";
            }
            return false;
        }
        stream->time_base = codecContext->time_base;

        resampler.reset(swr_alloc());
        ffmpeg_compat::ChannelLayoutHandle stereoLayout;
        ffmpeg_compat::defaultChannelLayout(
            &stereoLayout, jcut::standalone_render::audio::kChannelCount);
        const bool configured = resampler &&
            ffmpeg_compat::setSwrOutputLayout(
                resampler.get(), &stereoLayout) >= 0 &&
#if LIBAVUTIL_VERSION_MAJOR >= 57
            av_opt_set_chlayout(
                resampler.get(), "in_chlayout", &stereoLayout, 0) >= 0 &&
#else
            av_opt_set_int(resampler.get(), "in_channel_layout",
                           AV_CH_LAYOUT_STEREO, 0) >= 0 &&
#endif
            av_opt_set_int(resampler.get(), "in_sample_rate",
                           jcut::standalone_render::audio::kSampleRate, 0) >= 0 &&
            av_opt_set_int(resampler.get(), "out_sample_rate",
                           codecContext->sample_rate, 0) >= 0 &&
            av_opt_set_sample_fmt(resampler.get(), "in_sample_fmt",
                                  AV_SAMPLE_FMT_FLT, 0) >= 0 &&
            av_opt_set_sample_fmt(resampler.get(), "out_sample_fmt",
                                  codecContext->sample_fmt, 0) >= 0 &&
            swr_init(resampler.get()) >= 0;
        ffmpeg_compat::uninitChannelLayout(&stereoLayout);
        if (!configured) {
            if (errorOut) {
                *errorOut = "failed to configure audio encoder conversion";
            }
            return false;
        }
        frame.reset(av_frame_alloc());
        packet.reset(av_packet_alloc());
        if (!frame || !packet) {
            if (errorOut) {
                *errorOut = "failed to allocate audio encoder buffers";
            }
            return false;
        }
        return true;
    }

    bool drain(AVFormatContext* formatContext, std::string* errorOut)
    {
        for (;;) {
            const int receiveResult =
                avcodec_receive_packet(codecContext.get(), packet.get());
            if (receiveResult == AVERROR(EAGAIN) || receiveResult == AVERROR_EOF) {
                return true;
            }
            if (receiveResult < 0) {
                if (errorOut) {
                    *errorOut = "failed to receive encoded audio packet: " +
                        avErrorToString(receiveResult);
                }
                return false;
            }
            av_packet_rescale_ts(
                packet.get(), codecContext->time_base, stream->time_base);
            packet->stream_index = stream->index;
            const int writeResult =
                av_interleaved_write_frame(formatContext, packet.get());
            av_packet_unref(packet.get());
            if (writeResult < 0) {
                if (errorOut) {
                    *errorOut = "failed to write encoded audio packet: " +
                        avErrorToString(writeResult);
                }
                return false;
            }
        }
    }

    bool submitInterleaved(
        AVFormatContext* formatContext,
        const float* samples,
        int sampleCount,
        std::string* errorOut)
    {
        av_frame_unref(frame.get());
        frame->format = codecContext->sample_fmt;
        frame->sample_rate = codecContext->sample_rate;
        frame->nb_samples = sampleCount;
        if (ffmpeg_compat::copyFrameChannelLayout(
                frame.get(), codecContext.get()) < 0 ||
            av_frame_get_buffer(frame.get(), 0) < 0) {
            if (errorOut) {
                *errorOut =
                    "failed to allocate encoded audio frame";
            }
            return false;
        }
        const std::uint8_t* input[] = {
            reinterpret_cast<const std::uint8_t*>(samples)};
        const int converted = swr_convert(
            resampler.get(),
            frame->data,
            sampleCount,
            input,
            sampleCount);
        if (converted < 0) {
            if (errorOut) {
                *errorOut = "failed to convert mixed audio: " +
                    avErrorToString(converted);
            }
            return false;
        }
        frame->nb_samples = converted;
        frame->pts = nextPts;
        nextPts += converted;
        const int sendResult =
            avcodec_send_frame(codecContext.get(), frame.get());
        if (sendResult < 0 ||
            !drain(formatContext, errorOut)) {
            if (sendResult < 0 && errorOut) {
                *errorOut = "failed to submit mixed audio: " +
                    avErrorToString(sendResult);
            }
            return false;
        }
        return true;
    }

    bool submitCompletePendingFrames(
        AVFormatContext* formatContext,
        bool includeRemainder,
        std::string* errorOut)
    {
        const int preferredFrameSize =
            codecContext->frame_size > 0
            ? codecContext->frame_size
            : 1024;
        constexpr std::size_t channels =
            jcut::standalone_render::audio::kChannelCount;
        for (;;) {
            const std::size_t totalFrames =
                pendingInterleaved.size() / channels;
            const std::size_t available =
                totalFrames - pendingFrameOffset;
            if (available <
                    static_cast<std::size_t>(
                        preferredFrameSize) &&
                !(includeRemainder && available > 0)) {
                break;
            }
            const int frameCount = static_cast<int>(
                std::min<std::size_t>(
                    available, preferredFrameSize));
            if (!submitInterleaved(
                    formatContext,
                    pendingInterleaved.data() +
                        pendingFrameOffset * channels,
                    frameCount,
                    errorOut)) {
                return false;
            }
            pendingFrameOffset += frameCount;
        }
        if (pendingFrameOffset > 0 &&
            (pendingFrameOffset * channels >= 65536 ||
             pendingFrameOffset * channels ==
                 pendingInterleaved.size())) {
            pendingInterleaved.erase(
                pendingInterleaved.begin(),
                pendingInterleaved.begin() +
                    static_cast<std::ptrdiff_t>(
                        pendingFrameOffset * channels));
            pendingFrameOffset = 0;
        }
        return true;
    }

    bool encode(AVFormatContext* formatContext,
                const jcut::EditorDocumentCore& document,
                const jcut::standalone_render::audio::DecodedAudioCache& cache,
                std::int64_t timelineStartSample,
                std::int64_t outputSampleCount,
                double playbackSpeed,
                const std::vector<jcut::EditorExportRange>& speechRanges,
                std::string* errorOut)
    {
        const int preferredFrameSize = codecContext->frame_size > 0
            ? codecContext->frame_size
            : 1024;
        std::vector<float> mixed;
        if (std::abs(playbackSpeed - 1.0) >= 0.0001) {
            const std::int64_t sourceSampleCount =
                static_cast<std::int64_t>(std::llround(
                    static_cast<long double>(outputSampleCount) *
                    playbackSpeed));
            if (sourceSampleCount <= 0 ||
                static_cast<std::uintmax_t>(
                    sourceSampleCount) >
                    std::numeric_limits<
                        std::size_t>::max()) {
                if (errorOut) {
                    *errorOut = "export audio duration is too large";
                }
                return false;
            }
            std::int64_t deliveredSamples = 0;
            const bool stretched =
                jcut::audio::streamTimeStretchPreservePitch(
                static_cast<std::size_t>(sourceSampleCount),
                jcut::standalone_render::audio::kChannelCount,
                jcut::standalone_render::audio::kSampleRate,
                playbackSpeed,
                [&](std::size_t startFrame,
                    std::size_t frameCount,
                    float* output) {
                    if (frameCount >
                        static_cast<std::size_t>(
                            std::numeric_limits<int>::max())) {
                        return false;
                    }
                    jcut::standalone_render::audio::mixAudioChunk(
                        document, cache, output,
                        static_cast<int>(frameCount),
                        timelineStartSample +
                            static_cast<std::int64_t>(
                                startFrame),
                        1.0,
                        &speechRanges);
                    return true;
                },
                [&](const float* samples,
                    std::size_t frameCount) {
                    const std::int64_t accepted =
                        std::min<std::int64_t>(
                            static_cast<std::int64_t>(
                                frameCount),
                            outputSampleCount -
                                deliveredSamples);
                    if (accepted <= 0) {
                        return true;
                    }
                    appendRetimed(
                        samples,
                        static_cast<std::size_t>(accepted));
                    deliveredSamples += accepted;
                    return submitCompletePendingFrames(
                        formatContext, false, errorOut);
                });
            if (!stretched) {
                if (errorOut) {
                    if (errorOut->empty()) {
                        *errorOut =
                            "failed to pitch-preserve export playback speed";
                    }
                }
                return false;
            }
            if (deliveredSamples < outputSampleCount) {
                const std::size_t missing =
                    static_cast<std::size_t>(
                        outputSampleCount -
                        deliveredSamples);
                std::vector<float> silence(
                    missing *
                        jcut::standalone_render::audio::kChannelCount,
                    0.0f);
                appendRetimed(silence.data(), missing);
                if (!submitCompletePendingFrames(
                        formatContext, false, errorOut)) {
                    return false;
                }
            }
            return true;
        }
        for (std::int64_t outputOffset = 0;
             outputOffset < outputSampleCount;) {
            const int sampleCount = static_cast<int>(std::min<std::int64_t>(
                preferredFrameSize, outputSampleCount - outputOffset));
            mixed.resize(static_cast<std::size_t>(sampleCount) *
                jcut::standalone_render::audio::kChannelCount);
            jcut::standalone_render::audio::mixAudioChunk(
                document, cache, mixed.data(), sampleCount,
                timelineStartSample + outputOffset, 1.0, &speechRanges);

            appendRetimed(
                mixed.data(),
                static_cast<std::size_t>(sampleCount));
            if (!submitCompletePendingFrames(
                    formatContext, false, errorOut)) {
                return false;
            }
            outputOffset += sampleCount;
        }
        return true;
    }

    bool finish(
        AVFormatContext* formatContext,
        std::string* errorOut)
    {
        const std::vector<float> delayTail = masterDelay.finish();
        pendingInterleaved.insert(
            pendingInterleaved.end(), delayTail.begin(), delayTail.end());
        if (!submitCompletePendingFrames(
                formatContext, true, errorOut)) {
            return false;
        }
        const int flushResult =
            avcodec_send_frame(codecContext.get(), nullptr);
        if (flushResult < 0) {
            if (errorOut) {
                *errorOut = "failed to flush audio encoder: " +
                    avErrorToString(flushResult);
            }
            return false;
        }
        return drain(formatContext, errorOut);
    }
};

const char* muxerNameForOutputFormat(const std::string& outputFormat)
{
    if (outputFormat == "mp4") {
        return "mp4";
    }
    if (outputFormat == "mov" || outputFormat == "mov_mjpeg") {
        return "mov";
    }
    if (outputFormat == "mkv") {
        return "matroska";
    }
    if (outputFormat == "webm") {
        return "webm";
    }
    return nullptr;
}

AVCodecID imageCodecIdForFormat(const std::string& format)
{
    if (format == "png") {
        return AV_CODEC_ID_PNG;
    }
    if (format == "webp") {
        return AV_CODEC_ID_WEBP;
    }
    return AV_CODEC_ID_MJPEG;
}

AVPixelFormat imagePixelFormatForFormat(const std::string& format)
{
    if (format == "png") {
        return AV_PIX_FMT_RGBA;
    }
    return AV_PIX_FMT_YUV420P;
}

std::string imageExtensionForFormat(const std::string& format)
{
    if (format == "jpg") {
        return "jpeg";
    }
    return format.empty() ? std::string("jpeg") : format;
}

std::filesystem::path sequenceFramePath(const std::filesystem::path& directory,
                                        std::int64_t frameIndex,
                                        const std::string& extension)
{
    std::ostringstream name;
    name << "frame_" << std::setw(8) << std::setfill('0') << frameIndex << "." << extension;
    return directory / name.str();
}

bool flushEncoder(AVCodecContext* codecContext,
                  AVFormatContext* formatContext,
                  AVStream* stream,
                  std::string* errorOut)
{
    const int sendResult = avcodec_send_frame(codecContext, nullptr);
    if (sendResult < 0) {
        if (errorOut) {
            *errorOut = "failed to flush encoder: " + avErrorToString(sendResult);
        }
        return false;
    }

    std::unique_ptr<AVPacket, AvPacketDeleter> packet(av_packet_alloc());
    if (!packet) {
        if (errorOut) {
            *errorOut = "failed to allocate encoder flush packet";
        }
        return false;
    }

    for (;;) {
        const int receiveResult = avcodec_receive_packet(codecContext, packet.get());
        if (receiveResult == AVERROR(EAGAIN) || receiveResult == AVERROR_EOF) {
            return true;
        }
        if (receiveResult < 0) {
            if (errorOut) {
                *errorOut = "failed to receive flush packet: " + avErrorToString(receiveResult);
            }
            return false;
        }
        av_packet_rescale_ts(packet.get(), codecContext->time_base, stream->time_base);
        packet->stream_index = stream->index;
        const int writeResult = av_interleaved_write_frame(formatContext, packet.get());
        av_packet_unref(packet.get());
        if (writeResult < 0) {
            if (errorOut) {
                *errorOut = "failed to write flush packet: " + avErrorToString(writeResult);
            }
            return false;
        }
    }
}

bool encodeImageBufferToFile(const jcut::core::ImageBuffer& image,
                             const std::filesystem::path& outputPath,
                             const std::string& requestedFormat,
                             std::string* errorOut)
{
    const std::string format = imageExtensionForFormat(requestedFormat);
    AVFormatContext* rawFormatContext = nullptr;
    if (avformat_alloc_output_context2(&rawFormatContext, nullptr, nullptr, outputPath.string().c_str()) < 0 ||
        !rawFormatContext) {
        if (errorOut) {
            *errorOut = "failed to create image output context";
        }
        return false;
    }
    std::unique_ptr<AVFormatContext, AvFormatOutputContextDeleter> formatContext(rawFormatContext);

    const AVCodecID codecId = imageCodecIdForFormat(format);
    const AVCodec* codec = avcodec_find_encoder(codecId);
    if (!codec) {
        if (errorOut) {
            *errorOut = "failed to find image encoder";
        }
        return false;
    }

    AVStream* stream = avformat_new_stream(formatContext.get(), codec);
    if (!stream) {
        if (errorOut) {
            *errorOut = "failed to create image stream";
        }
        return false;
    }

    std::unique_ptr<AVCodecContext, AvCodecContextDeleter> codecContext(avcodec_alloc_context3(codec));
    if (!codecContext) {
        if (errorOut) {
            *errorOut = "failed to allocate image encoder context";
        }
        return false;
    }

    codecContext->codec_id = codec->id;
    codecContext->codec_type = AVMEDIA_TYPE_VIDEO;
    codecContext->width = image.size.width;
    codecContext->height = image.size.height;
    codecContext->time_base = AVRational{1, 1};
    codecContext->framerate = AVRational{1, 1};
    codecContext->pix_fmt = imagePixelFormatForFormat(format);
    if (formatContext->oformat->flags & AVFMT_GLOBALHEADER) {
        codecContext->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }
    if (codecContext->pix_fmt == AV_PIX_FMT_YUV420P) {
        codecContext->color_range = AVCOL_RANGE_JPEG;
    }

    const int openResult = avcodec_open2(codecContext.get(), codec, nullptr);
    if (openResult < 0) {
        if (errorOut) {
            *errorOut = "failed to open image encoder: " + avErrorToString(openResult);
        }
        return false;
    }
    if (avcodec_parameters_from_context(stream->codecpar, codecContext.get()) < 0) {
        if (errorOut) {
            *errorOut = "failed to copy image codec parameters";
        }
        return false;
    }
    stream->time_base = codecContext->time_base;

    if (!(formatContext->oformat->flags & AVFMT_NOFILE)) {
        const int ioOpenResult = avio_open(&formatContext->pb, outputPath.string().c_str(), AVIO_FLAG_WRITE);
        if (ioOpenResult < 0) {
            if (errorOut) {
                *errorOut = "failed to open image output file: " + avErrorToString(ioOpenResult);
            }
            return false;
        }
    }
    if (avformat_write_header(formatContext.get(), nullptr) < 0) {
        if (errorOut) {
            *errorOut = "failed to write image header";
        }
        return false;
    }

    std::unique_ptr<AVFrame, AvFrameDeleter> frame(av_frame_alloc());
    if (!frame) {
        if (errorOut) {
            *errorOut = "failed to allocate image frame";
        }
        return false;
    }
    frame->format = codecContext->pix_fmt;
    frame->width = codecContext->width;
    frame->height = codecContext->height;
    if (av_frame_get_buffer(frame.get(), 32) < 0) {
        if (errorOut) {
            *errorOut = "failed to allocate image frame buffer";
        }
        return false;
    }
    if (av_frame_make_writable(frame.get()) < 0) {
        if (errorOut) {
            *errorOut = "failed to make image frame writable";
        }
        return false;
    }

    std::unique_ptr<SwsContext, SwsContextDeleter> scaleContext(
        sws_getContext(image.size.width,
                       image.size.height,
                       AV_PIX_FMT_RGBA,
                       image.size.width,
                       image.size.height,
                       codecContext->pix_fmt,
                       SWS_BILINEAR,
                       nullptr,
                       nullptr,
                       nullptr));
    if (!scaleContext) {
        if (errorOut) {
            *errorOut = "failed to create image conversion context";
        }
        return false;
    }

    std::uint8_t* sourceData[4] = {
        const_cast<std::uint8_t*>(image.bytes.data()),
        nullptr,
        nullptr,
        nullptr};
    int sourceLinesize[4] = {image.strideBytes, 0, 0, 0};
    if (sws_scale(scaleContext.get(),
                  sourceData,
                  sourceLinesize,
                  0,
                  image.size.height,
                  frame->data,
                  frame->linesize) <= 0) {
        if (errorOut) {
            *errorOut = "failed to convert image frame";
        }
        return false;
    }

    frame->pts = 0;
    const int sendResult = avcodec_send_frame(codecContext.get(), frame.get());
    if (sendResult < 0) {
        if (errorOut) {
            *errorOut = "failed to submit image frame: " + avErrorToString(sendResult);
        }
        return false;
    }

    std::unique_ptr<AVPacket, AvPacketDeleter> packet(av_packet_alloc());
    if (!packet) {
        if (errorOut) {
            *errorOut = "failed to allocate image packet";
        }
        return false;
    }
    const int receiveResult = avcodec_receive_packet(codecContext.get(), packet.get());
    if (receiveResult < 0) {
        if (errorOut) {
            *errorOut = "failed to receive image packet: " + avErrorToString(receiveResult);
        }
        return false;
    }
    av_packet_rescale_ts(packet.get(), codecContext->time_base, stream->time_base);
    packet->stream_index = stream->index;
    const int writeResult = av_interleaved_write_frame(formatContext.get(), packet.get());
    av_packet_unref(packet.get());
    if (writeResult < 0) {
        if (errorOut) {
            *errorOut = "failed to write image packet: " + avErrorToString(writeResult);
        }
        return false;
    }
    if (av_write_trailer(formatContext.get()) < 0) {
        if (errorOut) {
            *errorOut = "failed to finalize image file";
        }
        return false;
    }
    return true;
}

} // namespace

namespace jcut::standalone_render {

render::RenderResultCore exportTimelineToFile(const ExportRenderRequest& inputRequest,
                                              const ExportProgressCallback& progressCallback)
{
    render::RenderResultCore result;
    result.requestedRenderBackend = inputRequest.forceCpu ? "standalone_cpu" : "vulkan_cuda";
    result.effectiveRenderBackend = "standalone_cpu";
    auto request = inputRequest;
    resolveSpeechFilter(request.document, request.rootDirectory);
    if (request.document.speechFilterEnabled) {
        if (request.document.speechFilterRanges.empty()) {
            result.message = request.document.speechFilterStatus;
            return result;
        }
        request.document.exportRanges = request.document.speechFilterRanges;
    }

    const render::RenderRequestCore& exportRequest = request.document.exportRequest;
    if (!exportRequest.outputSize.valid()) {
        result.message = "invalid output size";
        return result;
    }
    if (exportRequest.outputPath.empty()) {
        result.message = "no output path selected";
        return result;
    }
    const std::filesystem::path outputPath(exportRequest.outputPath);
    std::error_code filesystemError;
    if (!outputPath.parent_path().empty()) {
        std::filesystem::create_directories(outputPath.parent_path(), filesystemError);
        if (filesystemError) {
            result.message = "failed to create output directory";
            return result;
        }
    }

    std::filesystem::path namedOutputDir;
    const bool imageSequenceRequested =
        exportRequest.outputMode != render::RenderOutputMode::EncodedFile &&
        !exportRequest.imageSequenceFormat.empty();
    if (imageSequenceRequested && !outputPath.stem().empty()) {
        namedOutputDir = outputPath.parent_path() / outputPath.stem();
        std::filesystem::create_directories(namedOutputDir, filesystemError);
        if (filesystemError) {
            result.message = "failed to create named output directory";
            return result;
        }
    }

    const bool writeImageSequence =
        imageSequenceRequested &&
        !namedOutputDir.empty();
    const bool writeEncodedVideo =
        exportRequest.outputMode != render::RenderOutputMode::ImageSequence;
    const std::vector<jcut::EditorExportRange> ranges =
        exportRanges(request.document);

    TimelineRenderer renderer;
    TimelineRenderer transitionRenderer;
    TimelineRenderResult transitionResult;
    std::unique_ptr<GpuExportPipeline> gpu;
    std::string gpuReason;
    if (request.requireGpu && request.forceCpu) {
        result.message = "requireGpu and forceCpu are mutually exclusive";
        return result;
    }
    if (!request.forceCpu && writeEncodedVideo && !writeImageSequence &&
        (exportRequest.outputFormat == "mp4" || exportRequest.outputFormat == "mkv") &&
        !ranges.empty()) {
        TimelineRenderRequest probe;
        probe.document = request.document;
        probe.outputSize = exportRequest.outputSize;
        probe.timelineFrame = ranges.front().startFrame;
        probe.rootDirectory = request.rootDirectory;
        probe.decoderPolicy = request.decoderPolicy;
        probe.preferHardwareFrame = true;
        probe.allowCpuFallback = false;
        probe.requireGpuComposition = true;
        probe.applyMasterOutputSubtitleOffset = true;
        // Check clip-boundary changes before opening the destination. Auto
        // mode can then select the CPU path for unsupported mixed scenes;
        // strict GPU mode fails before creating a partial output.
        std::set<std::int64_t> probeFrames{ranges.front().startFrame};
        for (const auto& clip : request.document.clips) {
            for (const auto boundary : {std::int64_t(clip.startFrame),
                    std::int64_t(clip.startFrame) + clip.durationFrames}) {
                for (const auto& range : ranges) {
                    if (boundary <= range.endFrame) {
                        probeFrames.insert(std::max(boundary, range.startFrame));
                        break;
                    }
                }
            }
        }
        bool supported = true;
        for (auto at : probeFrames) {
            probe.timelineFrame = at;
            auto first = renderer.renderFrame(probe);
            if (!first.success || !first.hardwareFrame) {
                gpuReason = first.message;
                supported = false;
                break;
            }
        }
        if (supported) {
            gpu = std::make_unique<GpuExportPipeline>();
            if (!gpu->initialize(exportRequest.outputSize, &gpuReason)) gpu.reset();
        }
    } else if (!request.forceCpu) {
        gpuReason = "GPU export currently requires an MP4/MKV encoded video with an active hardware video layer";
    }
    if (!gpu && request.requireGpu) {
        result.message = "GPU export unavailable: " + gpuReason;
        return result;
    }
    result.exportPathFallbackReason = gpu ? "" : gpuReason;
    result.effectiveRenderBackend = gpu ? "vulkan_cuda" : "standalone_cpu";
    result.exportPipeline = gpu ? "cuda_decode_vulkan_grade_compose_nv12_cuda_nvenc" : "cpu_rgba";
    result.gpuTransferLabel = gpu ? "Vulkan external memory to CUDA (device-to-device)" : "";
    result.encoderHardwareFrames = bool(gpu);
    result.cudaExternalTransfer = bool(gpu);
    result.cudaExternalMemorySupported = bool(gpu);

    const double outputFps = jcut::export_timing::normalizedOutputFps(exportRequest.outputFps);
    const AVRational frameRate = av_d2q(outputFps, 1001000);

    std::unique_ptr<AVFormatContext, AvFormatOutputContextDeleter> formatContext;
    const AVCodec* codec = nullptr;
    AVStream* stream = nullptr;
    std::unique_ptr<AVCodecContext, AvCodecContextDeleter> codecContext;
    std::unique_ptr<AVFrame, AvFrameDeleter> frame;
    std::unique_ptr<AVPacket, AvPacketDeleter> packet;
    std::unique_ptr<SwsContext, SwsContextDeleter> scaleContext;
    audio::DecodedAudioCache decodedAudio;
    std::unique_ptr<AudioOutput> audioOutput;
    bool hardwareVideoEncoder = false;

    if (writeEncodedVideo && documentHasEnabledAudio(request.document)) {
        std::string audioDecodeError;
        if (!audio::decodeDocumentAudio(
                request.document, request.rootDirectory,
                &decodedAudio, &audioDecodeError,
                &ranges)) {
            result.message = audioDecodeError.empty()
                ? "failed to decode export audio"
                : audioDecodeError;
            return result;
        }
    }

    if (writeEncodedVideo) {
        AVFormatContext* rawFormatContext = nullptr;
        const char* muxerName = muxerNameForOutputFormat(
            exportRequest.outputFormat);
        if (avformat_alloc_output_context2(&rawFormatContext,
                                           nullptr,
                                           muxerName,
                                           exportRequest.outputPath.c_str()) < 0 ||
            !rawFormatContext) {
            result.message = "failed to create output format context";
            return result;
        }
        formatContext.reset(rawFormatContext);

        codec = pickVideoEncoder(formatContext->oformat, exportRequest.outputFormat);
        if (!codec) {
            result.message = exportRequest.outputFormat == "webm"
                ? "WebM export requires a libvpx VP8/VP9 encoder"
                : "failed to find a video encoder";
            return result;
        }
        stream = avformat_new_stream(formatContext.get(), codec);
        if (!stream) {
            result.message = "failed to create output stream";
            return result;
        }

        const auto openVideoEncoder =
            [&](const AVCodec* selected) {
                codecContext.reset(
                    avcodec_alloc_context3(selected));
                if (!codecContext) {
                    return AVERROR(ENOMEM);
                }
                hardwareVideoEncoder =
                    selected->name &&
                    std::string_view(selected->name).find(
                        "_nvenc") != std::string_view::npos;
                codecContext->codec_id = selected->id;
                codecContext->codec_type = AVMEDIA_TYPE_VIDEO;
                codecContext->pix_fmt =
                    selected->id == AV_CODEC_ID_MJPEG
                    ? AV_PIX_FMT_YUVJ420P
                    : AV_PIX_FMT_YUV420P;
                if (gpu) {
                    if (!hardwareVideoEncoder) return AVERROR(ENOSYS);
                    codecContext->pix_fmt = AV_PIX_FMT_CUDA;
                    codecContext->hw_frames_ctx = av_buffer_ref(gpu->framesContext());
                    if (!codecContext->hw_frames_ctx) return AVERROR(ENOMEM);
                    codecContext->color_range = AVCOL_RANGE_MPEG;
                    codecContext->colorspace = AVCOL_SPC_BT709;
                    codecContext->color_primaries = AVCOL_PRI_BT709;
                    codecContext->color_trc = AVCOL_TRC_BT709;
                }
                codecContext->width =
                    exportRequest.outputSize.width;
                codecContext->height =
                    exportRequest.outputSize.height;
                codecContext->time_base =
                    av_inv_q(frameRate);
                codecContext->framerate = frameRate;
                codecContext->gop_size = std::max(
                    1,
                    static_cast<int>(
                        std::lround(outputFps)));
                codecContext->max_b_frames = 0;
                codecContext->bit_rate =
                    selected->id == AV_CODEC_ID_MJPEG
                    ? 40'000'000
                    : 8'000'000;
                if (selected->id == AV_CODEC_ID_MJPEG) {
                    codecContext->color_range =
                        AVCOL_RANGE_JPEG;
                }
                if (formatContext->oformat->flags &
                    AVFMT_GLOBALHEADER) {
                    codecContext->flags |=
                        AV_CODEC_FLAG_GLOBAL_HEADER;
                }
                if (hardwareVideoEncoder) {
                    av_opt_set(
                        codecContext->priv_data,
                        "preset", "p4", 0);
                } else if (
                    selected->id == AV_CODEC_ID_H264 ||
                    selected->id == AV_CODEC_ID_MPEG4) {
                    av_opt_set(
                        codecContext->priv_data,
                        "preset", "veryfast", 0);
                }
                return avcodec_open2(
                    codecContext.get(), selected, nullptr);
            };

        int openResult = openVideoEncoder(codec);
        if (openResult < 0 && hardwareVideoEncoder && !gpu) {
            const AVCodec* softwareCodec =
                avcodec_find_encoder_by_name("libx264");
            if (!softwareCodec) {
                softwareCodec =
                    avcodec_find_encoder(AV_CODEC_ID_H264);
            }
            if (softwareCodec && softwareCodec->name &&
                std::string_view(softwareCodec->name).find(
                    "_nvenc") != std::string_view::npos) {
                softwareCodec =
                    avcodec_find_encoder(
                        AV_CODEC_ID_MPEG4);
            }
            if (softwareCodec) {
                codec = softwareCodec;
                openResult = openVideoEncoder(codec);
            }
        }
        if (openResult < 0) {
            result.message =
                "failed to open encoder: " +
                avErrorToString(openResult);
            return result;
        }
        if (avcodec_parameters_from_context(stream->codecpar, codecContext.get()) < 0) {
            result.message = "failed to copy codec parameters";
            return result;
        }
        stream->time_base = codecContext->time_base;

        if (!decodedAudio.empty()) {
            audioOutput = std::make_unique<AudioOutput>(
                exportRequest.masterOutputAudioDelayMs);
            std::string audioError;
            if (!audioOutput->initialize(
                    formatContext.get(), exportRequest.outputFormat,
                    &audioError)) {
                result.message = audioError;
                return result;
            }
        }

        if (!(formatContext->oformat->flags & AVFMT_NOFILE)) {
            const int ioOpenResult =
                avio_open(&formatContext->pb, exportRequest.outputPath.c_str(), AVIO_FLAG_WRITE);
            if (ioOpenResult < 0) {
                result.message = "failed to open output file: " + avErrorToString(ioOpenResult);
                return result;
            }
        }
        if (avformat_write_header(formatContext.get(), nullptr) < 0) {
            result.message = "failed to write output header";
            return result;
        }

        frame.reset(av_frame_alloc());
        if (!frame) {
            result.message = "failed to allocate video frame";
            return result;
        }
        frame->format = codecContext->pix_fmt;
        frame->width = codecContext->width;
        frame->height = codecContext->height;
        if (!gpu && av_frame_get_buffer(frame.get(), 32) < 0) {
            result.message = "failed to allocate video frame buffer";
            return result;
        }

        packet.reset(av_packet_alloc());
        if (!packet) {
            result.message = "failed to allocate packet";
            return result;
        }

        if (!gpu) scaleContext.reset(
            sws_getContext(exportRequest.outputSize.width,
                           exportRequest.outputSize.height,
                           AV_PIX_FMT_RGBA,
                           exportRequest.outputSize.width,
                           exportRequest.outputSize.height,
                           codecContext->pix_fmt,
                           SWS_BILINEAR,
                           nullptr,
                           nullptr,
                           nullptr));
        if (!gpu && !scaleContext) {
            result.message = "failed to create color conversion context";
            return result;
        }
    }

    core::ImageBuffer transitionImage;
    std::int64_t transitionImageFrame = -1;
    const std::int64_t requestedTotalFrames =
        totalFramesToRender(request.document, ranges);
    const std::int64_t totalFrames = request.outputFrameLimit > 0
        ? std::min(requestedTotalFrames, request.outputFrameLimit)
        : requestedTotalFrames;
    const double playbackSpeed =
        jcut::export_timing::normalizedPlaybackSpeed(exportRequest.playbackSpeed);
    const auto startTime = std::chrono::steady_clock::now();
    std::int64_t framesRendered = 0;
    std::vector<std::pair<jcut::EditorExportRange, std::int64_t>>
        renderedSegments;

    TimelineRenderRequest frameRequest;
    frameRequest.document = request.document;
    frameRequest.outputSize = exportRequest.outputSize;
    frameRequest.rootDirectory = request.rootDirectory;
    frameRequest.decoderPolicy = request.decoderPolicy;
    frameRequest.applyMasterOutputSubtitleOffset = true;
    frameRequest.preferHardwareFrame = bool(gpu);
    frameRequest.allowCpuFallback = !gpu;
    frameRequest.requireGpuComposition = bool(gpu);

    for (std::size_t segmentIndex = 0;
         segmentIndex < ranges.size() &&
         framesRendered < totalFrames;
         ++segmentIndex) {
        const jcut::EditorExportRange& range = ranges[segmentIndex];
        const std::int64_t naturalSegmentFrames =
            jcut::export_timing::outputFrameCountForTimelineRange(
                range.startFrame,
                range.endFrame,
                outputFps,
                playbackSpeed);
        const std::int64_t segmentFrames = std::min(
            naturalSegmentFrames,
            totalFrames - framesRendered);
        renderedSegments.push_back({range, segmentFrames});
        for (std::int64_t segmentFrame = 0;
             segmentFrame < segmentFrames;
             ++segmentFrame) {
            const std::int64_t outputFrame = framesRendered;
            const jcut::export_timing::ExportFrameTiming exportFrameTiming =
                jcut::export_timing::frameTimingForOutputFrame(
                    segmentFrame,
                    range.startFrame,
                    range.endFrame,
                    outputFps,
                    playbackSpeed);
            const double clampedFramePosition =
                exportFrameTiming.timelineFramePosition;
            frameRequest.timelineFrame = clampedFramePosition;
            const auto renderStart = std::chrono::steady_clock::now();
            TimelineRenderResult frameResult = renderer.renderFrame(frameRequest);
            result.renderDecodeStageMs += std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - renderStart).count();
            if (!frameResult.success || (gpu ? !frameResult.hardwareFrame : frameResult.image.empty())) {
                result.message = frameResult.message.empty()
                    ? "failed to render export frame"
                    : frameResult.message;
                return result;
            }

            float gpuTransitionOpacity = 0;
            if (request.document.speechFilterEnabled &&
                request.document.speechFilterFrameTransitionMode == "crossfade") {
                const auto fade = speechVideoCrossfade(clampedFramePosition, ranges,
                    request.document.speechFilterFrameCrossfadeFrames);
                if (fade.active && fade.opacity > 0) {
                    if (transitionImageFrame != fade.secondaryFrame) {
                        frameRequest.timelineFrame = fade.secondaryFrame;
                        auto secondary = transitionRenderer.renderFrame(frameRequest);
                        if (!secondary.success || (gpu ? !secondary.hardwareFrame : secondary.image.empty())) {
                            result.message = "video crossfade render failed: " + secondary.message;
                            return result;
                        }
                        if (gpu) transitionResult = std::move(secondary);
                        else transitionImage = std::move(secondary.image);
                        transitionImageFrame = fade.secondaryFrame;
                    }
                    gpuTransitionOpacity = fade.opacity;
                    auto& image = frameResult.image;
                    for (int y = 0; y < image.size.height; ++y)
                        for (int x = 0; x < image.size.width * 4; ++x) {
                            auto& dst = image.bytes[y*image.strideBytes+x];
                            const auto src = transitionImage.bytes[y*transitionImage.strideBytes+x];
                            dst = static_cast<std::uint8_t>(std::lround(dst*(1.f-fade.opacity)+src*fade.opacity));
                        }
                }
            }

            if (writeImageSequence) {
                const std::string extension =
                    imageExtensionForFormat(
                        exportRequest.imageSequenceFormat);
                const std::filesystem::path imagePath =
                    sequenceFramePath(
                        namedOutputDir,
                        request.imageSequenceFrameNumberOffset +
                            outputFrame,
                        extension);
                std::string imageError;
                if (!encodeImageBufferToFile(
                        frameResult.image,
                        imagePath,
                        exportRequest.imageSequenceFormat,
                        &imageError)) {
                    result.message = imageError.empty()
                        ? "failed to write image-sequence frame"
                        : imageError;
                    return result;
                }
            }

            if (writeEncodedVideo) {
                const auto compositeStart = std::chrono::steady_clock::now();
                if (gpu) {
                    std::string gpuError;
                    if (!gpu->render(frameResult,
                            gpuTransitionOpacity > 0 ? &transitionResult : nullptr,
                            gpuTransitionOpacity, frame.get(), &gpuError)) {
                        result.message = "GPU export frame failed: " + gpuError;
                        return result;
                    }
                } else {
                if (av_frame_make_writable(frame.get()) < 0) {
                    result.message =
                        "failed to make output frame writable";
                    return result;
                }

                std::uint8_t* sourceData[4] = {
                    const_cast<std::uint8_t*>(
                        frameResult.image.bytes.data()),
                    nullptr,
                    nullptr,
                    nullptr};
                int sourceLinesize[4] = {
                    frameResult.image.strideBytes, 0, 0, 0};
                if (sws_scale(
                        scaleContext.get(),
                        sourceData,
                        sourceLinesize,
                        0,
                        exportRequest.outputSize.height,
                        frame->data,
                        frame->linesize) <= 0) {
                    result.message =
                        "failed to convert export frame";
                    return result;
                }

                }
                result.renderCompositeStageMs += std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - compositeStart).count();
                frame->pts = outputFrame;
                const auto encodeStart = std::chrono::steady_clock::now();
                const int sendFrameResult =
                    avcodec_send_frame(
                        codecContext.get(), frame.get());
                if (sendFrameResult < 0) {
                    result.message =
                        "failed to submit frame to encoder: " +
                        avErrorToString(sendFrameResult);
                    return result;
                }

                while (true) {
                    const int receivePacketResult =
                        avcodec_receive_packet(
                            codecContext.get(), packet.get());
                    if (receivePacketResult == AVERROR(EAGAIN) ||
                        receivePacketResult == AVERROR_EOF) {
                        break;
                    }
                    if (receivePacketResult < 0) {
                        result.message =
                            "failed to receive encoded packet: " +
                            avErrorToString(receivePacketResult);
                        return result;
                    }
                    av_packet_rescale_ts(
                        packet.get(),
                        codecContext->time_base,
                        stream->time_base);
                    packet->stream_index = stream->index;
                    const int writeResult =
                        av_interleaved_write_frame(
                            formatContext.get(), packet.get());
                    av_packet_unref(packet.get());
                    if (writeResult < 0) {
                        result.message =
                            "failed to write encoded packet: " +
                            avErrorToString(writeResult);
                        return result;
                    }
                }
                result.encodeStageMs += std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - encodeStart).count();
            }

            ++framesRendered;
            result.framesRendered = framesRendered;
            if (progressCallback) {
                const auto now =
                    std::chrono::steady_clock::now();
                const auto elapsedMs =
                    std::chrono::duration_cast<
                        std::chrono::milliseconds>(
                            now - startTime).count();
                render::RenderProgressCore progress;
                progress.framesCompleted = framesRendered;
                progress.totalFrames = totalFrames;
                progress.segmentIndex =
                    static_cast<int>(segmentIndex) + 1;
                progress.segmentCount =
                    static_cast<int>(ranges.size());
                progress.timelineFrame =
                    static_cast<std::int64_t>(
                        std::floor(clampedFramePosition));
                progress.segmentStartFrame =
                    range.startFrame;
                progress.segmentEndFrame =
                    range.endFrame;
                progress.usingGpu = bool(gpu);
                progress.exportPipeline = result.exportPipeline;
                progress.gpuTransferLabel = result.gpuTransferLabel;
                progress.encoderHardwareFrames = bool(gpu);
                progress.cudaExternalTransfer = bool(gpu);
                progress.exportPathFallbackReason = result.exportPathFallbackReason;
                progress.renderDecodeStageMs = result.renderDecodeStageMs;
                progress.renderCompositeStageMs = result.renderCompositeStageMs;
                progress.encodeStageMs = result.encodeStageMs;
                progress.usingHardwareEncode =
                    hardwareVideoEncoder;
                progress.encoderLabel =
                    writeEncodedVideo && codec && codec->name
                    ? codec->name
                    : "image_sequence";
                progress.elapsedMs = elapsedMs;
                progress.estimatedRemainingMs =
                    progress.framesCompleted > 0
                    ? (elapsedMs *
                       (totalFrames -
                        progress.framesCompleted)) /
                        progress.framesCompleted
                    : -1;
                progress.previewFrame = frameResult.image;
                if (!progressCallback(progress)) {
                    result.cancelled = true;
                    result.message = "export cancelled";
                    return result;
                }
            }
        }
    }

    if (writeEncodedVideo) {
        std::string flushError;
        if (!flushEncoder(codecContext.get(), formatContext.get(), stream, &flushError)) {
            result.message = flushError;
            return result;
        }
        if (audioOutput) {
            std::string audioError;
            for (const auto& [range, segmentFrames] :
                 renderedSegments) {
                const std::int64_t outputSampleCount =
                    static_cast<std::int64_t>(std::llround(
                        static_cast<long double>(
                            segmentFrames) *
                        audio::kSampleRate / outputFps));
                const std::int64_t timelineStartSample =
                    range.startFrame *
                    audio::kSamplesPerTimelineFrame;
                if (!audioOutput->encode(
                        formatContext.get(),
                        request.document,
                        decodedAudio,
                        timelineStartSample,
                        outputSampleCount,
                        playbackSpeed,
                        ranges,
                        &audioError)) {
                    result.message = audioError;
                    return result;
                }
            }
            if (!audioOutput->finish(
                    formatContext.get(), &audioError)) {
                result.message = audioError;
                return result;
            }
        }
        if (av_write_trailer(formatContext.get()) < 0) {
            result.message = "failed to finalize output file";
            return result;
        }
    }

    const auto finishedTime = std::chrono::steady_clock::now();
    result.success = true;
    result.usedGpu = bool(gpu);
    result.usedHardwareEncode = hardwareVideoEncoder;
    result.encoderLabel = writeEncodedVideo && codec && codec->name ? codec->name : "image_sequence";
    result.elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(finishedTime - startTime).count();
    result.message = writeEncodedVideo && writeImageSequence
        ? "export and image-sequence completed"
        : (writeEncodedVideo ? "export completed" : "image-sequence export completed");
    result.namedOutputDir = namedOutputDir.string();
    return result;
}

} // namespace jcut::standalone_render
