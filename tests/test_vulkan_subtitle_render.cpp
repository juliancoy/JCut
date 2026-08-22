#include <QtTest/QtTest>

#include <QFile>
#include <QCryptographicHash>
#include <QGuiApplication>
#include <QHash>
#include <QQueue>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDir>
#include <QTemporaryDir>

#include <cmath>

#include "../editor_shared.h"
#include "../render_internal.h"
#include "../vulkan_text_renderer.h"
#include "mask_sidecar_test_utils.h"

extern "C" {
#include <libavutil/pixfmt.h>
}

namespace {

bool writeTranscript(const QString& path)
{
    QJsonArray words;
    QJsonObject w1;
    w1[QStringLiteral("word")] = QStringLiteral("VISIBLE");
    w1[QStringLiteral("start")] = 0.0;
    w1[QStringLiteral("end")] = 0.5;
    w1[QStringLiteral("speaker")] = QStringLiteral("S1");
    words.push_back(w1);

    QJsonObject w2;
    w2[QStringLiteral("word")] = QStringLiteral("TEXT");
    w2[QStringLiteral("start")] = 0.5;
    w2[QStringLiteral("end")] = 1.0;
    w2[QStringLiteral("speaker")] = QStringLiteral("S1");
    words.push_back(w2);

    QJsonObject segment;
    segment[QStringLiteral("speaker")] = QStringLiteral("S1");
    segment[QStringLiteral("start")] = 0.0;
    segment[QStringLiteral("end")] = 1.0;
    segment[QStringLiteral("text")] = QStringLiteral("VISIBLE TEXT");
    segment[QStringLiteral("words")] = words;

    QJsonObject root;
    root[QStringLiteral("segments")] = QJsonArray{segment};

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Compact);
    return file.write(payload) == payload.size();
}

TimelineClip makeTranscriptClip(const QString& clipPath, const QSize& outputSize)
{
    TimelineClip clip;
    clip.id = QStringLiteral("vulkan-subtitle-clip");
    clip.label = QStringLiteral("Vulkan subtitle clip");
    clip.filePath = clipPath;
    clip.mediaType = ClipMediaType::Title;
    clip.hasAudio = true;
    clip.videoEnabled = true;
    clip.audioEnabled = true;
    clip.startFrame = 0;
    clip.durationFrames = 60;
    clip.sourceInFrame = 0;
    clip.sourceDurationFrames = 60;
    clip.sourceFps = 30.0;
    clip.trackIndex = 0;
    clip.transcriptOverlay.enabled = true;
    clip.transcriptOverlay.showBackground = true;
    clip.transcriptOverlay.backgroundOpacity = 0.62;
    clip.transcriptOverlay.backgroundCornerRadius = 22.0;
    clip.transcriptOverlay.showSpeakerTitle = false;
    clip.transcriptOverlay.autoScroll = true;
    clip.transcriptOverlay.useManualPlacement = true;
    clip.transcriptOverlay.placement.translationX = 0.0;
    clip.transcriptOverlay.placement.translationY = 0.0;
    const qreal base = qMax<qreal>(1.0, qMin(outputSize.width(), outputSize.height()));
    clip.transcriptOverlay.boxWidth = qBound<qreal>(280.0, outputSize.width() * 0.72, outputSize.width() - 32.0);
    clip.transcriptOverlay.boxHeight = qBound<qreal>(110.0, base * 0.25, outputSize.height() * 0.42);
    clip.transcriptOverlay.maxLines = 2;
    clip.transcriptOverlay.maxCharsPerLine = 32;
    clip.transcriptOverlay.fontFamily = QStringLiteral("DejaVu Sans");
    clip.transcriptOverlay.fontPointSize = qBound<qreal>(28.0, base * 0.078, 64.0);
    clip.transcriptOverlay.bold = true;
    clip.transcriptOverlay.italic = false;
    clip.transcriptOverlay.textColor = QColor(QStringLiteral("#ffffff"));
    return clip;
}

TimelineClip makeTitleClip(const QSize& outputSize)
{
    TimelineClip clip;
    clip.id = QStringLiteral("vulkan-title-clip");
    clip.label = QStringLiteral("Vulkan title clip");
    clip.mediaType = ClipMediaType::Title;
    clip.videoEnabled = true;
    clip.audioEnabled = false;
    clip.hasAudio = false;
    clip.startFrame = 0;
    clip.durationFrames = 60;
    clip.sourceDurationFrames = 60;
    clip.trackIndex = 0;

    TimelineClip::TitleKeyframe keyframe;
    keyframe.frame = 0;
    keyframe.text = QStringLiteral("TITLE TEST");
    keyframe.fontFamily = QStringLiteral("DejaVu Sans");
    keyframe.fontSize = qBound<qreal>(36.0, qMin(outputSize.width(), outputSize.height()) * 0.11, 96.0);
    keyframe.bold = true;
    keyframe.color = QColor(QStringLiteral("#ffffff"));
    keyframe.opacity = 1.0;
    keyframe.windowEnabled = false;
    keyframe.dropShadowEnabled = false;
    clip.titleKeyframes.push_back(keyframe);
    return clip;
}

TimelineClip makeLiveTechUnityTitleClip()
{
    TimelineClip clip;
    clip.id = QStringLiteral("live-tech-unity-title-clip");
    clip.label = QStringLiteral("Title");
    clip.mediaType = ClipMediaType::Title;
    clip.videoEnabled = true;
    clip.audioEnabled = false;
    clip.hasAudio = false;
    clip.startFrame = 0;
    clip.durationFrames = 60;
    clip.sourceDurationFrames = 60;
    clip.trackIndex = 0;

    TimelineClip::TitleKeyframe keyframe;
    keyframe.frame = 0;
    keyframe.text = QStringLiteral("Tech Unity 2026");
    keyframe.fontFamily = QStringLiteral("DejaVu Sans");
    keyframe.fontSize = 95.0;
    keyframe.bold = true;
    keyframe.color = QColor(QStringLiteral("#ffffffff"));
    keyframe.opacity = 1.0;
    keyframe.translationX = 0.0;
    keyframe.translationY = -630.0;
    keyframe.windowEnabled = true;
    keyframe.windowColor = QColor(QStringLiteral("#ff002a61"));
    keyframe.windowOpacity = 1.0;
    keyframe.windowPadding = 16.0;
    keyframe.windowWidth = 0.0;
    keyframe.windowFrameEnabled = false;
    keyframe.windowFrameMaterialStyle =
        TimelineClip::TitleKeyframe::MaterialStyle::Grid;
    keyframe.windowFramePatternScale = 1.4;
    keyframe.dropShadowEnabled = false;
    keyframe.vulkan3DEnabled = true;
    keyframe.vulkan3DExtrudeEnabled = true;
    keyframe.textExtrudeMode = TimelineClip::TitleKeyframe::TextExtrudeMode::ErodedSolid;
    keyframe.vulkan3DExtrudeDepth = 0.16;
    keyframe.vulkan3DBevelScale = 1.0;
    keyframe.vulkan3DYawDegrees = 0.0;
    keyframe.vulkan3DPitchDegrees = 0.0;
    keyframe.vulkan3DRollDegrees = 0.0;
    keyframe.vulkan3DScale = 1.0;
    keyframe.vulkan3DDepth = 0.0;
    keyframe.warpX = 0.0;
    keyframe.warpY = 0.0;
    keyframe.warpPerspective = 0.0;
    clip.titleKeyframes.push_back(keyframe);

    TimelineClip::TransformKeyframe transform;
    transform.frame = 0;
    transform.translationX = 6.0;
    transform.translationY = 10.0;
    transform.scaleX = 6.0;
    transform.scaleY = 1.0;
    transform.rotation = 0.0;
    transform.rotationX = 0.0;
    transform.rotationY = 0.0;
    transform.rotationZ = 0.0;
    transform.depth = -0.02;
    transform.scale3D = 0.35;
    transform.warpX = 0.0;
    transform.warpY = 0.0;
    transform.warpPerspective = 0.0;
    clip.transformKeyframes.push_back(transform);

    return clip;
}

TimelineClip makeLiveTechUnityCylinderTitleClip()
{
    TimelineClip clip = makeLiveTechUnityTitleClip();
    clip.id = QStringLiteral("live-tech-unity-cylinder-title-clip");
    clip.label = QStringLiteral("Title cylinder");
    TimelineClip::TitleKeyframe& title = clip.titleKeyframes.first();
    title.fontSize = 72.0;
    title.translationY = -615.0;
    title.dropShadowEnabled = true;
    title.dropShadowOffsetX = 6.0;
    title.dropShadowOffsetY = 6.0;
    title.dropShadowOpacity = 0.35;
    title.vulkan3DExtrudeEnabled = true;
    title.textExtrudeMode = TimelineClip::TitleKeyframe::TextExtrudeMode::ErodedSolid;
    title.vulkan3DExtrudeDepth = 0.24;
    title.vulkan3DBevelScale = 0.08;
    title.hideReverseFacing = true;
    TimelineClip::TransformKeyframe& transform = clip.transformKeyframes.first();
    transform.scaleX = 1.0;
    transform.scaleY = 1.0;
    transform.scale3D = 1.0;
    transform.surfaceMode = QStringLiteral("cylinder_y");
    transform.surfaceRadius = 1.68;
    transform.surfaceAmount = M_PI * transform.surfaceRadius;
    transform.surfacePhase = 0.0;
    transform.surfaceSegments = 128.0;
    return clip;
}

TimelineClip makeImageClip(const QString& imagePath)
{
    TimelineClip clip;
    clip.id = QStringLiteral("vulkan-image-clip");
    clip.label = QStringLiteral("Vulkan image clip");
    clip.filePath = imagePath;
    clip.mediaType = ClipMediaType::Image;
    clip.videoEnabled = true;
    clip.audioEnabled = false;
    clip.hasAudio = false;
    clip.startFrame = 0;
    clip.durationFrames = 60;
    clip.sourceDurationFrames = 60;
    clip.trackIndex = 0;
    return clip;
}

bool writeOrientationImage(const QString& path)
{
    QImage image(320, 240, QImage::Format_RGBA8888);
    image.fill(Qt::black);
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            image.setPixelColor(x, y, y < image.height() / 2
                                      ? QColor(235, 32, 32, 255)
                                      : QColor(32, 80, 235, 255));
        }
    }
    return image.save(path);
}

struct PixelCounts {
    int opaqueDark = 0;
    int brightText = 0;
    int yellowHighlight = 0;
    int nonBlack = 0;
};

