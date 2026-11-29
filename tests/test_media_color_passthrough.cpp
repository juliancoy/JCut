#include "../render_internal.h"
#include "../debug_controls.h"
#include <QScopeGuard>
#include "../source_color_info.h"
#include "../standalone_timeline_renderer.h"
#include <QtTest/QtTest>

#include <QColor>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>

#include "../decoder_context.h"
#include "../decoder_image_io.h"

using namespace editor;

namespace {

constexpr int kWidth = 160;
constexpr int kHeight = 160;
const QColor kReferenceColor(74, 143, 211);

QString ffmpegProgram()
{
    return QStringLiteral("ffmpeg");
}

QProcessEnvironment cleanProcessEnvironment()
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.remove(QStringLiteral("LD_LIBRARY_PATH"));
    return env;
}

bool runFfmpeg(const QStringList& args, QString* errorOut)
{
    QProcess ffmpeg;
    ffmpeg.setProcessEnvironment(cleanProcessEnvironment());
    ffmpeg.start(ffmpegProgram(), args);
    if (!ffmpeg.waitForFinished(30000)) {
        if (errorOut) {
            *errorOut = QStringLiteral("ffmpeg timed out: %1").arg(args.join(QLatin1Char(' ')));
        }
        ffmpeg.kill();
        ffmpeg.waitForFinished();
        return false;
    }
    if (ffmpeg.exitStatus() != QProcess::NormalExit || ffmpeg.exitCode() != 0 || args.isEmpty()) {
        if (errorOut) {
            *errorOut = QString::fromUtf8(ffmpeg.readAllStandardError()).trimmed();
        }
        return false;
    }
    return true;
}

bool commandAvailable(const QString& command)
{
    QProcess process;
    process.setProcessEnvironment(cleanProcessEnvironment());
    process.start(command, QStringList{QStringLiteral("-version")});
    return process.waitForFinished(3000) && process.exitCode() == 0;
}

QString colorSource()
{
    return QStringLiteral("color=c=0x%1%2%3:s=%4x%5:d=1:r=1")
        .arg(kReferenceColor.red(), 2, 16, QLatin1Char('0'))
        .arg(kReferenceColor.green(), 2, 16, QLatin1Char('0'))
        .arg(kReferenceColor.blue(), 2, 16, QLatin1Char('0'))
        .arg(kWidth)
        .arg(kHeight);
}

QColor decodedCenterColor(const QString& path, QString* errorOut)
{
    DecoderContext decoder(path);
    if (!decoder.initialize()) {
        if (errorOut) {
            *errorOut = QStringLiteral("DecoderContext failed to initialize for %1").arg(path);
        }
        return {};
    }

    const FrameHandle frame = decoder.decodeFrame(0);
    if (frame.isNull() || !frame.hasCpuImage()) {
        if (errorOut) {
            *errorOut = QStringLiteral("Decoder returned no CPU image for %1").arg(path);
        }
        return {};
    }

    const QImage image = frame.cpuImage().convertToFormat(QImage::Format_RGBA8888);
    return image.pixelColor(image.width() / 2, image.height() / 2);
}

int maxChannelDelta(const QColor& a, const QColor& b)
{
    return qMax(qAbs(a.red() - b.red()),
                qMax(qAbs(a.green() - b.green()), qAbs(a.blue() - b.blue())));
}

AVDynamicHDRPlus sceneMetadata(int scene)
{
    AVDynamicHDRPlus metadata{};
    metadata.itu_t_t35_country_code = 0xb5;
    metadata.application_version = 1;
    metadata.num_windows = 1;
    metadata.targeted_system_display_maximum_luminance = {100, 1};
    auto& w = metadata.params[0];
    for (auto& channel : w.maxscl) channel = {1, 10}; // 1000 nits
    w.average_maxrgb = {1, 100};
    w.fraction_bright_pixels = {0, 1};
    w.tone_mapping_flag = 1;
    w.knee_point_x = {1, 10};
    w.knee_point_y = {scene == 0 ? 2 : 4, 10};
    w.num_bezier_curve_anchors = 2;
    w.bezier_curve_anchors[0] = {1, 2};
    w.bezier_curve_anchors[1] = {3, 4};
    return metadata;
}

// Add real HEVC registered-user-data SEI, not mock decoded-frame properties.
// Three otherwise identical frames: curve A, curve B, then unusable scene
// statistics (static fallback). FFmpeg retains HEVC scene SEI until
// replaced, so an omitted SEI does not necessarily mean absent frame side data.
bool addSceneMetadata(const QString& path)
{
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly)) return false;
    const QByteArray source = input.readAll();
    input.close();
    QByteArray result;
    int frame = 0;
    for (qsizetype pos = 0; pos < source.size();) {
        const bool start = source.mid(pos, 3) == QByteArray::fromHex("000001");
        if (start && pos + 4 < source.size() && ((quint8(source[pos + 3]) >> 1) & 63) <= 31) {
            if (frame < 3) {
                auto metadata = sceneMetadata(frame);
                if (frame == 2) {
                    // Valid SEI with no usable scene statistics exercises fallback.
                    metadata.params[0].tone_mapping_flag = 0;
                    for (auto& channel : metadata.params[0].maxscl) channel = {0, 1};
                }
                uint8_t* data = nullptr;
                size_t size = 0;
                if (av_dynamic_hdr_plus_to_t35(&metadata, &data, &size) < 0) return false;
                QByteArray payload = QByteArray::fromHex("b5003c000104");
                payload.append(reinterpret_cast<const char*>(data), qsizetype(size));
                av_free(data);
                QByteArray rbsp(1, char(4)); // user_data_registered_itu_t_t35
                int remaining = payload.size();
                while (remaining >= 255) { rbsp.append(char(255)); remaining -= 255; }
                rbsp.append(char(remaining));
                rbsp += payload;
                rbsp.append(char(0x80));
                result += QByteArray::fromHex("0000014e01"); // prefix SEI NAL
                int zeros = 0;
                for (char byte : rbsp) {
                    if (zeros == 2 && quint8(byte) <= 3) { result.append(char(3)); zeros = 0; }
                    result.append(byte);
                    zeros = byte == 0 ? zeros + 1 : 0;
                }
            }
            ++frame;
            result += source.mid(pos, 3);
            pos += 3;
        } else {
            result.append(source[pos++]);
        }
    }
    if (frame != 3 || !input.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    return input.write(result) == result.size();
}

} // namespace