PixelCounts countSubtitlePixels(const QImage& frame)
{
    PixelCounts counts;
    const QRect roi(frame.width() * 0.08,
                    frame.height() * 0.22,
                    frame.width() * 0.84,
                    frame.height() * 0.56);
    for (int y = qMax(0, roi.top()); y < qMin(frame.height(), roi.bottom()); ++y) {
        for (int x = qMax(0, roi.left()); x < qMin(frame.width(), roi.right()); ++x) {
            const QColor c = frame.pixelColor(x, y);
            if (c.alpha() > 180 && c.red() < 60 && c.green() < 60 && c.blue() < 60) {
                ++counts.opaqueDark;
            }
            if (c.red() > 210 && c.green() > 210 && c.blue() > 210) {
                ++counts.brightText;
            }
            if (c.red() > 200 && c.green() > 180 && c.blue() > 80 && c.blue() < 210) {
                ++counts.yellowHighlight;
            }
            if (c.red() > 8 || c.green() > 8 || c.blue() > 8) {
                ++counts.nonBlack;
            }
        }
    }
    return counts;
}

int neutralInteriorDiscontinuityCount(const QImage& frame)
{
    auto neutralLuma = [](const QColor& color, int* lumaOut) {
        const int maximum = qMax(color.red(), qMax(color.green(), color.blue()));
        const int minimum = qMin(color.red(), qMin(color.green(), color.blue()));
        const int luma = qRound(0.2126 * color.red() +
                                0.7152 * color.green() +
                                0.0722 * color.blue());
        if (lumaOut) *lumaOut = luma;
        return maximum - minimum <= 8 && luma >= 90;
    };
    int discontinuities = 0;
    for (int y = 0; y < frame.height() - 1; ++y) {
        for (int x = 0; x < frame.width() - 1; ++x) {
            int centerLuma = 0;
            const QColor center = frame.pixelColor(x, y);
            if (!neutralLuma(center, &centerLuma)) continue;
            for (const QPoint offset : {QPoint(1, 0), QPoint(0, 1)}) {
                int neighborLuma = 0;
                if (neutralLuma(frame.pixelColor(x + offset.x(), y + offset.y()),
                                &neighborLuma) &&
                    std::abs(centerLuma - neighborLuma) >= 40) {
                    ++discontinuities;
                }
            }
        }
    }
    return discontinuities;
}

int dominantColorPixelCount(const QImage& frame, int channel)
{
    int count = 0;
    for (int y = 0; y < frame.height(); ++y) {
        for (int x = 0; x < frame.width(); ++x) {
            const QColor color = frame.pixelColor(x, y);
            const int selected = channel == 0 ? color.red()
                               : channel == 1 ? color.green()
                                              : color.blue();
            const int firstOther = channel == 0 ? color.green() : color.red();
            const int secondOther = channel == 2 ? color.green() : color.blue();
            if (selected >= 70 && selected >= firstOther + 24 &&
                selected >= secondOther + 24) {
                ++count;
            }
        }
    }
    return count;
}

double subtitleRegionAverageLuma(const QImage& frame)
{
    const QRect roi(frame.width() * 0.08,
                    frame.height() * 0.22,
                    frame.width() * 0.84,
                    frame.height() * 0.56);
    double total = 0.0;
    int samples = 0;
    for (int y = qMax(0, roi.top()); y < qMin(frame.height(), roi.bottom()); ++y) {
        for (int x = qMax(0, roi.left()); x < qMin(frame.width(), roi.right()); ++x) {
            const QColor c = frame.pixelColor(x, y);
            total += (0.2126 * c.redF()) + (0.7152 * c.greenF()) + (0.0722 * c.blueF());
            ++samples;
        }
    }
    return samples > 0 ? total / static_cast<double>(samples) : 0.0;
}

double subtitleRegionAverageAlpha(const QImage& frame)
{
    const QRect roi(frame.width() * 0.08,
                    frame.height() * 0.22,
                    frame.width() * 0.84,
                    frame.height() * 0.56);
    double total = 0.0;
    int samples = 0;
    for (int y = qMax(0, roi.top()); y < qMin(frame.height(), roi.bottom()); ++y) {
        for (int x = qMax(0, roi.left()); x < qMin(frame.width(), roi.right()); ++x) {
            total += frame.pixelColor(x, y).alphaF();
            ++samples;
        }
    }
    return samples > 0 ? total / static_cast<double>(samples) : 0.0;
}

double blueSurfaceCurvatureContrast(const QImage& frame)
{
    auto averageBlue = [&frame](const QRect& region) {
        double total = 0.0;
        int samples = 0;
        const QRect bounded = region.intersected(frame.rect());
        for (int y = bounded.top(); y <= bounded.bottom(); ++y) {
            for (int x = bounded.left(); x <= bounded.right(); ++x) {
                const QColor color = frame.pixelColor(x, y);
                if (color.blue() >= 70 &&
                    color.blue() >= color.red() + 24 &&
                    color.blue() >= color.green() + 24) {
                    total += color.blue();
                    ++samples;
                }
            }
        }
        return samples > 0 ? total / samples : 0.0;
    };
    const int top = qRound(frame.height() * 0.14);
    const int height = qRound(frame.height() * 0.18);
    const double center = averageBlue(QRect(qRound(frame.width() * 0.43),
                                            top,
                                            qRound(frame.width() * 0.14),
                                            height));
    const double left = averageBlue(QRect(qRound(frame.width() * 0.06),
                                          top,
                                          qRound(frame.width() * 0.14),
                                          height));
    const double right = averageBlue(QRect(qRound(frame.width() * 0.80),
                                           top,
                                           qRound(frame.width() * 0.14),
                                           height));
    return center - ((left + right) * 0.5);
}

double subtitleRegionAverageColorDistance(const QImage& a, const QImage& b)
{
    if (a.size() != b.size()) {
        return 1.0;
    }
    const QRect roi(a.width() * 0.08,
                    a.height() * 0.22,
                    a.width() * 0.84,
                    a.height() * 0.56);
    double total = 0.0;
    int samples = 0;
    for (int y = qMax(0, roi.top()); y < qMin(a.height(), roi.bottom()); ++y) {
        for (int x = qMax(0, roi.left()); x < qMin(a.width(), roi.right()); ++x) {
            const QColor ca = a.pixelColor(x, y);
            const QColor cb = b.pixelColor(x, y);
            total += std::abs(ca.redF() - cb.redF());
            total += std::abs(ca.greenF() - cb.greenF());
            total += std::abs(ca.blueF() - cb.blueF());
            ++samples;
        }
    }
    return samples > 0 ? total / static_cast<double>(samples) : 0.0;
}

QRect brightPixelBounds(const QImage& frame)
{
    QRect bounds;
    for (int y = 0; y < frame.height(); ++y) {
        for (int x = 0; x < frame.width(); ++x) {
            const QColor c = frame.pixelColor(x, y);
            if (c.alpha() > 32 && c.red() > 150 && c.green() > 150 && c.blue() > 150) {
                const QRect pointRect(x, y, 1, 1);
                bounds = bounds.isNull() ? pointRect : bounds.united(pointRect);
            }
        }
    }
    return bounds;
}

int brightComponentCount(const QImage& frame, int minPixels)
{
    QVector<uchar> visited(frame.width() * frame.height(), 0);
    auto bright = [&](int x, int y) {
        const QColor c = frame.pixelColor(x, y);
        return c.alpha() > 32 && c.red() > 150 && c.green() > 150 && c.blue() > 150;
    };

    int components = 0;
    for (int y = 0; y < frame.height(); ++y) {
        for (int x = 0; x < frame.width(); ++x) {
            const int startIndex = y * frame.width() + x;
            if (visited[startIndex] || !bright(x, y)) {
                continue;
            }
            int pixels = 0;
            QQueue<QPoint> queue;
            queue.enqueue(QPoint(x, y));
            visited[startIndex] = 1;
            while (!queue.isEmpty()) {
                const QPoint p = queue.dequeue();
                ++pixels;
                static constexpr int dx[4] = {1, -1, 0, 0};
                static constexpr int dy[4] = {0, 0, 1, -1};
                for (int i = 0; i < 4; ++i) {
                    const int nx = p.x() + dx[i];
                    const int ny = p.y() + dy[i];
                    if (nx < 0 || ny < 0 || nx >= frame.width() || ny >= frame.height()) {
                        continue;
                    }
                    const int index = ny * frame.width() + nx;
                    if (!visited[index] && bright(nx, ny)) {
                        visited[index] = 1;
                        queue.enqueue(QPoint(nx, ny));
                    }
                }
            }
            if (pixels >= minPixels) {
                ++components;
            }
        }
    }
    return components;
}

int blueSurfaceComponentCount(const QImage& frame, int minPixels)
{
    QVector<uchar> visited(frame.width() * frame.height(), 0);
    auto blueSurface = [&](int x, int y) {
        const QColor c = frame.pixelColor(x, y);
        return c.alpha() > 32 && c.blue() > 80 &&
               c.blue() > c.red() + 30 && c.blue() > c.green() + 30;
    };

    int components = 0;
    for (int y = 0; y < frame.height(); ++y) {
        for (int x = 0; x < frame.width(); ++x) {
            const int startIndex = y * frame.width() + x;
            if (visited[startIndex] || !blueSurface(x, y)) {
                continue;
            }
            int pixels = 0;
            QQueue<QPoint> queue;
            queue.enqueue(QPoint(x, y));
            visited[startIndex] = 1;
            while (!queue.isEmpty()) {
                const QPoint p = queue.dequeue();
                ++pixels;
                static constexpr int dx[4] = {1, -1, 0, 0};
                static constexpr int dy[4] = {0, 0, 1, -1};
                for (int i = 0; i < 4; ++i) {
                    const int nx = p.x() + dx[i];
                    const int ny = p.y() + dy[i];
                    if (nx < 0 || ny < 0 || nx >= frame.width() || ny >= frame.height()) {
                        continue;
                    }
                    const int index = ny * frame.width() + nx;
                    if (!visited[index] && blueSurface(nx, ny)) {
                        visited[index] = 1;
                        queue.enqueue(QPoint(nx, ny));
                    }
                }
            }
            if (pixels >= minPixels) {
                ++components;
            }
        }
    }
    return components;
}

double blueSurfaceDominantComponentShare(const QImage& frame)
{
    QVector<uchar> visited(frame.width() * frame.height(), 0);
    auto blueSurface = [&](int x, int y) {
        const QColor c = frame.pixelColor(x, y);
        return c.alpha() > 32 && c.blue() > 80 &&
               c.blue() > c.red() + 30 && c.blue() > c.green() + 30;
    };

    int totalPixels = 0;
    int largestComponent = 0;
    for (int y = 0; y < frame.height(); ++y) {
        for (int x = 0; x < frame.width(); ++x) {
            const int startIndex = y * frame.width() + x;
            if (visited[startIndex] || !blueSurface(x, y)) {
                continue;
            }
            int pixels = 0;
            QQueue<QPoint> queue;
            queue.enqueue(QPoint(x, y));
            visited[startIndex] = 1;
            while (!queue.isEmpty()) {
                const QPoint p = queue.dequeue();
                ++pixels;
                static constexpr int dx[4] = {1, -1, 0, 0};
                static constexpr int dy[4] = {0, 0, 1, -1};
                for (int i = 0; i < 4; ++i) {
                    const int nx = p.x() + dx[i];
                    const int ny = p.y() + dy[i];
                    if (nx < 0 || ny < 0 || nx >= frame.width() || ny >= frame.height()) {
                        continue;
                    }
                    const int index = ny * frame.width() + nx;
                    if (!visited[index] && blueSurface(nx, ny)) {
                        visited[index] = 1;
                        queue.enqueue(QPoint(nx, ny));
                    }
                }
            }
            totalPixels += pixels;
            largestComponent = qMax(largestComponent, pixels);
        }
    }
    return totalPixels > 0
        ? static_cast<double>(largestComponent) / static_cast<double>(totalPixels)
        : 0.0;
}

} // namespace

class TestVulkanSubtitleRender : public QObject {
    Q_OBJECT

private slots:
    void init() { clearAllActiveTranscriptPaths(); }
    void cleanup() { clearAllActiveTranscriptPaths(); }
    void testOffscreenVulkanSubtitleTextPixels_data();
    void testOffscreenVulkanSubtitleTextPixels();
    void testOffscreenVulkanSubtitleRenderingEffectChangesPixels();
    void testMasterOutputSubtitleOffsetIsIndependentAndSigned();
    void testMasterOutputSubtitleOffsetRetimesFinalVulkanText();
    void testOffscreenVulkanSubtitlePersistsThroughSpeechFilterCrossfade();
    void testOffscreenVulkanTranscriptOpacityFadePixels();
    void testOffscreenVulkanTitleTextPixels();
    void testOffscreenVulkanLiveTechUnityTitleMesh();
    void testOffscreenVulkanLiveTechUnityTitleMeshCylinder();
    void testOffscreenVulkanSpinningTitleReusesCanonicalMesh();
    void testOffscreenVulkanOverlappingTitlesRemainIndependent();
    void testOffscreenVulkanTitleBannerAcceptanceArtifact();
    void testOffscreenVulkanCylinderTitleFrontSurvivesSubjectMask();
    void testOffscreenVulkanImageTextureOrientation();
    void testOffscreenVulkanTickerPresetDrawsRepeatedImagePixels();
    void testOffscreenVulkanContinuousMaskOpacityAndShadow();
};

void TestVulkanSubtitleRender::testMasterOutputSubtitleOffsetIsIndependentAndSigned()
{
    QCOMPARE(jcut::subtitle::kDefaultMasterOutputOffsetMs, -150);
    QCOMPARE(jcut::subtitle::finalRenderOffsetMs(-51, -150), -201);
    QCOMPARE(jcut::subtitle::finalRenderOffsetMs(80, -150), -70);
    QCOMPARE(jcut::subtitle::finalRenderOffsetMs(-51, 150), 99);
}

void TestVulkanSubtitleRender::testMasterOutputSubtitleOffsetRetimesFinalVulkanText()
{
    const QSize outputSize(720, 720);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString clipPath = dir.filePath(QStringLiteral("clip.mp4"));
    QVERIFY(QFile(clipPath).open(QIODevice::WriteOnly));
    const QString transcriptPath =
        dir.filePath(QStringLiteral("clip_editable.json"));
    QVERIFY(writeTranscript(transcriptPath));
    setActiveTranscriptPathForClipFile(clipPath, transcriptPath);

    render_detail::OffscreenVulkanRenderer renderer;
    QString error;
    if (!renderer.initialize(outputSize, &error)) {
        QSKIP(qPrintable(QStringLiteral("Vulkan unavailable: %1").arg(error)));
    }

    RenderRequest request;
    request.outputPath = QStringLiteral("test://subtitle-output-offset");
    request.outputFormat = QStringLiteral("preview");
    request.outputSize = outputSize;
    request.transcriptPrependMs = 0;
    request.transcriptPostpendMs = 0;
    request.transcriptOffsetMs = 0;
    request.clips = {makeTranscriptClip(clipPath, outputSize)};
    QVector<TimelineClip> orderedClips = request.clips;
    QHash<QString, editor::DecoderContext*> decoders;
    render_detail::RenderPreparedFrameQueue asyncCache;

    auto renderAtFrame29 = [&](int masterOffsetMs) {
        request.masterOutputSubtitleOffsetMs = masterOffsetMs;
        qint64 decodeMs = 0;
        qint64 textureMs = 0;
        qint64 compositeMs = 0;
        qint64 readbackMs = 0;
        return renderer.renderFrame(
            request, 29, decoders, nullptr, &asyncCache, orderedClips,
            nullptr, &decodeMs, &textureMs, &compositeMs, &readbackMs,
            nullptr, nullptr);
    };

    const QImage unshifted = renderAtFrame29(0);
    const QImage shiftedEarlier = renderAtFrame29(-150);
    QVERIFY(!unshifted.isNull());
    QVERIFY(!shiftedEarlier.isNull());
    QVERIFY2(countSubtitlePixels(unshifted).nonBlack > 0,
             "unshifted subtitle should still be visible at 0.967 seconds");
    QCOMPARE(countSubtitlePixels(shiftedEarlier).nonBlack, 0);
}

void TestVulkanSubtitleRender::testOffscreenVulkanSubtitlePersistsThroughSpeechFilterCrossfade()
{
    const QSize outputSize(720, 720);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString clipPath = dir.filePath(QStringLiteral("clip.mp4"));
    QVERIFY(QFile(clipPath).open(QIODevice::WriteOnly));
    const QString transcriptPath = dir.filePath(QStringLiteral("clip_editable.json"));
    QVERIFY(writeTranscript(transcriptPath));
    setActiveTranscriptPathForClipFile(clipPath, transcriptPath);

    render_detail::OffscreenVulkanRenderer renderer;
    QString error;
    if (!renderer.initialize(outputSize, &error)) {
        QSKIP(qPrintable(QStringLiteral("Vulkan unavailable: %1").arg(error)));
    }

    RenderRequest request;
    request.masterOutputSubtitleOffsetMs = 0;
    request.outputPath = QStringLiteral("test://subtitle-speech-filter-crossfade");
    request.outputFormat = QStringLiteral("preview");
    request.outputSize = outputSize;
    request.correctionsEnabled = true;
    request.transcriptPrependMs = 0;
    request.transcriptPostpendMs = 0;
    request.transcriptOffsetMs = 0;
    request.playbackTiming.frameTransitionMode = PlaybackFrameTransitionMode::Crossfade;
    request.playbackTiming.frameCrossfadeEnabled = true;
    request.playbackTiming.frameCrossfadeFrames = 4;
    request.playbackTiming.playbackRanges = {
        ExportRangeSegment{0, 14},
        ExportRangeSegment{40, 54},
    };
    request.clips = QVector<TimelineClip>{makeTranscriptClip(clipPath, outputSize)};
    QVector<TimelineClip> orderedClips = request.clips;
    QHash<QString, editor::DecoderContext*> decoders;
    render_detail::RenderPreparedFrameQueue asyncCache;
    qint64 decodeMs = 0;
    qint64 textureMs = 0;
    qint64 compositeMs = 0;
    qint64 readbackMs = 0;

    const QImage transitionFrame = renderer.renderFrame(request,
                                                        40,
                                                        decoders,
                                                        nullptr,
                                                        &asyncCache,
                                                        orderedClips,
                                                        nullptr,
                                                        &decodeMs,
                                                        &textureMs,
                                                        &compositeMs,
                                                        &readbackMs,
                                                        nullptr,
                                                        nullptr);
    QVERIFY2(!transitionFrame.isNull(), "speech-filter crossfade subtitle frame did not render");
    QVERIFY2(countSubtitlePixels(transitionFrame).brightText > 0,
             "subtitle text should persist on speech-filter crossfade transition frames");
}

void TestVulkanSubtitleRender::testOffscreenVulkanSubtitleTextPixels_data()
{
    QTest::addColumn<QSize>("outputSize");
    QTest::addColumn<QString>("artifactSuffix");

    QTest::newRow("square-720") << QSize(720, 720) << QStringLiteral("720x720");
    QTest::newRow("portrait-1080x1920") << QSize(1080, 1920) << QStringLiteral("1080x1920");
    QTest::newRow("landscape-1920x1080") << QSize(1920, 1080) << QStringLiteral("1920x1080");
    QTest::newRow("preview-608x1080") << QSize(608, 1080) << QStringLiteral("608x1080");
    QTest::newRow("preview-512x512") << QSize(512, 512) << QStringLiteral("512x512");
}