class TestMediaColorPassthrough : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void testGeneratedMediaColorPassthrough_data();
    void testGeneratedMediaColorPassthrough();
    void testTransparentPngPreservesStraightRgb();
    void testImageSequenceBatchPreservesOrder();
    void testHdrReferenceValuesAndMetadata();
    void testHdrDecode_data();
    void testHdrDecode();
    void testGpuHdrMatchesSoftware();
    void testHdr10PlusCurvesAndFallback();
    void testHdr10PlusSceneDecode();
    void testHdr10PlusRealSource();
};

void TestMediaColorPassthrough::testHdr10PlusCurvesAndFallback()
{
    using namespace jcut::color;
    AVFrame* frame = av_frame_alloc();
    QVERIFY(frame);
    const auto cleanup = qScopeGuard([&] { av_frame_free(&frame); });
    frame->color_trc = AVCOL_TRC_SMPTE2084;
    frame->color_primaries = AVCOL_PRI_BT2020;
    auto* metadata = av_dynamic_hdr_plus_create_side_data(frame);
    QVERIFY(metadata);
    *metadata = sceneMetadata(0);
    const auto curve = hdrParameters(frame);
    QCOMPARE(curve.hdr10Plus.mode, 2);
    QCOMPARE(curve.peakNits, 1000.0f);
    // Independent cubic Bernstein reference: at t=.5, B=.59375.
    QVERIFY(std::abs(hdr10PlusCurve(0.55f, curve.hdr10Plus) - 0.675f) < 1e-6f);
    QVERIFY(std::abs(hdr10PlusCurve(0.05f, curve.hdr10Plus) - 0.1f) < 1e-6f);
    QCOMPARE(hdr10PlusCurve(0.0f, curve.hdr10Plus), 0.0f);
    QCOMPARE(hdr10PlusCurve(1.0f, curve.hdr10Plus), 1.0f);
    const auto neutral = hdrToSdr({0.50807842f, 0.50807842f, 0.50807842f}, curve);
    QVERIFY(std::abs(neutral[0] - encode709(0.2f)) < 0.0001f);
    QVERIFY(std::abs(neutral[0] - neutral[1]) < 0.0001f);

    for (int target : {50, 100, 400, 1000}) {
        metadata->targeted_system_display_maximum_luminance = {target, 1};
        const auto adapted = hdrParameters(frame);
        if (target == 400) {
            QVERIFY(std::abs(adapted.hdr10Plus.kneeX - 0.025f) < 1e-6f);
            QVERIFY(std::abs(adapted.hdr10Plus.kneeY - 37.0f / 560.0f) < 1e-6f);
            QVERIFY(std::abs(adapted.hdr10Plus.points[2] - 0.9375f) < 1e-6f);
        }
        float previous = -1.0f;
        for (int i = 0; i <= 1000; ++i) {
            const float v = hdr10PlusCurve(i / 1000.0f, adapted.hdr10Plus);
            QVERIFY(std::isfinite(v) && v >= previous && v >= 0.0f && v <= 1.00001f);
            previous = v;
        }
    }
    *metadata = sceneMetadata(1);
    QVERIFY(hdrToSdr({0.50807842f, 0.50807842f, 0.50807842f}, hdrParameters(frame))[0] > neutral[0] + 0.1f);
    metadata->params[0].tone_mapping_flag = 0;
    QCOMPARE(hdrParameters(frame).hdr10Plus.mode, 1);
    metadata->params[0].maxscl[0] = {3, 10};
    QCOMPARE(hdrParameters(frame).peakNits, 3000.0f);
    auto* light = av_content_light_metadata_create_side_data(frame);
    QVERIFY(light);
    light->MaxCLL = 1500;
    const auto ignored = hdrParameters(frame, true);
    QCOMPARE(ignored.hdr10Plus.mode, 0);
    QCOMPARE(ignored.peakNits, 1500.0f);
    QCOMPARE(ignored.transfer, 1);
    QCOMPARE(ignored.primaries, 1);
    // Ignoring the scene must not mutate metadata used by another clip.
    QCOMPARE(hdrParameters(frame).peakNits, 3000.0f);
    av_frame_remove_side_data(frame, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
    for (auto& v : metadata->params[0].maxscl) v = {0, 1};
    metadata->params[0].num_distribution_maxrgb_percentiles = 1;
    metadata->params[0].distribution_maxrgb[0] = {99, {2, 10}};
    QCOMPARE(hdrParameters(frame).peakNits, 2000.0f);
    *metadata = sceneMetadata(0);
    metadata->params[0].knee_point_x.den = 0;
    QCOMPARE(hdrParameters(frame).hdr10Plus.mode, 0);
    *metadata = sceneMetadata(0);
    metadata->params[0].num_bezier_curve_anchors = 16;
    QCOMPARE(hdrParameters(frame).hdr10Plus.mode, 0);
    *metadata = sceneMetadata(0);
    metadata->num_windows = 2;
    QCOMPARE(hdrParameters(frame).hdr10Plus.mode, 0);
    *metadata = sceneMetadata(0);
    frame->color_trc = AVCOL_TRC_ARIB_STD_B67;
    QCOMPARE(hdrParameters(frame).hdr10Plus.mode, 0);
    frame->color_trc = AVCOL_TRC_SMPTE2084;
    av_frame_remove_side_data(frame, AV_FRAME_DATA_DYNAMIC_HDR_PLUS);
    QCOMPARE(hdrParameters(frame).hdr10Plus.mode, 0);
    auto* malformed = av_frame_new_side_data(frame, AV_FRAME_DATA_DYNAMIC_HDR_PLUS, 1);
    QVERIFY(malformed);
    QCOMPARE(hdrParameters(frame).hdr10Plus.mode, 0);
}

void TestMediaColorPassthrough::testHdr10PlusRealSource()
{
    const QString path = qEnvironmentVariable("JCUT_TEST_HDR10PLUS_SOURCE");
    if (path.isEmpty() || !qEnvironmentVariableIsSet("JCUT_TEST_HDR_GPU"))
        QSKIP("Set JCUT_TEST_HDR10PLUS_SOURCE and JCUT_TEST_HDR_GPU for a real-file render check.");
    const auto previousPreference = debugDecodePreference();
    qputenv("JCUT_ALLOW_HEADLESS_HARDWARE_DECODE", "1");
    setDebugDecodePreference(DecodePreference::HardwareZeroCopy);
    const auto restore = qScopeGuard([&] {
        qunsetenv("JCUT_ALLOW_HEADLESS_HARDWARE_DECODE");
        setDebugDecodePreference(previousPreference);
    });
    DecoderContext cpu(path, nullptr, true);
    QVERIFY(cpu.initialize());
    const auto software = cpu.decodeFrame(300);
    QVERIFY(software.hasCpuImage());
    DecoderContext gpu(path);
    gpu.setPreferHardwareFrames(true);
    QVERIFY(gpu.initialize());
    const auto hardware = gpu.decodeFrame(300);
    QVERIFY(hardware.hasHardwareFrame());
    const auto scene = jcut::color::hdrParameters(hardware.hardwareFrame());
    QCOMPARE(scene.hdr10Plus.mode, 2);
    qInfo() << "HDR10+ real source peak" << scene.peakNits << "adapted knee"
            << scene.hdr10Plus.kneeX << scene.hdr10Plus.kneeY;
    const QSize size = software.size();
    QString error;
    render_detail::OffscreenVulkanRenderer renderer;
    QVERIFY2(renderer.initialize(size, &error), qPrintable(error));
    TimelineClip clip;
    clip.id = "hdr10plus-real";
    clip.filePath = path;
    clip.mediaType = ClipMediaType::Video;
    clip.durationFrames = clip.sourceDurationFrames = 600;
    clip.sourceFps = 30;
    clip.videoEnabled = true;
    clip.audioEnabled = false;
    RenderRequest request;
    request.outputPath = "test://hdr10plus-real";
    request.outputFormat = "preview";
    request.outputSize = size;
    request.outputFps = 30;
    request.clips = {clip};
    QHash<QString, DecoderContext*> decoders;
    const auto cleanup = qScopeGuard([&] { qDeleteAll(decoders); });
    render_detail::OffscreenRenderContext context{request, 300, decoders, nullptr, nullptr, request.clips};
    context.preferHardwareFrames = true;
    context.frameFailureReason = &error;
    qint64 readbackMs = 0;
    context.readbackMs = &readbackMs;
    const QImage output = renderer.renderFrame(context);
    QVERIFY2(!output.isNull(), qPrintable(error));
    // Chroma interpolation differs at edges; compare spatial averages instead.
    const QImage actual = output.scaled(32, 18, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    const QImage expected = software.cpuImage().scaled(32, 18, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    int worst = 0;
    for (int y = 0; y < actual.height(); ++y)
        for (int x = 0; x < actual.width(); ++x)
            worst = std::max(worst, maxChannelDelta(actual.pixelColor(x, y), expected.pixelColor(x, y)));
    QVERIFY2(worst <= 6, qPrintable(QStringLiteral("HDR10+ real-file CPU/GPU delta %1").arg(worst)));
    const QString artifact = qEnvironmentVariable("JCUT_TEST_HDR10PLUS_OUTPUT");
    if (!artifact.isEmpty()) QVERIFY(output.save(artifact));
}

void TestMediaColorPassthrough::testHdr10PlusSceneDecode()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("scenes.hevc"));
    QString error;
    QVERIFY2(runFfmpeg({"-y", "-v", "error", "-f", "lavfi", "-i",
        "nullsrc=s=256x160:r=1:d=3,format=yuv420p10le,geq=lum='if(lt(X,128),509,650)':cb='if(lt(X,128),512,550)':cr='if(lt(X,128),512,490)'",
        "-c:v", "libx265", "-x265-params", "lossless=1:pools=1:log-level=error:keyint=1:aud=1",
        "-color_range", "tv", "-colorspace", "bt2020nc", "-color_primaries", "bt2020",
        "-color_trc", "smpte2084", path}, &error), qPrintable(error));
    QVERIFY(addSceneMetadata(path));
    // Remux to provide timestamps and an index for backward-seek testing.
    const QString indexed = directory.filePath(QStringLiteral("scenes.mp4"));
    QVERIFY2(runFfmpeg({"-y", "-v", "error", "-r", "1", "-i", path, "-c", "copy", indexed}, &error), qPrintable(error));
    QVERIFY(jcut::color::probeSourceColor(indexed.toStdString()).find("HDR10+ sample: curve active") != std::string::npos);
    DecoderContext cpu(indexed, nullptr, true);
    QVERIFY(cpu.initialize());
    std::array<QImage, 3> images;
    for (int i : {0, 1, 2, 0}) {
        const auto decoded = cpu.decodeFrame(i);
        QVERIFY(decoded.hasCpuImage());
        if (i == 0 && !images[0].isNull()) QCOMPARE(decoded.cpuImage(), images[0]);
        images[i] = decoded.cpuImage();
    }
    QVERIFY(images[1].pixelColor(64, 80).red() > images[0].pixelColor(64, 80).red() + 20);
    QVERIFY2(maxChannelDelta(images[2].pixelColor(64, 80), QColor(181, 181, 181)) <= 3,
        qPrintable(QStringLiteral("Scene colors: %1 %2 %3").arg(images[0].pixelColor(64, 80).name())
            .arg(images[1].pixelColor(64, 80).name()).arg(images[2].pixelColor(64, 80).name())));
    jcut::standalone_render::TimelineRenderRequest standaloneRequest;
    standaloneRequest.outputSize = {256, 160};
    standaloneRequest.decoderPolicy.decodePreference = jcut::DecodePreferenceCore::Software;
    jcut::EditorClip standaloneClip;
    standaloneClip.id = 1;
    standaloneClip.trackId = 1;
    standaloneClip.mediaKind = "video";
    standaloneClip.sourcePath = indexed.toStdString();
    standaloneClip.durationFrames = 90;
    standaloneClip.sourceDurationFrames = 3;
    standaloneClip.sourceFps = 1;
    standaloneClip.audioEnabled = false;
    jcut::EditorTrack standaloneTrack;
    standaloneTrack.id = 1;
    standaloneRequest.document.tracks = {standaloneTrack};
    standaloneRequest.document.clips = {standaloneClip};
    jcut::standalone_render::TimelineRenderer standaloneRenderer;
    // Use the same source and paused frame across toggles, then seek backwards.
    // A clip override must not poison the shared decoder's metadata cache.
    for (bool ignore : {false, true, false}) {
        standaloneRequest.document.clips[0].ignoreHdr10PlusSceneInfo = ignore;
        for (int i : {0, 1, 2, 0}) {
            standaloneRequest.timelineFrame = i * 30;
            const auto rendered = standaloneRenderer.renderFrame(standaloneRequest);
            QVERIFY2(rendered.success && !rendered.image.empty(), rendered.message.c_str());
            const QImage output(rendered.image.bytes.data(), rendered.image.size.width,
                rendered.image.size.height, rendered.image.strideBytes, QImage::Format_RGBA8888);
            for (int x : {64, 192}) {
                QVERIFY2(maxChannelDelta(output.pixelColor(x, 80), images[ignore ? 2 : i].pixelColor(x, 80)) <= 4,
                    qPrintable(QStringLiteral("ignore=%1 frame=%2 actual=%3 expected=%4")
                        .arg(ignore).arg(i).arg(output.pixelColor(x, 80).name())
                        .arg(images[ignore ? 2 : i].pixelColor(x, 80).name())));
            }
        }
    }
    if (!qEnvironmentVariableIsSet("JCUT_TEST_HDR_GPU")) return;
    const auto previousPreference = debugDecodePreference();
    qputenv("JCUT_ALLOW_HEADLESS_HARDWARE_DECODE", "1");
    setDebugDecodePreference(DecodePreference::HardwareZeroCopy);
    const auto restore = qScopeGuard([&] {
        qunsetenv("JCUT_ALLOW_HEADLESS_HARDWARE_DECODE");
        setDebugDecodePreference(previousPreference);
    });
    standaloneRequest.preferHardwareFrame = true;
    standaloneRequest.allowCpuFallback = false;
    standaloneRequest.decoderPolicy.decodePreference = jcut::DecodePreferenceCore::HardwareZeroCopy;
    standaloneRequest.decoderPolicy.hardwareDevice = jcut::DecodeHardwareDeviceCore::Cuda;
    for (bool ignore : {false, true, false}) {
        standaloneRequest.document.clips[0].ignoreHdr10PlusSceneInfo = ignore;
        standaloneRequest.timelineFrame = 0;
        const auto rendered = standaloneRenderer.renderFrame(standaloneRequest);
        QVERIFY2(rendered.success && rendered.hardwareFrame, rendered.message.c_str());
        const auto parameters = jcut::color::hdrParameters(rendered.hardwareFrame->hardwareFrame());
        QCOMPARE(parameters.hdr10Plus.mode, ignore ? 0 : 2);
        QCOMPARE(parameters.transfer, 1);
        QCOMPARE(parameters.primaries, 1);
    }
    render_detail::OffscreenVulkanRenderer renderer;
    QVERIFY2(renderer.initialize(QSize(256, 160), &error), qPrintable(error));
    QVERIFY(renderer.supportsCudaExternalMemoryInterop());
    TimelineClip clip;
    clip.id = "hdr10plus-scenes";
    clip.filePath = indexed;
    clip.mediaType = ClipMediaType::Video;
    clip.durationFrames = 90; // Timeline positions always use 30 fps.
    clip.sourceDurationFrames = 3;
    clip.sourceFps = 1;
    clip.videoEnabled = true;
    clip.audioEnabled = false;
    RenderRequest request;
    request.outputPath = "test://hdr10plus-scenes";
    request.outputFormat = "preview";
    request.outputSize = QSize(256, 160);
    request.outputFps = 1;
    request.clips = {clip};
    QHash<QString, DecoderContext*> decoders;
    const auto cleanup = qScopeGuard([&] { qDeleteAll(decoders); });
    DecoderContext hardwareDecoder(indexed);
    hardwareDecoder.setPreferHardwareFrames(true);
    QVERIFY(hardwareDecoder.initialize());
    for (int i : {0, 1, 2, 0}) {
        const auto hardware = hardwareDecoder.decodeFrame(i);
        QVERIFY(hardware.hasHardwareFrame());
        const auto params = jcut::color::hdrParameters(hardware.hardwareFrame());
        QCOMPARE(params.hdr10Plus.mode, i == 2 ? 0 : 2);
        render_detail::OffscreenRenderContext context{request, qreal(i * 30), decoders, nullptr, nullptr, request.clips};
        context.preferHardwareFrames = true;
        context.frameFailureReason = &error;
        qint64 readbackMs = 0;
        context.readbackMs = &readbackMs;
        const QImage output = renderer.renderFrame(context);
        QVERIFY2(!output.isNull(), qPrintable(error));
        for (int x : {64, 192}) {
            QVERIFY2(maxChannelDelta(output.pixelColor(x, 80), images[i].pixelColor(x, 80)) <= 4,
                qPrintable(QStringLiteral("HDR10+ scene %1 x=%2 GPU %3 CPU %4").arg(i).arg(x)
                    .arg(output.pixelColor(x, 80).name()).arg(images[i].pixelColor(x, 80).name())));
        }
    }
}

void TestMediaColorPassthrough::testHdrReferenceValuesAndMetadata()
{
    using namespace jcut::color;
    // Independent ST 2084 reference points: black, 100 nits, 1000 nits.
    QVERIFY(pqToNits(0.0f) < 0.00001f);
    QVERIFY(std::abs(pqToNits(0.50807842f) - 100.0f) < 0.02f);
    QVERIFY(std::abs(pqToNits(0.75182710f) - 1000.0f) < 0.2f);
    QVERIFY(std::abs(hlgToScene(0.5f) - 1.0f / 12.0f) < 0.00001f);
    QVERIFY(std::abs(hlgToScene(1.0f) - 1.0f) < 0.00001f);
    const std::array<float, 3> sdr{0.1f, 0.4f, 0.9f};
    QVERIFY(hdrToSdr(sdr, {}) == sdr);

    AVFrame* frame = av_frame_alloc();
    QVERIFY(frame);
    frame->color_trc = AVCOL_TRC_SMPTE2084;
    frame->color_primaries = AVCOL_PRI_BT2020;
    QCOMPARE(hdrParameters(frame).peakNits, 1000.0f);
    auto* mastering = av_mastering_display_metadata_create_side_data(frame);
    QVERIFY(mastering);
    mastering->has_luminance = 1;
    mastering->max_luminance = {4000, 1};
    QCOMPARE(hdrParameters(frame).peakNits, 4000.0f);
    auto* light = av_content_light_metadata_create_side_data(frame);
    QVERIFY(light);
    light->MaxCLL = 1500;
    QCOMPARE(hdrParameters(frame).peakNits, 1500.0f);
    light->MaxCLL = 0;
    QCOMPARE(hdrParameters(frame).peakNits, 4000.0f);
    mastering->max_luminance = {0, 0};
    QCOMPARE(hdrParameters(frame).peakNits, 1000.0f);
    const auto parameters = hdrParameters(frame);
    float previous = -1.0f;
    for (float value : {0.0f, 0.1f, 0.3f, 0.50807842f, 0.65f, 0.75182710f}) {
        const auto rgb = hdrToSdr({value, value, value}, parameters);
        QVERIFY(std::isfinite(rgb[0]));
        QVERIFY(rgb[0] >= previous);
        QVERIFY(std::abs(rgb[0] - rgb[1]) < 0.0001f);
        QVERIFY(std::abs(rgb[0] - rgb[2]) < 0.0001f);
        previous = rgb[0];
    }
    QVERIFY(previous > 0.999f);
    // Saturated BT.2020 colors must remain finite and inside the SDR gamut.
    for (const auto& color : {std::array<float, 3>{0.7f, 0.0f, 0.0f},
                              std::array<float, 3>{0.0f, 0.7f, 0.0f},
                              std::array<float, 3>{0.0f, 0.0f, 0.7f}}) {
        for (float v : hdrToSdr(color, parameters)) QVERIFY(std::isfinite(v) && v >= 0 && v <= 1);
    }
    av_frame_free(&frame);
}

void TestMediaColorPassthrough::testHdrDecode_data()
{
    QTest::addColumn<QString>("transfer");
    QTest::addColumn<int>("code");
    QTest::addColumn<int>("expected");
    QTest::newRow("pq-black") << QStringLiteral("smpte2084") << 64 << 0;
    QTest::newRow("pq-100-nits") << QStringLiteral("smpte2084") << 509 << 181;
    QTest::newRow("pq-1000-nits") << QStringLiteral("smpte2084") << 723 << 255;
    QTest::newRow("hlg-black") << QStringLiteral("arib-std-b67") << 64 << 0;
    QTest::newRow("hlg-reference-peak") << QStringLiteral("arib-std-b67") << 940 << 255;
}

void TestMediaColorPassthrough::testHdrDecode()
{
    QFETCH(QString, transfer);
    QFETCH(int, code);
    QFETCH(int, expected);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("hdr.mkv"));
    QString error;
    QVERIFY2(runFfmpeg({QStringLiteral("-y"), QStringLiteral("-v"), QStringLiteral("error"),
        QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"),
        QStringLiteral("nullsrc=s=32x32:r=1:d=1,format=yuv420p10le,geq=lum=%1:cb=512:cr=512").arg(code),
        QStringLiteral("-c:v"), QStringLiteral("ffv1"),
        QStringLiteral("-color_range"), QStringLiteral("tv"),
        QStringLiteral("-colorspace"), QStringLiteral("bt2020nc"),
        QStringLiteral("-color_primaries"), QStringLiteral("bt2020"),
        QStringLiteral("-color_trc"), transfer, path}, &error), qPrintable(error));
    const QColor color = decodedCenterColor(path, &error);
    QVERIFY2(color.isValid(), qPrintable(error));
    QVERIFY2(maxChannelDelta(color, QColor(expected, expected, expected)) <= 3,
        qPrintable(QStringLiteral("expected %1, got %2,%3,%4").arg(expected).arg(color.red()).arg(color.green()).arg(color.blue())));
    const std::string description = jcut::color::probeSourceColor(path.toStdString());
    QVERIFY(description.find("Automatic HDR to SDR") != std::string::npos);
    QVERIFY(description.find("bt2020") != std::string::npos);
}

void TestMediaColorPassthrough::testGpuHdrMatchesSoftware()
{
    if (!qEnvironmentVariableIsSet("JCUT_TEST_HDR_GPU"))
        QSKIP("Set JCUT_TEST_HDR_GPU=1 on a CUDA/Vulkan host for HDR render parity.");
    const auto previousPreference = debugDecodePreference();
    qputenv("JCUT_ALLOW_HEADLESS_HARDWARE_DECODE", "1");
    setDebugDecodePreference(DecodePreference::HardwareZeroCopy);
    const auto restore = qScopeGuard([previousPreference] {
        qunsetenv("JCUT_ALLOW_HEADLESS_HARDWARE_DECODE");
        setDebugDecodePreference(previousPreference);
    });
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    for (const QString transfer : {QStringLiteral("smpte2084"), QStringLiteral("arib-std-b67")}) {
        const QString path = directory.filePath(transfer + QStringLiteral(".mp4"));
        QString error;
        QVERIFY2(runFfmpeg({QStringLiteral("-y"), QStringLiteral("-v"), QStringLiteral("error"),
            QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"),
            QStringLiteral("nullsrc=s=256x160:r=1:d=1,format=yuv420p10le,geq=lum='if(lt(X,128),509,650)':cb='if(lt(X,128),512,550)':cr='if(lt(X,128),512,490)'"),
            QStringLiteral("-c:v"), QStringLiteral("libx265"),
            QStringLiteral("-x265-params"), QStringLiteral("lossless=1:pools=1:log-level=error"),
            QStringLiteral("-color_range"), QStringLiteral("tv"),
            QStringLiteral("-colorspace"), QStringLiteral("bt2020nc"),
            QStringLiteral("-color_primaries"), QStringLiteral("bt2020"),
            QStringLiteral("-color_trc"), transfer, path}, &error), qPrintable(error));
        DecoderContext cpu(path, nullptr, true);
        QVERIFY(cpu.initialize());
        const auto cpuFrame = cpu.decodeFrame(0);
        QVERIFY(cpuFrame.hasCpuImage());
        DecoderContext gpu(path);
        gpu.setPreferHardwareFrames(true);
        QVERIFY(gpu.initialize());
        const auto gpuFrame = gpu.decodeFrame(0);
        QVERIFY2(gpuFrame.hasHardwareFrame(), "GPU parity must exercise real hardware frames");
        QCOMPARE(gpuFrame.hardwareFrame()->color_trc,
            transfer == QStringLiteral("smpte2084") ? AVCOL_TRC_SMPTE2084 : AVCOL_TRC_ARIB_STD_B67);

        render_detail::OffscreenVulkanRenderer renderer;
        QVERIFY2(renderer.initialize(QSize(256, 160), &error), qPrintable(error));
        QVERIFY(renderer.supportsCudaExternalMemoryInterop());
        TimelineClip clip;
        clip.id = QStringLiteral("hdr-parity");
        clip.filePath = path;
        clip.mediaType = ClipMediaType::Video;
        clip.durationFrames = 1;
        clip.sourceDurationFrames = 1;
        clip.sourceFps = 1;
        clip.videoEnabled = true;
        clip.audioEnabled = false;
        RenderRequest request;
        request.outputPath = QStringLiteral("test://hdr-parity");
        request.outputFormat = QStringLiteral("preview");
        request.outputSize = QSize(256, 160);
        request.clips = {clip};
        QVector<TimelineClip> clips = request.clips;
        QHash<QString, DecoderContext*> decoders;
        const auto cleanup = qScopeGuard([&] { qDeleteAll(decoders); });
        render_detail::OffscreenRenderContext context{request, 0, decoders, nullptr, nullptr, clips};
        context.preferHardwareFrames = true;
        qint64 readbackMs = 0;
        context.readbackMs = &readbackMs;
        context.frameFailureReason = &error;
        const QImage output = renderer.renderFrame(context);
        QVERIFY2(!output.isNull(), qPrintable(error));
        for (int x : {64, 192}) {
            const QColor actual = output.pixelColor(x, 80);
            const QColor expected = cpuFrame.cpuImage().pixelColor(x, 80);
            QVERIFY2(maxChannelDelta(actual, expected) <= 4,
                qPrintable(QStringLiteral("%1 x=%2 GPU %3,%4,%5 CPU %6,%7,%8")
                    .arg(transfer).arg(x).arg(actual.red()).arg(actual.green()).arg(actual.blue())
                    .arg(expected.red()).arg(expected.green()).arg(expected.blue())));
        }
    }
}