void TestVulkanSubtitleRender::testOffscreenVulkanSubtitleTextPixels()
{
    QFETCH(QSize, outputSize);
    QFETCH(QString, artifactSuffix);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString clipPath = dir.filePath(QStringLiteral("clip.mp4"));
    QVERIFY(QFile(clipPath).open(QIODevice::WriteOnly));
    const QString transcriptPath = dir.filePath(QStringLiteral("clip_editable.json"));
    QVERIFY(writeTranscript(transcriptPath));
    setActiveTranscriptPathForClipFile(clipPath, transcriptPath);

    render_detail::OffscreenVulkanRenderer renderer;
    QString error;
    if (!renderer.initialize(outputSize, &error)) {
        QSKIP(qPrintable(QStringLiteral("Vulkan unavailable: %1").arg(error)));
    }

    RenderRequest request;
    request.masterOutputSubtitleOffsetMs = 0;
    request.outputPath = QStringLiteral("test://vulkan-subtitle");
    request.outputFormat = QStringLiteral("preview");
    request.outputSize = outputSize;
    request.correctionsEnabled = true;
    request.clips = QVector<TimelineClip>{makeTranscriptClip(clipPath, outputSize)};
    request.exportStartFrame = 15;
    request.exportEndFrame = 15;

    QVector<TimelineClip> orderedClips = request.clips;
    QHash<QString, editor::DecoderContext*> decoders;
    render_detail::RenderPreparedFrameQueue asyncCache;
    qint64 decodeMs = 0;
    qint64 textureMs = 0;
    qint64 compositeMs = 0;
    qint64 readbackMs = 0;
    const QImage frame = renderer.renderFrame(request,
                                              15,
                                              decoders,
                                              nullptr,
                                              &asyncCache,
                                              orderedClips,
                                              nullptr,
                                              &decodeMs,
                                              &textureMs,
                                              &compositeMs,
                                              &readbackMs,
                                              nullptr,
                                              nullptr);
    QVERIFY2(!frame.isNull(), "Offscreen Vulkan renderer returned a null frame");
    QCOMPARE(frame.size(), outputSize);
    const QString artifactPath =
        QDir(QStringLiteral(QT_TESTCASE_BUILDDIR)).filePath(
            QStringLiteral("vulkan_subtitle_render_%1.png").arg(artifactSuffix));
    QVERIFY2(frame.save(artifactPath), qPrintable(QStringLiteral("Failed to save %1").arg(artifactPath)));

    const PixelCounts counts = countSubtitlePixels(frame);
    const int framePixels = frame.width() * frame.height();
    QVERIFY2(counts.opaqueDark > framePixels * 0.012,
             qPrintable(QStringLiteral("Expected subtitle background pixels, got %1").arg(counts.opaqueDark)));
    QVERIFY2(counts.brightText > framePixels * 0.00018,
             qPrintable(QStringLiteral("Expected bright subtitle glyph pixels, got %1; yellow=%2 nonBlack=%3 dark=%4")
                            .arg(counts.brightText)
                            .arg(counts.yellowHighlight)
                            .arg(counts.nonBlack)
                            .arg(counts.opaqueDark)));
    QVERIFY2(counts.yellowHighlight > framePixels * 0.00018,
             qPrintable(QStringLiteral("Expected active-word highlight pixels, got %1").arg(counts.yellowHighlight)));

    render_detail::OffscreenRenderFrame rawOutput;
    QVERIFY2(renderer.renderFrameToOutput(request,
                                          15,
                                          decoders,
                                          nullptr,
                                          &asyncCache,
                                          orderedClips,
                                          &rawOutput,
                                          false),
             "Offscreen Vulkan renderer failed to render subtitle frame for raw export readback");
    QByteArray bgra(outputSize.width() * outputSize.height() * 4, '\0');
    AVFrame rawFrame{};
    rawFrame.format = AV_PIX_FMT_BGRA;
    rawFrame.width = outputSize.width();
    rawFrame.height = outputSize.height();
    rawFrame.data[0] = reinterpret_cast<uint8_t*>(bgra.data());
    rawFrame.linesize[0] = outputSize.width() * 4;
    QVERIFY2(renderer.copyLastFrameToBgra(&rawFrame, &readbackMs),
             "Offscreen Vulkan renderer failed to copy raw subtitle BGRA frame");
    QImage rawImage(reinterpret_cast<const uchar*>(bgra.constData()),
                    outputSize.width(),
                    outputSize.height(),
                    outputSize.width() * 4,
                    QImage::Format_ARGB32);
    const QString rawArtifactPath =
        QDir(QStringLiteral(QT_TESTCASE_BUILDDIR)).filePath(
            QStringLiteral("vulkan_subtitle_raw_bgra_%1.png").arg(artifactSuffix));
    QVERIFY2(rawImage.copy().save(rawArtifactPath),
             qPrintable(QStringLiteral("Failed to save %1").arg(rawArtifactPath)));
}

void TestVulkanSubtitleRender::testOffscreenVulkanSubtitleRenderingEffectChangesPixels()
{
    const QSize outputSize(720, 720);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString clipPath = dir.filePath(QStringLiteral("clip.mp4"));
    QVERIFY(QFile(clipPath).open(QIODevice::WriteOnly));
    const QString transcriptPath = dir.filePath(QStringLiteral("clip_editable.json"));
    QVERIFY(writeTranscript(transcriptPath));
    setActiveTranscriptPathForClipFile(clipPath, transcriptPath);

    render_detail::OffscreenVulkanRenderer renderer;
    QString error;
    if (!renderer.initialize(outputSize, &error)) {
        QSKIP(qPrintable(QStringLiteral("Vulkan unavailable: %1").arg(error)));
    }

    auto renderClip = [&](const TimelineClip& clip) {
        RenderRequest request;
        request.masterOutputSubtitleOffsetMs = 0;
        request.outputPath = QStringLiteral("test://vulkan-subtitle-effect");
        request.outputFormat = QStringLiteral("preview");
        request.outputSize = outputSize;
        request.correctionsEnabled = true;
        request.clips = QVector<TimelineClip>{clip};
        request.exportStartFrame = 15;
        request.exportEndFrame = 15;

        QVector<TimelineClip> orderedClips = request.clips;
        QHash<QString, editor::DecoderContext*> decoders;
        render_detail::RenderPreparedFrameQueue asyncCache;
        qint64 decodeMs = 0;
        qint64 textureMs = 0;
        qint64 compositeMs = 0;
        qint64 readbackMs = 0;
        return renderer.renderFrame(request,
                                    15,
                                    decoders,
                                    nullptr,
                                    &asyncCache,
                                    orderedClips,
                                    nullptr,
                                    &decodeMs,
                                    &textureMs,
                                    &compositeMs,
                                    &readbackMs,
                                    nullptr,
                                    nullptr);
    };

    TimelineClip base = makeTranscriptClip(clipPath, outputSize);
    base.effectPreset = ClipEffectPreset::None;
    base.effectEnabled = false;
    TimelineClip effected = base;
    effected.transcriptOverlay.subtitleEffectPreset = ClipEffectPreset::RgbSplit;
    effected.transcriptOverlay.subtitleEffectRows = 10;
    effected.transcriptOverlay.subtitleEffectSpeed = 3.0;
    effected.transcriptOverlay.subtitleEffectScale = 3.0;

    const QImage baseFrame = renderClip(base);
    const QImage effectFrame = renderClip(effected);
    QVERIFY2(!baseFrame.isNull(), "Base subtitle frame did not render");
    QVERIFY2(!effectFrame.isNull(), "Effected subtitle frame did not render");
    QVERIFY2(countSubtitlePixels(baseFrame).brightText > 0, "Base subtitles must be visible before comparing effects");
    QVERIFY2(countSubtitlePixels(effectFrame).brightText > 0, "Effected subtitles must retain visible text");
    QVERIFY2(subtitleRegionAverageColorDistance(baseFrame, effectFrame) > 0.0005,
             "Subtitle rendering effect should visibly change pixels in the subtitle region");
}

void TestVulkanSubtitleRender::testOffscreenVulkanTranscriptOpacityFadePixels()
{
    const QSize outputSize(720, 720);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString clipPath = dir.filePath(QStringLiteral("clip.mp4"));
    QVERIFY(QFile(clipPath).open(QIODevice::WriteOnly));
    const QString transcriptPath = dir.filePath(QStringLiteral("clip_editable.json"));
    QVERIFY(writeTranscript(transcriptPath));
    setActiveTranscriptPathForClipFile(clipPath, transcriptPath);

    render_detail::OffscreenVulkanRenderer renderer;
    QString error;
    if (!renderer.initialize(outputSize, &error)) {
        QSKIP(qPrintable(QStringLiteral("Vulkan unavailable: %1").arg(error)));
    }

    RenderRequest request;
    request.masterOutputSubtitleOffsetMs = 0;
    request.outputPath = QStringLiteral("test://vulkan-subtitle-opacity");
    request.outputFormat = QStringLiteral("preview");
    request.outputSize = outputSize;
    request.correctionsEnabled = true;
    request.exportStartFrame = 15;
    request.exportEndFrame = 15;

    TimelineClip fullOpacity = makeTranscriptClip(clipPath, outputSize);
    fullOpacity.id = QStringLiteral("full-opacity-transcript");
    fullOpacity.opacityKeyframes = QVector<TimelineClip::OpacityKeyframe>{
        TimelineClip::OpacityKeyframe{0, 1.0, true}};
    TimelineClip faded = fullOpacity;
    faded.id = QStringLiteral("faded-transcript");
    faded.opacityKeyframes = QVector<TimelineClip::OpacityKeyframe>{
        TimelineClip::OpacityKeyframe{0, 0.35, true}};

    auto renderClip = [&](const TimelineClip& clip) {
        request.clips = QVector<TimelineClip>{clip};
        QVector<TimelineClip> orderedClips = request.clips;
        QHash<QString, editor::DecoderContext*> decoders;
        render_detail::RenderPreparedFrameQueue asyncCache;
        qint64 decodeMs = 0;
        qint64 textureMs = 0;
        qint64 compositeMs = 0;
        qint64 readbackMs = 0;
        return renderer.renderFrame(request,
                                    15,
                                    decoders,
                                    nullptr,
                                    &asyncCache,
                                    orderedClips,
                                    nullptr,
                                    &decodeMs,
                                    &textureMs,
                                    &compositeMs,
                                    &readbackMs,
                                    nullptr,
                                    nullptr);
    };

    const QImage fullFrame = renderClip(fullOpacity);
    QVERIFY2(!fullFrame.isNull(), "full-opacity transcript render failed");
    const QImage fadedFrame = renderClip(faded);
    QVERIFY2(!fadedFrame.isNull(), "faded transcript render failed");

    const double fullLuma = subtitleRegionAverageLuma(fullFrame);
    const double fadedLuma = subtitleRegionAverageLuma(fadedFrame);
    QVERIFY2(fadedLuma < fullLuma * 0.65,
             qPrintable(QStringLiteral("expected faded transcript luma below full opacity; full=%1 faded=%2")
                            .arg(fullLuma, 0, 'f', 6)
                            .arg(fadedLuma, 0, 'f', 6)));
    QVERIFY2(fadedLuma > fullLuma * 0.15,
             qPrintable(QStringLiteral("faded transcript should still render visibly; full=%1 faded=%2")
                            .arg(fullLuma, 0, 'f', 6)
                            .arg(fadedLuma, 0, 'f', 6)));

    auto renderCpuOverlay = [&](const TimelineClip& clip) {
        QHash<QString, QVector<TranscriptSection>> transcriptCache;
        const render_detail::OverlayImage overlay =
            render_detail::overlayRenderBackend().renderTranscriptOverlay(
                outputSize,
                request,
                15,
                QVector<TimelineClip>{clip},
                transcriptCache);
        return overlay.asQImageView().copy();
    };
    const QImage fullCpuOverlay = renderCpuOverlay(fullOpacity);
    const QImage fadedCpuOverlay = renderCpuOverlay(faded);
    QVERIFY2(!fullCpuOverlay.isNull(), "full-opacity CPU transcript render failed");
    QVERIFY2(!fadedCpuOverlay.isNull(), "faded CPU transcript render failed");
    const double fullCpuAlpha = subtitleRegionAverageAlpha(fullCpuOverlay);
    const double fadedCpuAlpha = subtitleRegionAverageAlpha(fadedCpuOverlay);
    QVERIFY2(
        fadedCpuAlpha < fullCpuAlpha * 0.65,
        qPrintable(QStringLiteral(
            "CPU transcript fade must match clip opacity; full alpha=%1 faded alpha=%2")
            .arg(fullCpuAlpha, 0, 'f', 6)
            .arg(fadedCpuAlpha, 0, 'f', 6)));
    QVERIFY2(fadedCpuAlpha > fullCpuAlpha * 0.15,
             "faded CPU transcript must remain visible");
}