void TestMediaColorPassthrough::initTestCase()
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qunsetenv("JCUT_ALLOW_HEADLESS_HARDWARE_DECODE");
    if (!commandAvailable(ffmpegProgram())) {
        QSKIP("ffmpeg is not available.");
    }
}

void TestMediaColorPassthrough::testGeneratedMediaColorPassthrough_data()
{
    QTest::addColumn<QString>("fileName");
    QTest::addColumn<QStringList>("ffmpegArgs");
    QTest::addColumn<bool>("writeWithQImage");
    QTest::addColumn<int>("tolerance");

    QTest::newRow("png-rgba")
        << QStringLiteral("solid.png")
        << QStringList{}
        << true
        << 1;

    QTest::newRow("jpeg-full-range-still")
        << QStringLiteral("solid.jpg")
        << QStringList{}
        << true
        << 8;

    QTest::newRow("h264-mp4-bt709-limited")
        << QStringLiteral("h264_bt709_limited.mp4")
        << (QStringList{}
            << QStringLiteral("-hide_banner") << QStringLiteral("-loglevel") << QStringLiteral("error")
            << QStringLiteral("-f") << QStringLiteral("lavfi")
            << QStringLiteral("-i") << colorSource()
            << QStringLiteral("-frames:v") << QStringLiteral("1")
            << QStringLiteral("-c:v") << QStringLiteral("libx264")
            << QStringLiteral("-pix_fmt") << QStringLiteral("yuv420p")
            << QStringLiteral("-color_range") << QStringLiteral("tv")
            << QStringLiteral("-colorspace") << QStringLiteral("bt709")
            << QStringLiteral("-color_primaries") << QStringLiteral("bt709")
            << QStringLiteral("-color_trc") << QStringLiteral("bt709")
            << QStringLiteral("-y"))
        << false
        << 12;

    QTest::newRow("hevc-mp4-smpte170m-full-range")
        << QStringLiteral("hevc_smpte170m_full.mp4")
        << (QStringList{}
            << QStringLiteral("-hide_banner") << QStringLiteral("-loglevel") << QStringLiteral("error")
            << QStringLiteral("-f") << QStringLiteral("lavfi")
            << QStringLiteral("-i") << colorSource()
            << QStringLiteral("-frames:v") << QStringLiteral("1")
            << QStringLiteral("-c:v") << QStringLiteral("libx265")
            << QStringLiteral("-pix_fmt") << QStringLiteral("yuvj420p")
            << QStringLiteral("-color_range") << QStringLiteral("pc")
            << QStringLiteral("-colorspace") << QStringLiteral("smpte170m")
            << QStringLiteral("-color_primaries") << QStringLiteral("bt470bg")
            << QStringLiteral("-color_trc") << QStringLiteral("smpte170m")
            << QStringLiteral("-y"))
        << false
        << 16;

    QTest::newRow("vp9-webm-bt709-limited")
        << QStringLiteral("vp9_bt709_limited.webm")
        << (QStringList{}
            << QStringLiteral("-hide_banner") << QStringLiteral("-loglevel") << QStringLiteral("error")
            << QStringLiteral("-f") << QStringLiteral("lavfi")
            << QStringLiteral("-i") << colorSource()
            << QStringLiteral("-frames:v") << QStringLiteral("1")
            << QStringLiteral("-c:v") << QStringLiteral("libvpx-vp9")
            << QStringLiteral("-pix_fmt") << QStringLiteral("yuv420p")
            << QStringLiteral("-color_range") << QStringLiteral("tv")
            << QStringLiteral("-colorspace") << QStringLiteral("bt709")
            << QStringLiteral("-color_primaries") << QStringLiteral("bt709")
            << QStringLiteral("-color_trc") << QStringLiteral("bt709")
            << QStringLiteral("-y"))
        << false
        << 14;

    QTest::newRow("prores-mov-yuv422p10")
        << QStringLiteral("prores_yuv422p10.mov")
        << (QStringList{}
            << QStringLiteral("-hide_banner") << QStringLiteral("-loglevel") << QStringLiteral("error")
            << QStringLiteral("-f") << QStringLiteral("lavfi")
            << QStringLiteral("-i") << colorSource()
            << QStringLiteral("-frames:v") << QStringLiteral("1")
            << QStringLiteral("-c:v") << QStringLiteral("prores_ks")
            << QStringLiteral("-pix_fmt") << QStringLiteral("yuv422p10le")
            << QStringLiteral("-color_range") << QStringLiteral("tv")
            << QStringLiteral("-colorspace") << QStringLiteral("bt709")
            << QStringLiteral("-color_primaries") << QStringLiteral("bt709")
            << QStringLiteral("-color_trc") << QStringLiteral("bt709")
            << QStringLiteral("-y"))
        << false
        << 10;

    QTest::newRow("mpeg4-avi-yuv420")
        << QStringLiteral("mpeg4_yuv420.avi")
        << (QStringList{}
            << QStringLiteral("-hide_banner") << QStringLiteral("-loglevel") << QStringLiteral("error")
            << QStringLiteral("-f") << QStringLiteral("lavfi")
            << QStringLiteral("-i") << colorSource()
            << QStringLiteral("-frames:v") << QStringLiteral("1")
            << QStringLiteral("-c:v") << QStringLiteral("mpeg4")
            << QStringLiteral("-q:v") << QStringLiteral("2")
            << QStringLiteral("-pix_fmt") << QStringLiteral("yuv420p")
            << QStringLiteral("-y"))
        << false
        << 16;
}

void TestMediaColorPassthrough::testGeneratedMediaColorPassthrough()
{
    QFETCH(QString, fileName);
    QFETCH(QStringList, ffmpegArgs);
    QFETCH(bool, writeWithQImage);
    QFETCH(int, tolerance);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(fileName);

    if (writeWithQImage) {
        QImage image(kWidth, kHeight, QImage::Format_RGBA8888);
        image.fill(kReferenceColor);
        QVERIFY2(image.save(path), qPrintable(QStringLiteral("Failed to write %1").arg(path)));
    } else {
        QStringList args = ffmpegArgs;
        args << path;
        QString ffmpegError;
        if (!runFfmpeg(args, &ffmpegError)) {
            QSKIP(qPrintable(QStringLiteral("Could not generate %1: %2").arg(fileName, ffmpegError)));
        }
    }

    QString decodeError;
    const QColor decoded = decodedCenterColor(path, &decodeError);
    QVERIFY2(decoded.isValid(), qPrintable(decodeError));
    const int delta = maxChannelDelta(decoded, kReferenceColor);
    QVERIFY2(delta <= tolerance,
             qPrintable(QStringLiteral("%1 decoded as rgb(%2,%3,%4), expected rgb(%5,%6,%7), max delta %8 > %9")
                            .arg(fileName)
                            .arg(decoded.red())
                            .arg(decoded.green())
                            .arg(decoded.blue())
                            .arg(kReferenceColor.red())
                            .arg(kReferenceColor.green())
                            .arg(kReferenceColor.blue())
                            .arg(delta)
                            .arg(tolerance)));
}