void TestVulkanSubtitleRender::testOffscreenVulkanTitleTextPixels()
{
    const QSize outputSize(720, 720);
    render_detail::OffscreenVulkanRenderer renderer;
    QString error;
    if (!renderer.initialize(outputSize, &error)) {
        QSKIP(qPrintable(QStringLiteral("Vulkan unavailable: %1").arg(error)));
    }

    RenderRequest request;
    request.outputPath = QStringLiteral("test://vulkan-title");
    request.outputFormat = QStringLiteral("preview");
    request.outputSize = outputSize;
    request.correctionsEnabled = true;
    request.clips = QVector<TimelineClip>{makeTitleClip(outputSize)};
    request.exportStartFrame = 0;
    request.exportEndFrame = 15;

    QVector<TimelineClip> orderedClips = request.clips;
    QHash<QString, editor::DecoderContext*> decoders;
    render_detail::RenderPreparedFrameQueue asyncCache;
    qint64 decodeMs = 0;
    qint64 textureMs = 0;
    qint64 compositeMs = 0;
    qint64 readbackMs = 0;
    const int framePixels = outputSize.width() * outputSize.height();
    QByteArray bgra(outputSize.width() * outputSize.height() * 4, '\0');
    AVFrame rawFrame{};
    rawFrame.format = AV_PIX_FMT_BGRA;
    rawFrame.width = outputSize.width();
    rawFrame.height = outputSize.height();
    rawFrame.data[0] = reinterpret_cast<uint8_t*>(bgra.data());
    rawFrame.linesize[0] = outputSize.width() * 4;

    render_detail::OffscreenRenderFrame rawOutput;
    QVERIFY2(renderer.renderFrameToOutput(request,
                                          0,
                                          decoders,
                                          nullptr,
                                          &asyncCache,
                                          orderedClips,
                                          &rawOutput,
                                          false),
             qPrintable(rawOutput.failureReason.isEmpty()
                            ? QStringLiteral("Offscreen Vulkan renderer failed to render first title frame for raw export readback")
                            : rawOutput.failureReason));
    QVERIFY2(renderer.copyLastFrameToBgra(&rawFrame, &readbackMs),
             "Offscreen Vulkan renderer failed to copy first export-facing BGRA title frame");
    const QImage firstRawImage(reinterpret_cast<const uchar*>(bgra.constData()),
                               outputSize.width(),
                               outputSize.height(),
                               outputSize.width() * 4,
                               QImage::Format_ARGB32);
    const QString firstRawArtifactPath =
        QDir(QStringLiteral(QT_TESTCASE_BUILDDIR)).filePath(QStringLiteral("vulkan_title_raw_bgra_first_frame_720x720.png"));
    QVERIFY2(firstRawImage.copy().save(firstRawArtifactPath),
             qPrintable(QStringLiteral("Failed to save %1").arg(firstRawArtifactPath)));
    const PixelCounts firstRawCounts = countSubtitlePixels(firstRawImage);
    QVERIFY2(firstRawCounts.brightText > framePixels * 0.00024,
             qPrintable(QStringLiteral("Expected bright title glyph pixels in first export-facing frame, got %1")
                            .arg(firstRawCounts.brightText)));

    const QImage frame = renderer.renderFrame(request,
                                              15,
                                              decoders,
                                              nullptr,
                                              &asyncCache,
                                              orderedClips,
                                              nullptr,
                                              &decodeMs,
                                              &textureMs,
                                              &compositeMs,
                                              &readbackMs,
                                              nullptr,
                                              nullptr);
    QVERIFY2(!frame.isNull(), "Offscreen Vulkan renderer returned a null title frame");
    QCOMPARE(frame.size(), outputSize);
    const QString artifactPath =
        QDir(QStringLiteral(QT_TESTCASE_BUILDDIR)).filePath(QStringLiteral("vulkan_title_render_720x720.png"));
    QVERIFY2(frame.save(artifactPath), qPrintable(QStringLiteral("Failed to save %1").arg(artifactPath)));

    const PixelCounts counts = countSubtitlePixels(frame);
    QVERIFY2(counts.brightText > framePixels * 0.00024,
             qPrintable(QStringLiteral("Expected bright title glyph pixels, got %1").arg(counts.brightText)));

    rawOutput = {};
    QVERIFY2(renderer.renderFrameToOutput(request,
                                          15,
                                          decoders,
                                          nullptr,
                                          &asyncCache,
                                          orderedClips,
                                          &rawOutput,
                                          false),
             "Offscreen Vulkan renderer failed to render title frame for raw export readback");
    QVERIFY2(renderer.copyLastFrameToBgra(&rawFrame, &readbackMs),
             "Offscreen Vulkan renderer failed to copy raw export-facing BGRA frame");
    const QImage steadyRawImage(reinterpret_cast<const uchar*>(bgra.constData()),
                                outputSize.width(),
                                outputSize.height(),
                                outputSize.width() * 4,
                                QImage::Format_ARGB32);
    const QString steadyRawArtifactPath =
        QDir(QStringLiteral(QT_TESTCASE_BUILDDIR)).filePath(QStringLiteral("vulkan_title_raw_bgra_720x720.png"));
    QVERIFY2(steadyRawImage.copy().save(steadyRawArtifactPath),
             qPrintable(QStringLiteral("Failed to save %1").arg(steadyRawArtifactPath)));
    const PixelCounts steadyRawCounts = countSubtitlePixels(steadyRawImage);
    QVERIFY2(steadyRawCounts.brightText > framePixels * 0.00024,
             qPrintable(QStringLiteral("Expected bright title glyph pixels in steady export-facing frame, got %1")
                            .arg(steadyRawCounts.brightText)));
}

void TestVulkanSubtitleRender::testOffscreenVulkanLiveTechUnityTitleMesh()
{
    const QSize outputSize(1080, 2400);
    render_detail::OffscreenVulkanRenderer renderer;
    QString error;
    if (!renderer.initialize(outputSize, &error)) {
        QSKIP(qPrintable(QStringLiteral("Vulkan unavailable: %1").arg(error)));
    }

    RenderRequest request;
    request.outputPath = QStringLiteral("test://live-tech-unity-title");
    request.outputFormat = QStringLiteral("preview");
    request.outputSize = outputSize;
    request.correctionsEnabled = true;
    request.exportStartFrame = 0;
    request.exportEndFrame = 0;
    request.clips = QVector<TimelineClip>{makeLiveTechUnityTitleClip()};

    QVector<TimelineClip> orderedClips = request.clips;
    QHash<QString, editor::DecoderContext*> decoders;
    render_detail::RenderPreparedFrameQueue asyncCache;
    qint64 decodeMs = 0;
    qint64 textureMs = 0;
    qint64 compositeMs = 0;
    qint64 readbackMs = 0;
    const QImage frame = renderer.renderFrame(request,
                                              0,
                                              decoders,
                                              nullptr,
                                              &asyncCache,
                                              orderedClips,
                                              nullptr,
                                              &decodeMs,
                                              &textureMs,
                                              &compositeMs,
                                              &readbackMs,
                                              nullptr,
                                              nullptr);
    QVERIFY2(!frame.isNull(), "Offscreen Vulkan renderer returned a null live Tech Unity title frame");
    QCOMPARE(frame.size(), outputSize);

    const QString artifactPath =
        QDir(QStringLiteral(QT_TESTCASE_BUILDDIR))
            .filePath(QStringLiteral("vulkan_live_tech_unity_title_mesh_1080x2400.png"));
    QVERIFY2(frame.save(artifactPath),
             qPrintable(QStringLiteral("Failed to save %1").arg(artifactPath)));

    const PixelCounts counts = countSubtitlePixels(frame);
    QVERIFY2(counts.brightText > outputSize.width() * outputSize.height() * 0.0004,
             qPrintable(QStringLiteral("Expected bright Tech Unity title pixels, got %1")
                            .arg(counts.brightText)));

    const QRect bounds = brightPixelBounds(frame);
    QVERIFY2(!bounds.isNull(), "Tech Unity title bright-pixel bounds should be present");
    QVERIFY2(bounds.width() > 550,
             qPrintable(QStringLiteral("Expected horizontally stretched live title bounds, got width %1")
                            .arg(bounds.width())));
    QVERIFY2(bounds.height() < 260,
             qPrintable(QStringLiteral("The live Tech Unity title should not generate tall stray mesh fragments; bounds height %1")
                            .arg(bounds.height())));

    const int components = brightComponentCount(frame, 20);
    QVERIFY2(components >= 10 && components <= 42,
             qPrintable(QStringLiteral("Unexpected bright component count %1; likely missing glyphs or stray mesh islands")
                            .arg(components)));
}

void TestVulkanSubtitleRender::testOffscreenVulkanLiveTechUnityTitleMeshCylinder()
{
    const QSize outputSize(1080, 2400);
    render_detail::OffscreenVulkanRenderer renderer;
    QString error;
    if (!renderer.initialize(outputSize, &error)) {
        QSKIP(qPrintable(QStringLiteral("Vulkan unavailable: %1").arg(error)));
    }

    RenderRequest request;
    request.outputPath = QStringLiteral("test://live-tech-unity-title-cylinder");
    request.outputFormat = QStringLiteral("preview");
    request.outputSize = outputSize;
    request.correctionsEnabled = true;
    request.exportStartFrame = 0;
    request.exportEndFrame = 0;
    request.clips = QVector<TimelineClip>{makeLiveTechUnityCylinderTitleClip()};

    QVector<TimelineClip> orderedClips = request.clips;
    QHash<QString, editor::DecoderContext*> decoders;
    render_detail::RenderPreparedFrameQueue asyncCache;
    qint64 decodeMs = 0;
    qint64 textureMs = 0;
    qint64 compositeMs = 0;
    qint64 readbackMs = 0;
    const QImage frame = renderer.renderFrame(request,
                                              0,
                                              decoders,
                                              nullptr,
                                              &asyncCache,
                                              orderedClips,
                                              nullptr,
                                              &decodeMs,
                                              &textureMs,
                                              &compositeMs,
                                              &readbackMs,
                                              nullptr,
                                              nullptr);
    QVERIFY2(!frame.isNull(), "Offscreen Vulkan renderer returned a null live Tech Unity cylinder title frame");
    QCOMPARE(frame.size(), outputSize);

    const QString artifactPath =
        QDir(QStringLiteral(QT_TESTCASE_BUILDDIR))
            .filePath(QStringLiteral("vulkan_live_tech_unity_title_mesh_cylinder_1080x2400.png"));
    QVERIFY2(frame.save(artifactPath),
             qPrintable(QStringLiteral("Failed to save %1").arg(artifactPath)));

    const PixelCounts counts = countSubtitlePixels(frame);
    QVERIFY2(counts.brightText > outputSize.width() * outputSize.height() * 0.00025,
             qPrintable(QStringLiteral("Expected bright cylinder-warped Tech Unity title pixels, got %1")
                            .arg(counts.brightText)));

    const QRect bounds = brightPixelBounds(frame);
    QVERIFY2(!bounds.isNull(), "Cylinder-warped Tech Unity title bright-pixel bounds should be present");
    QVERIFY2(bounds.width() > outputSize.width() * 0.45,
             qPrintable(QStringLiteral("Expected readable front-facing title glyphs on the cylinder backing; bounds width %1")
                            .arg(bounds.width())));
    QVERIFY2(bounds.height() < 400,
             qPrintable(QStringLiteral("Cylinder warp should not produce tall stray mesh fragments; bounds height %1")
                            .arg(bounds.height())));

    const int components = brightComponentCount(frame, 20);
    QVERIFY2(components >= 6 && components <= 46,
             qPrintable(QStringLiteral("Unexpected cylinder bright component count %1; likely missing glyphs or stray mesh islands")
                            .arg(components)));

    const double dominantSurfaceShare = blueSurfaceDominantComponentShare(frame);
    QVERIFY2(dominantSurfaceShare > 0.90,
             qPrintable(QStringLiteral("Solid cylinder background lost continuity; dominant surface share %1")
                            .arg(dominantSurfaceShare, 0, 'f', 3)));
    const double curvatureContrast = blueSurfaceCurvatureContrast(frame);
    QVERIFY2(curvatureContrast > 6.0,
             qPrintable(QStringLiteral(
                 "Cylinder shader finish must keep the center visibly brighter than its curved sides; contrast %1")
                            .arg(curvatureContrast, 0, 'f', 2)));
    const int interiorDiscontinuities = neutralInteriorDiscontinuityCount(frame);
    QVERIFY2(interiorDiscontinuities < 1000,
             qPrintable(QStringLiteral(
                 "Cylinder title contains %1 sharp neutral interior transitions; likely bevel triangles painted over caps")
                            .arg(interiorDiscontinuities)));
}