void TestMediaColorPassthrough::testTransparentPngPreservesStraightRgb()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("transparent_color.png"));

    QImage image(2, 1, QImage::Format_RGBA8888);
    image.setPixelColor(0, 0, QColor(240, 80, 32, 0));
    image.setPixelColor(1, 0, QColor(24, 200, 128, 96));
    QVERIFY2(image.save(path), qPrintable(QStringLiteral("Failed to write %1").arg(path)));

    const QImage decoded = loadSingleImageFile(path).convertToFormat(QImage::Format_RGBA8888);
    QVERIFY(!decoded.isNull());
    QCOMPARE(decoded.pixelColor(0, 0), QColor(240, 80, 32, 0));
    QCOMPARE(decoded.pixelColor(1, 0), QColor(24, 200, 128, 96));
}

void TestMediaColorPassthrough::testImageSequenceBatchPreservesOrder()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QVector<QColor> colors = {
        QColor(220, 30, 40),
        QColor(40, 210, 70),
        QColor(50, 80, 230),
        QColor(230, 190, 30),
    };
    QStringList paths;
    for (qsizetype index = 0; index < colors.size(); ++index) {
        const QString path = dir.filePath(QStringLiteral("frame_%1.png").arg(index));
        QImage image(4, 4, QImage::Format_RGBA8888);
        image.fill(colors.at(index));
        QVERIFY2(image.save(path), qPrintable(QStringLiteral("Failed to write %1").arg(path)));
        paths.push_back(path);
    }

    const QVector<int64_t> requestedFrames = {3, 0, 2, 1, 2, -1, 99};
    const QVector<QColor> expectedColors = {
        colors.at(3),
        colors.at(0),
        colors.at(2),
        colors.at(1),
        colors.at(2),
        colors.at(0),
        colors.at(3),
    };
    const QVector<QImage> batch = loadImageSequenceBatch(paths, requestedFrames);

    QCOMPARE(batch.size(), expectedColors.size());
    for (qsizetype index = 0; index < batch.size(); ++index) {
        QVERIFY2(!batch.at(index).isNull(), qPrintable(QStringLiteral("Frame %1 did not load").arg(index)));
        QCOMPARE(batch.at(index).pixelColor(0, 0), expectedColors.at(index));
    }
}

QTEST_MAIN(TestMediaColorPassthrough)
#include "test_media_color_passthrough.moc"