void TestVulkanSubtitleRender::testOffscreenVulkanSpinningTitleReusesCanonicalMesh()
{
    const QSize outputSize(1080, 2400);
    render_detail::OffscreenVulkanRenderer renderer;
    QString error;
    if (!renderer.initialize(outputSize, &error)) {
        QSKIP(qPrintable(QStringLiteral("Vulkan unavailable: %1").arg(error)));
    }

    TimelineClip clip = makeLiveTechUnityCylinderTitleClip();
    clip.titleKeyframes.first().hideReverseFacing = true;
    RenderRequest request;
    request.outputPath = QStringLiteral("test://spinning-title-cache");
    request.outputFormat = QStringLiteral("preview");
    request.outputSize = outputSize;
    request.correctionsEnabled = true;
    request.exportStartFrame = 0;
    request.exportEndFrame = 0;

    QHash<QString, editor::DecoderContext*> decoders;
    render_detail::RenderPreparedFrameQueue asyncCache;
    qint64 decodeMs = 0;
    qint64 textureMs = 0;
    qint64 compositeMs = 0;
    qint64 readbackMs = 0;
    QVector<QByteArray> frameHashes;
    const QVector<qreal> phases{0.0, -90.0, -180.0, -270.0, -360.0};
    const QVector<qreal> radii{0.72, 0.84, 0.96, 1.08, 0.72};
    quint64 rebuildsAfterFirstFrame = 0;
    quint64 hitsAfterFirstFrame = 0;
    for (int index = 0; index < phases.size(); ++index) {
        clip.transformKeyframes.first().surfacePhase = phases.at(index);
        clip.transformKeyframes.first().surfaceRadius = radii.at(index);
        clip.transformKeyframes.first().surfaceAmount = M_PI * radii.at(index);
        request.clips = {clip};
        const QVector<TimelineClip> orderedClips = request.clips;
        const QImage frame = renderer.renderFrame(request,
                                                  0,
                                                  decoders,
                                                  nullptr,
                                                  &asyncCache,
                                                  orderedClips,
                                                  nullptr,
                                                  &decodeMs,
                                                  &textureMs,
                                                  &compositeMs,
                                                  &readbackMs,
                                                  nullptr,
                                                  nullptr);
        QVERIFY2(!frame.isNull(),
                 qPrintable(QStringLiteral("Spinning title frame at phase %1 is null")
                                .arg(phases.at(index))));
        QVERIFY2(countSubtitlePixels(frame).brightText >
                     outputSize.width() * outputSize.height() * 0.00018,
                 qPrintable(QStringLiteral("Spinning title disappeared at phase %1")
                                .arg(phases.at(index))));
        frameHashes.push_back(QCryptographicHash::hash(
            QByteArray(reinterpret_cast<const char*>(frame.constBits()),
                       static_cast<qsizetype>(frame.sizeInBytes())),
            QCryptographicHash::Sha256));
        const VulkanTitleMeshCacheStats stats = renderer.titleMeshCacheStats();
        if (index == 0) {
            QVERIFY2(stats.rebuildCount > 0,
                     "The first title frame must populate the canonical mesh cache");
            rebuildsAfterFirstFrame = stats.rebuildCount;
            hitsAfterFirstFrame = stats.hitCount;
        } else {
            QCOMPARE(stats.rebuildCount, rebuildsAfterFirstFrame);
        }
    }

    const VulkanTitleMeshCacheStats finalStats = renderer.titleMeshCacheStats();
    QVERIFY2(finalStats.hitCount >= hitsAfterFirstFrame + 8,
             "Each later phase/amount/radius must reuse both title and 360-degree background meshes");
    QVERIFY2(finalStats.evictionCount == 0,
             "One full title revolution must not evict canonical meshes");
    QVERIFY2(frameHashes.at(0) != frameHashes.at(1) &&
                 frameHashes.at(1) != frameHashes.at(2) &&
                 frameHashes.at(2) != frameHashes.at(3),
             "Shader-driven surface phase must visibly rotate the cached title mesh");
}

void TestVulkanSubtitleRender::testOffscreenVulkanOverlappingTitlesRemainIndependent()
{
    const QSize outputSize(1080, 2400);
    render_detail::OffscreenVulkanRenderer renderer;
    QString error;
    if (!renderer.initialize(outputSize, &error)) {
        QSKIP(qPrintable(QStringLiteral("Vulkan unavailable: %1").arg(error)));
    }

    TimelineClip persistent = makeLiveTechUnityCylinderTitleClip();
    persistent.id = QStringLiteral("persistent-tech-unity-title");
    persistent.titleKeyframes.first().windowColor = QColor(QStringLiteral("#002a61"));
    persistent.titleKeyframes.first().hideReverseFacing = true;

    TimelineClip flyIn = makeLiveTechUnityCylinderTitleClip();
    flyIn.id = QStringLiteral("speaker-fly-in-title");
    flyIn.label = QStringLiteral("Speaker fly-in title");
    flyIn.titleKeyframes.first().text = QStringLiteral("Ken Burton");
    flyIn.titleKeyframes.first().fontSize = 62.0;
    flyIn.titleKeyframes.first().translationY = 260.0;
    flyIn.titleKeyframes.first().windowColor = QColor(QStringLiteral("#7a1018"));
    flyIn.titleKeyframes.first().windowPadding = 14.0;
    flyIn.titleKeyframes.first().vulkan3DMeshQuality = 3.0;
    flyIn.titleKeyframes.first().hideReverseFacing = true;
    flyIn.transformKeyframes.first().surfaceAmount = 1.1;
    flyIn.transformKeyframes.first().surfaceRadius = 0.82;
    flyIn.transformKeyframes.first().surfaceSegments = 64.0;

    RenderRequest request;
    request.outputPath = QStringLiteral("test://overlapping-title-isolation");
    request.outputFormat = QStringLiteral("preview");
    request.outputSize = outputSize;
    request.correctionsEnabled = true;
    request.exportStartFrame = 0;
    request.exportEndFrame = 0;
    request.clips = {persistent, flyIn};

    const QVector<TimelineClip> orderedClips = request.clips;
    QHash<QString, editor::DecoderContext*> decoders;
    render_detail::RenderPreparedFrameQueue asyncCache;
    qint64 decodeMs = 0;
    qint64 textureMs = 0;
    qint64 compositeMs = 0;
    qint64 readbackMs = 0;
    const QImage frame = renderer.renderFrame(request,
                                              0,
                                              decoders,
                                              nullptr,
                                              &asyncCache,
                                              orderedClips,
                                              nullptr,
                                              &decodeMs,
                                              &textureMs,
                                              &compositeMs,
                                              &readbackMs,
                                              nullptr,
                                              nullptr);
    QVERIFY2(!frame.isNull(), "Overlapping title render returned a null frame");
    QVERIFY2(dominantColorPixelCount(frame, 2) > 10000,
             "The persistent blue Tech Unity title was suppressed by the fly-in title");
    QVERIFY2(dominantColorPixelCount(frame, 0) > 10000,
             "The red speaker fly-in title was suppressed by the persistent title");

    const VulkanTitleMeshCacheStats stats = renderer.titleMeshCacheStats();
    QVERIFY2(stats.entryCount >= 4,
             "Overlapping titles must retain distinct text and background mesh buffers");
    QVERIFY2(stats.evictionCount == 0,
             "Two simultaneous titles must not evict one another's mesh buffers");
}

void TestVulkanSubtitleRender::testOffscreenVulkanTitleBannerAcceptanceArtifact()
{
    const QString bannerPath = qEnvironmentVariable("JCUT_TEST_TITLE_BANNER").trimmed();
    if (bannerPath.isEmpty()) {
        QSKIP("Set JCUT_TEST_TITLE_BANNER to generate the supplied-banner acceptance artifact");
    }
    QVERIFY2(QFileInfo::exists(bannerPath), qPrintable(QStringLiteral("Missing banner: %1").arg(bannerPath)));

    const QSize outputSize(1080, 2400);
    render_detail::OffscreenVulkanRenderer renderer;
    QString error;
    if (!renderer.initialize(outputSize, &error)) {
        QSKIP(qPrintable(QStringLiteral("Vulkan unavailable: %1").arg(error)));
    }

    TimelineClip clip = makeLiveTechUnityCylinderTitleClip();
    auto& title = clip.titleKeyframes.first();
    title.logoPath = bannerPath;
    title.logoAfterTextArcFit = true;
    title.logoArcPaddingDegrees = 6.0;
    title.logoScale = 0.7;
    title.hideReverseFacing = true;
    title.color = QColor(QStringLiteral("#ffffff"));
    title.windowColor = QColor(QStringLiteral("#002a61"));
    clip.transformKeyframes.first().surfacePhase = 180.0;

    RenderRequest request;
    request.outputPath = QStringLiteral("test://title-banner-acceptance");
    request.outputFormat = QStringLiteral("preview");
    request.outputSize = outputSize;
    request.correctionsEnabled = true;
    request.exportStartFrame = 0;
    request.exportEndFrame = 0;
    request.clips = {clip};

    QVector<TimelineClip> orderedClips = request.clips;
    QHash<QString, editor::DecoderContext*> decoders;
    render_detail::RenderPreparedFrameQueue asyncCache;
    qint64 decodeMs = 0;
    qint64 textureMs = 0;
    qint64 compositeMs = 0;
    qint64 readbackMs = 0;
    const QImage frame = renderer.renderFrame(request,
                                              0,
                                              decoders,
                                              nullptr,
                                              &asyncCache,
                                              orderedClips,
                                              nullptr,
                                              &decodeMs,
                                              &textureMs,
                                              &compositeMs,
                                              &readbackMs,
                                              nullptr,
                                              nullptr);
    QVERIFY2(!frame.isNull(), "Offscreen Vulkan renderer returned a null banner frame");
    const QString artifactPath = QDir(QStringLiteral(QT_TESTCASE_BUILDDIR))
        .filePath(QStringLiteral("vulkan_title_banner_acceptance_1080x2400.png"));
    QVERIFY2(frame.save(artifactPath), qPrintable(QStringLiteral("Failed to save %1").arg(artifactPath)));
    QVERIFY2(countSubtitlePixels(frame).brightText > outputSize.width() * outputSize.height() * 0.0004,
             "Expected visible white title or banner pixels in the acceptance artifact");
}

void TestVulkanSubtitleRender::testOffscreenVulkanCylinderTitleFrontSurvivesSubjectMask()
{
    const QSize outputSize(720, 1600);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString backgroundPath = dir.filePath(QStringLiteral("background.png"));
    const QString subjectPath = dir.filePath(QStringLiteral("subject.png"));
    QImage background(72, 160, QImage::Format_RGBA8888);
    background.fill(QColor(20, 30, 45, 255));
    QImage subject(72, 160, QImage::Format_RGBA8888);
    subject.fill(QColor(210, 35, 35, 255));
    QVERIFY(background.save(backgroundPath));
    QVERIFY(subject.save(subjectPath));

    const QString maskDir = dir.filePath(QStringLiteral("subject_manual_alpha"));
    QVERIFY(QDir().mkpath(maskDir));
    QImage mask(256, 256, QImage::Format_Grayscale8);
    mask.fill(255);
    QVERIFY(mask.save(QDir(maskDir).filePath(QStringLiteral("frame_000001.png"))));

    TimelineClip backgroundClip = makeImageClip(backgroundPath);
    backgroundClip.id = QStringLiteral("depth-split-background");
    backgroundClip.zLevel = 0;
    backgroundClip.zLevelUserSet = true;

    TimelineClip sourceClip = makeImageClip(subjectPath);
    sourceClip.id = QStringLiteral("depth-split-subject");
    sourceClip.mediaType = ClipMediaType::Video;
    sourceClip.videoEnabled = false;
    sourceClip.maskEnabled = true;
    sourceClip.maskFramesDir = maskDir;
    sourceClip.zLevel = 600;
    sourceClip.zLevelUserSet = true;

    TimelineClip markerClip = sourceClip;
    markerClip.id = QStringLiteral("depth-split-mask");
    markerClip.clipRole = ClipRole::MaskMatte;
    markerClip.linkedSourceClipId = sourceClip.id;
    markerClip.videoEnabled = true;
    markerClip.locked = true;
    markerClip.sourceTransformLocked = true;
    markerClip.maskForegroundLayerEnabled = false;
    markerClip.zLevel = 700;
    markerClip.zLevelUserSet = true;

    TimelineClip titleClip = makeLiveTechUnityCylinderTitleClip();
    titleClip.titleKeyframes.first().translationY = 0.0;
    titleClip.zLevel = 900;
    titleClip.zLevelUserSet = true;

    QImage loadedMask;
    QTRY_VERIFY_WITH_TIMEOUT(
        !(loadedMask = rawClipMaskImage(markerClip, 0)).isNull(),
        3000);

    render_detail::OffscreenVulkanRenderer renderer;
    QString error;
    if (!renderer.initialize(outputSize, &error)) {
        QSKIP(qPrintable(QStringLiteral("Vulkan unavailable: %1").arg(error)));
    }

    RenderRequest request;
    request.outputPath = QStringLiteral("test://vulkan-cylinder-title-depth-split");
    request.outputFormat = QStringLiteral("preview");
    request.outputSize = outputSize;
    request.correctionsEnabled = true;
    request.exportStartFrame = 0;
    request.exportEndFrame = 0;
    request.clips = {backgroundClip, sourceClip, markerClip, titleClip};

    QVector<TimelineClip> orderedClips = request.clips;
    QHash<QString, editor::DecoderContext*> decoders;
    render_detail::RenderPreparedFrameQueue asyncCache;
    qint64 decodeMs = 0;
    qint64 textureMs = 0;
    qint64 compositeMs = 0;
    qint64 readbackMs = 0;
    const QImage frame = renderer.renderFrame(
        request, 0, decoders, nullptr, &asyncCache, orderedClips, nullptr,
        &decodeMs, &textureMs, &compositeMs, &readbackMs, nullptr, nullptr);

    const QImage repeatedFrame = renderer.renderFrame(
        request, 0, decoders, nullptr, &asyncCache, orderedClips, nullptr,
        &decodeMs, &textureMs, &compositeMs, &readbackMs, nullptr, nullptr);

    QVERIFY2(!frame.isNull(),
             "Offscreen Vulkan renderer failed to render the masked cylinder title fixture");
    QVERIFY2(!repeatedFrame.isNull(),
             "Offscreen Vulkan renderer failed to repeat the masked cylinder title fixture");
    const auto frameHash = [](const QImage& image) {
        return QCryptographicHash::hash(
            QByteArray(reinterpret_cast<const char*>(image.constBits()),
                       static_cast<qsizetype>(image.sizeInBytes())),
            QCryptographicHash::Sha256);
    };
    QCOMPARE(frameHash(repeatedFrame), frameHash(frame));
    const QString artifactPath =
        QDir(QStringLiteral(QT_TESTCASE_BUILDDIR))
            .filePath(QStringLiteral("vulkan_cylinder_title_depth_split.png"));
    QVERIFY2(frame.save(artifactPath),
             qPrintable(QStringLiteral("Failed to save %1").arg(artifactPath)));

    const QColor subjectPixel = frame.pixelColor(frame.width() / 2,
                                                  frame.height() * 4 / 5);
    QVERIFY2(subjectPixel.red() > 170 && subjectPixel.green() < 80,
             "the full-frame subject mask must composite between title depth passes");
    const PixelCounts counts = countSubtitlePixels(frame);
    QVERIFY2(counts.brightText > 300,
             qPrintable(QStringLiteral(
                 "front-facing cylinder glyphs disappeared behind the subject mask; bright pixels %1")
                            .arg(counts.brightText)));
}

void TestVulkanSubtitleRender::testOffscreenVulkanImageTextureOrientation()
{
    const QSize outputSize(720, 720);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = dir.filePath(QStringLiteral("orientation.png"));
    QVERIFY2(writeOrientationImage(imagePath), "Failed to write Vulkan orientation image fixture");

    render_detail::OffscreenVulkanRenderer renderer;
    QString error;
    if (!renderer.initialize(outputSize, &error)) {
        QSKIP(qPrintable(QStringLiteral("Vulkan unavailable: %1").arg(error)));
    }

    RenderRequest request;
    request.outputPath = QStringLiteral("test://vulkan-image-orientation");
    request.outputFormat = QStringLiteral("preview");
    request.outputSize = outputSize;
    request.correctionsEnabled = true;
    request.clips = QVector<TimelineClip>{makeImageClip(imagePath)};
    request.exportStartFrame = 15;
    request.exportEndFrame = 15;

    QVector<TimelineClip> orderedClips = request.clips;
    QHash<QString, editor::DecoderContext*> decoders;
    render_detail::RenderPreparedFrameQueue asyncCache;
    qint64 decodeMs = 0;
    qint64 textureMs = 0;
    qint64 compositeMs = 0;
    qint64 readbackMs = 0;
    render_detail::OffscreenRenderFrame output;
    QVERIFY2(renderer.renderFrameToOutput(request,
                                          15,
                                          decoders,
                                          nullptr,
                                          &asyncCache,
                                          orderedClips,
                                          &output,
                                          true,
                                          nullptr,
                                          &decodeMs,
                                          &textureMs,
                                          &compositeMs,
                                          &readbackMs),
             "Offscreen Vulkan renderer failed to render image orientation frame");

    QByteArray bgra(outputSize.width() * outputSize.height() * 4, '\0');
    AVFrame rawFrame{};
    rawFrame.format = AV_PIX_FMT_BGRA;
    rawFrame.width = outputSize.width();
    rawFrame.height = outputSize.height();
    rawFrame.data[0] = reinterpret_cast<uint8_t*>(bgra.data());
    rawFrame.linesize[0] = outputSize.width() * 4;
    QVERIFY2(renderer.copyLastFrameToBgra(&rawFrame, &readbackMs),
             "Offscreen Vulkan renderer failed to copy raw image orientation BGRA frame");

    QImage rawImage(reinterpret_cast<const uchar*>(bgra.constData()),
                    outputSize.width(),
                    outputSize.height(),
                    outputSize.width() * 4,
                    QImage::Format_ARGB32);
    const QString rawArtifactPath =
        QDir(QStringLiteral(QT_TESTCASE_BUILDDIR)).filePath(QStringLiteral("vulkan_image_raw_bgra_720x720.png"));
    QVERIFY2(rawImage.copy().save(rawArtifactPath),
             qPrintable(QStringLiteral("Failed to save %1").arg(rawArtifactPath)));

    const QColor top = rawImage.pixelColor(outputSize.width() / 2, outputSize.height() / 4);
    const QColor bottom = rawImage.pixelColor(outputSize.width() / 2, (outputSize.height() * 3) / 4);
    QVERIFY2(top.red() > top.blue() + 80,
             qPrintable(QStringLiteral("Expected red top half, got rgb=(%1,%2,%3)")
                            .arg(top.red()).arg(top.green()).arg(top.blue())));
    QVERIFY2(bottom.blue() > bottom.red() + 80,
             qPrintable(QStringLiteral("Expected blue bottom half, got rgb=(%1,%2,%3)")
                            .arg(bottom.red()).arg(bottom.green()).arg(bottom.blue())));
}

void TestVulkanSubtitleRender::testOffscreenVulkanTickerPresetDrawsRepeatedImagePixels()
{
    const QSize outputSize(256, 256);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = dir.filePath(QStringLiteral("ticker_logo.png"));
    QImage logo(32, 16, QImage::Format_RGBA8888);
    logo.fill(QColor(235, 24, 24, 255));
    QVERIFY2(logo.save(imagePath), "Failed to write ticker logo fixture");

    render_detail::OffscreenVulkanRenderer renderer;
    QString error;
    if (!renderer.initialize(outputSize, &error)) {
        QSKIP(qPrintable(QStringLiteral("Vulkan unavailable: %1").arg(error)));
    }

    TimelineClip clip = makeImageClip(imagePath);
    clip.effectPreset = ClipEffectPreset::NewsLogoTicker;
    clip.effectRows = 8;
    clip.effectSpeed = 0.0;
    clip.effectScale = 1.0;
    clip.effectAlternateDirection = true;

    RenderRequest request;
    request.outputPath = QStringLiteral("test://vulkan-ticker-preset");
    request.outputFormat = QStringLiteral("preview");
    request.outputSize = outputSize;
    request.correctionsEnabled = true;
    request.clips = QVector<TimelineClip>{clip};
    request.exportStartFrame = 0;
    request.exportEndFrame = 0;

    QVector<TimelineClip> orderedClips = request.clips;
    QHash<QString, editor::DecoderContext*> decoders;
    render_detail::RenderPreparedFrameQueue asyncCache;
    qint64 decodeMs = 0;
    qint64 textureMs = 0;
    qint64 compositeMs = 0;
    qint64 readbackMs = 0;
    render_detail::OffscreenRenderFrame output;
    QVERIFY2(renderer.renderFrameToOutput(request,
                                          0,
                                          decoders,
                                          nullptr,
                                          &asyncCache,
                                          orderedClips,
                                          &output,
                                          true,
                                          nullptr,
                                          &decodeMs,
                                          &textureMs,
                                          &compositeMs,
                                          &readbackMs),
             "Offscreen Vulkan renderer failed to render ticker preset frame");

    QByteArray bgra(outputSize.width() * outputSize.height() * 4, '\0');
    AVFrame rawFrame{};
    rawFrame.format = AV_PIX_FMT_BGRA;
    rawFrame.width = outputSize.width();
    rawFrame.height = outputSize.height();
    rawFrame.data[0] = reinterpret_cast<uint8_t*>(bgra.data());
    rawFrame.linesize[0] = outputSize.width() * 4;
    QVERIFY2(renderer.copyLastFrameToBgra(&rawFrame, &readbackMs),
             "Offscreen Vulkan renderer failed to copy ticker preset BGRA frame");

    QImage rawImage(reinterpret_cast<const uchar*>(bgra.constData()),
                    outputSize.width(),
                    outputSize.height(),
                    outputSize.width() * 4,
                    QImage::Format_ARGB32);

    int rowsWithLogoPixels = 0;
    const int rowHeight = outputSize.height() / clip.effectRows;
    for (int row = 0; row < clip.effectRows; ++row) {
        int redPixels = 0;
        const int y0 = row * rowHeight;
        const int y1 = qMin(outputSize.height(), y0 + rowHeight);
        for (int y = y0; y < y1; ++y) {
            for (int x = 0; x < outputSize.width(); ++x) {
                const QColor c = rawImage.pixelColor(x, y);
                if (c.red() > 180 && c.green() < 80 && c.blue() < 80) {
                    ++redPixels;
                }
            }
        }
        if (redPixels > 80) {
            ++rowsWithLogoPixels;
        }
    }

    QVERIFY2(rowsWithLogoPixels >= 6,
             qPrintable(QStringLiteral("Expected ticker logo pixels across rows, got %1 rows")
                            .arg(rowsWithLogoPixels)));
}

void TestVulkanSubtitleRender::testOffscreenVulkanContinuousMaskOpacityAndShadow()
{
    const QSize outputSize(128, 128);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString backgroundPath = dir.filePath(QStringLiteral("background.png"));
    const QString subjectPath = dir.filePath(QStringLiteral("subject.png"));
    QImage background(64, 64, QImage::Format_RGBA8888);
    background.fill(QColor(255, 255, 255, 255));
    QImage subject(64, 64, QImage::Format_RGBA8888);
    subject.fill(QColor(240, 32, 32, 255));
    QVERIFY(background.save(backgroundPath));
    QVERIFY(subject.save(subjectPath));

    const QString maskDir = dir.filePath(QStringLiteral("subject_manual_alpha"));
    QVERIFY(QDir().mkpath(maskDir));
    // Keep the raw mask larger than the output so this exercises fence-safe
    // staging growth and Vulkan mask preparation rather than a CPU resize.
    QImage mask(256, 256, QImage::Format_Grayscale8);
    mask.fill(0);
    for (int y = 64; y < 128; ++y) {
        uchar* row = mask.scanLine(y);
        for (int x = 64; x < 96; ++x) row[x] = 255;
        for (int x = 96; x < 128; ++x) row[x] = 128;
    }
    QVERIFY(mask.save(QDir(maskDir).filePath(QStringLiteral("frame_000001.png"))));

    TimelineClip backgroundClip = makeImageClip(backgroundPath);
    backgroundClip.id = QStringLiteral("mask-shadow-background");
    backgroundClip.trackIndex = 0;
    TimelineClip sourceClip = makeImageClip(subjectPath);
    sourceClip.id = QStringLiteral("mask-shadow-source");
    // MaskMatte children are valid only beneath video-role media parents.
    // The PNG is a deterministic single-frame decode fixture for that role.
    sourceClip.mediaType = ClipMediaType::Video;
    sourceClip.trackIndex = 1;
    sourceClip.videoEnabled = false;
    sourceClip.maskEnabled = true;
    sourceClip.maskFramesDir = maskDir;
    sourceClip.maskForegroundLayerEnabled = true;
    sourceClip.maskOpacity = 0.5;
    sourceClip.maskDropShadowEnabled = true;
    sourceClip.maskDropShadowRadius = 0.0;
    sourceClip.maskDropShadowOffsetX = 24.0;
    sourceClip.maskDropShadowOffsetY = 0.0;
    sourceClip.maskDropShadowOpacity = 0.8;
    TimelineClip markerClip = sourceClip;
    markerClip.id = QStringLiteral("mask-shadow-marker");
    markerClip.clipRole = ClipRole::MaskMatte;
    markerClip.linkedSourceClipId = sourceClip.id;
    markerClip.locked = true;
    markerClip.sourceTransformLocked = true;
    markerClip.videoEnabled = true;
    markerClip.maskForegroundLayerEnabled = false;
    markerClip.trackIndex = 2;
    TimelineClip::CorrectionPolygon correction;
    correction.pointsNormalized = {
        {0.38, 0.27}, {0.41, 0.27}, {0.41, 0.38}, {0.38, 0.38}};
    markerClip.correctionPolygons = {correction};
    QImage loadedMask;
    QTRY_VERIFY_WITH_TIMEOUT(
        !(loadedMask = rawClipMaskImage(markerClip, 0)).isNull(),
        3000);

    render_detail::OffscreenVulkanRenderer renderer;
    QString error;
    if (!renderer.initialize(outputSize, &error)) {
        QSKIP(qPrintable(QStringLiteral("Vulkan unavailable: %1").arg(error)));
    }
    RenderRequest request;
    request.outputPath = QStringLiteral("test://vulkan-continuous-mask-shadow");
    request.outputFormat = QStringLiteral("preview");
    request.outputSize = outputSize;
    request.correctionsEnabled = true;
    request.clips = QVector<TimelineClip>{backgroundClip, markerClip, sourceClip};
    request.exportStartFrame = 0;
    request.exportEndFrame = 0;

    QVector<TimelineClip> orderedClips = request.clips;
    QHash<QString, editor::DecoderContext*> decoders;
    render_detail::RenderPreparedFrameQueue asyncCache;
    qint64 decodeMs = 0;
    qint64 textureMs = 0;
    qint64 compositeMs = 0;
    qint64 readbackMs = 0;
    render_detail::OffscreenRenderFrame output;
    QVERIFY2(renderer.renderFrameToOutput(request, 0, decoders, nullptr, &asyncCache,
                                          orderedClips, &output, true, nullptr,
                                          &decodeMs, &textureMs, &compositeMs, &readbackMs),
             "Offscreen Vulkan renderer failed to render continuous mask fixture");

    QByteArray bgra(outputSize.width() * outputSize.height() * 4, '\0');
    AVFrame rawFrame{};
    rawFrame.format = AV_PIX_FMT_BGRA;
    rawFrame.width = outputSize.width();
    rawFrame.height = outputSize.height();
    rawFrame.data[0] = reinterpret_cast<uint8_t*>(bgra.data());
    rawFrame.linesize[0] = outputSize.width() * 4;
    QVERIFY(renderer.copyLastFrameToBgra(&rawFrame, &readbackMs));
    QImage rendered(reinterpret_cast<const uchar*>(bgra.constData()),
                    outputSize.width(), outputSize.height(), outputSize.width() * 4,
                    QImage::Format_ARGB32);

    const QColor backgroundPixel = rendered.pixelColor(8, 8);
    const QColor foregroundPixel = rendered.pixelColor(40, 40);
    const QColor correctionPixel = rendered.pixelColor(50, 40);
    const QColor softAlphaPixel = rendered.pixelColor(54, 40);
    const QColor shadowPixel = rendered.pixelColor(68, 40);
    QVERIFY2(backgroundPixel.red() > 245 && backgroundPixel.green() > 245,
             "unmasked background must remain white");
    QVERIFY2(foregroundPixel.red() > 230 &&
                 foregroundPixel.green() > 100 && foregroundPixel.green() < 180,
             qPrintable(QStringLiteral("mask opacity did not blend foreground: %1,%2,%3")
                            .arg(foregroundPixel.red()).arg(foregroundPixel.green())
                            .arg(foregroundPixel.blue())));
    QVERIFY2(correctionPixel.red() > 245 &&
                 correctionPixel.green() > 245 &&
                 correctionPixel.blue() > 245,
             qPrintable(QStringLiteral(
                            "GPU correction polygon did not erase the mask: %1,%2,%3")
                            .arg(correctionPixel.red())
                            .arg(correctionPixel.green())
                            .arg(correctionPixel.blue())));
    QVERIFY2(softAlphaPixel.red() > 235 &&
                 softAlphaPixel.green() > 175 && softAlphaPixel.green() < 225,
             qPrintable(QStringLiteral("continuous alpha was quantized: %1,%2,%3")
                            .arg(softAlphaPixel.red()).arg(softAlphaPixel.green())
                            .arg(softAlphaPixel.blue())));
    QVERIFY2(shadowPixel.red() > 110 && shadowPixel.red() < 200 &&
                 qAbs(shadowPixel.red() - shadowPixel.green()) < 6,
             qPrintable(QStringLiteral("mask shadow was not composited: %1,%2,%3")
                            .arg(shadowPixel.red()).arg(shadowPixel.green())
                            .arg(shadowPixel.blue())));
}

QTEST_MAIN(TestVulkanSubtitleRender)
#include "test_vulkan_subtitle_render.moc"
