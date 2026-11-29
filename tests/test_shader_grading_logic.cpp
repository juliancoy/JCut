#include <QtTest/QtTest>

#include "../editor_shared_effects.h"
#include "../frame_handle.h"
#include "../render_vulkan_shared.h"
#include "../visual_effects_shader.h"
#include "../vulkan_staging_flush_range.h"
#include "../vulkan_resources.h"
#include "mask_sidecar_test_utils.h"

#include <QRegularExpression>
#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QTemporaryDir>

#include <array>

namespace {

QString readSourceText(const QString& relativePath)
{
    QFile file(QStringLiteral(JCUT_SOURCE_DIR "/") + relativePath);
    return file.open(QIODevice::ReadOnly)
        ? QString::fromUtf8(file.readAll())
        : QString();
}

} // namespace

class TestShaderGradingLogic : public QObject {
    Q_OBJECT

private slots:
    void testGlShaderUsesSafePowForMidtones();
    void testGlShaderAppliesLumaCurveAsLumaScale();
    void testGlShaderRecomputesLuminanceBeforeSaturation();
    void testVulkanShaderUsesSafePowForMidtones();
    void testVulkanShaderAppliesLumaCurveAsLumaScale();
    void testVulkanShaderHasSeparateMaskCurveLut();
    void testVulkanShaderDesaturatesMaskFeatherEdgeOnGpu();
    void testVulkanShaderRejectsEmptyMaskFragmentsBeforeSourceWork();
    void testVulkanMaskPreprocessShadersExist();
    void testVulkanMaskPrepareUsesBilinearResampling();
    void testVulkanMaskPrepareUsesMotionTolerantTemporalMedian();
    void testVulkanMaskUploadUsesR8Planes();
    void testVulkanMaskMorphShaderUsesMinMax();
    void testVulkanMaskBlurShaderIsSeparable();
    void testVulkanRenderersLoadRawMasksForGpuPreprocess();
    void testVulkanMaskUploadCacheUsesStableSemanticIdentity();
    void testVulkanSourceImportCacheUsesStableFrameOwnership();
    void testVulkanMaskComputeUsesDescriptorRings();
    void testVulkanStagingFlushRangeUsesNonCoherentAtomAlignment();
    void testVulkanShaderRecomputesLuminanceBeforeSaturation();
    void testNv12HandoffShaderStoresCanonicalRgba();
    void testCpuLumaCurvePreservesChroma();
    void testCpuMaskCurveGradesOnlyMaskedPixels();
    void testCpuMaskMatteCompositesOpacityAndShadow();
    void testDecodeOrdinalMaskWithoutFrameMapFailsClosed();
};

void TestShaderGradingLogic::testGlShaderUsesSafePowForMidtones()
{
    const QString shader = QString::fromUtf8(editor::visualEffectsFragmentShaderSource());
    QVERIFY2(shader.contains(QStringLiteral("pow(max(rgb, vec3(0.0))")),
             "GL shader must clamp RGB non-negative before pow for midtone gamma.");
}

void TestShaderGradingLogic::testGlShaderAppliesLumaCurveAsLumaScale()
{
    const QString shader = QString::fromUtf8(editor::visualEffectsFragmentShaderSource());
    QVERIFY2(shader.contains(QStringLiteral("float curveLuma = dot(rgb, vec3(0.2126, 0.7152, 0.0722));")),
             "GL shader must compute luminance after RGB curves.");
    QVERIFY2(shader.contains(QStringLiteral("rgb *= remappedLuma / curveLuma;")),
             "GL shader must preserve chroma when applying the Brightness/Luma curve.");
    QVERIFY2(!shader.contains(QStringLiteral("rr = texture2D(u_curve_lut, vec2(clamp(rr")),
             "GL shader must not apply the luma curve independently to each RGB channel.");
}

void TestShaderGradingLogic::testGlShaderRecomputesLuminanceBeforeSaturation()
{
    const QString shader = QString::fromUtf8(editor::visualEffectsFragmentShaderSource());
    const QString contrastLine =
        QStringLiteral("rgb = ((rgb - 0.5) * u_contrast) + 0.5 + vec3(u_brightness);");
    const QString lumaRefresh =
        QStringLiteral("luminance = dot(rgb, vec3(0.2126, 0.7152, 0.0722));");
    const QString satMix = QStringLiteral("rgb = mix(vec3(luminance), rgb, u_saturation);");

    const int contrastPos = shader.indexOf(contrastLine);
    const int lumaPos = shader.indexOf(lumaRefresh, contrastPos);
    const int satPos = shader.indexOf(satMix, contrastPos);
    QVERIFY2(contrastPos >= 0, "GL shader contrast/brightness stage not found.");
    QVERIFY2(lumaPos > contrastPos, "GL shader must recompute luminance after contrast/brightness.");
    QVERIFY2(satPos > lumaPos, "GL shader saturation mix must use refreshed luminance.");
}

void TestShaderGradingLogic::testVulkanShaderUsesSafePowForMidtones()
{
    const QString shader = QString::fromUtf8(editor::visualEffectsFragmentShaderSourceVulkan());
    QVERIFY2(shader.contains(QStringLiteral("pow(max(rgb, vec3(0.0))")),
             "Vulkan shader must clamp RGB non-negative before pow for midtone gamma.");
}

void TestShaderGradingLogic::testVulkanShaderAppliesLumaCurveAsLumaScale()
{
    const QString shader = QString::fromUtf8(editor::visualEffectsFragmentShaderSourceVulkan());
    QVERIFY2(shader.contains(QStringLiteral("float curveLuma = dot(rgb, vec3(0.2126, 0.7152, 0.0722));")),
             "Vulkan shader must compute luminance after RGB curves.");
    QVERIFY2(shader.contains(QStringLiteral("rgb *= remappedLuma / curveLuma;")),
             "Vulkan shader must preserve chroma when applying the Brightness/Luma curve.");
    QVERIFY2(!shader.contains(QStringLiteral("rr = texture(u_curve_lut, vec2(clamp(rr")),
             "Vulkan shader must not apply the luma curve independently to each RGB channel.");
}

void TestShaderGradingLogic::testVulkanShaderHasSeparateMaskCurveLut()
{
    QFile shaderFile(QStringLiteral(JCUT_SOURCE_DIR "/shaders/vulkan/effects.frag"));
    QVERIFY2(shaderFile.open(QIODevice::ReadOnly), "Unable to open Vulkan effects shader.");
    const QString shader = QString::fromUtf8(shaderFile.readAll());

    QVERIFY2(shader.contains(QStringLiteral("layout(set = 0, binding = 3) uniform sampler2D u_mask_curve_lut;")),
             "Vulkan effects shader must bind a separate mask grade curve LUT.");
    QVERIFY2(shader.contains(QStringLiteral("texture(u_mask_curve_lut")),
             "Vulkan effects shader must sample the separate mask grade curve LUT.");
    QVERIFY2(shader.contains(QStringLiteral("bool maskCurveEnabled = maskOverlay && pc.u_midtones.a < -0.5;")),
             "Mask grade pass must explicitly select the mask curve LUT.");
}

void TestShaderGradingLogic::testVulkanShaderDesaturatesMaskFeatherEdgeOnGpu()
{
    QFile shaderFile(QStringLiteral(JCUT_SOURCE_DIR "/shaders/vulkan/effects.frag"));
    QVERIFY2(shaderFile.open(QIODevice::ReadOnly), "Unable to open Vulkan effects shader.");
    const QString shader = QString::fromUtf8(shaderFile.readAll());

    QVERIFY2(shader.contains(QStringLiteral("float amount = clamp(frame.effectParams.x, 0.0, 1.0);")),
             "Vulkan mask shader must receive edge grayscale parameters through GPU frame uniforms.");
    QVERIFY2(shader.contains(QStringLiteral("float width = clamp(frame.effectParams.y, 0.001, 2.0);")),
             "Vulkan mask shader must allow wide edge grayscale bands through GPU frame uniforms.");
    QVERIFY2(shader.contains(QStringLiteral("float maskEdgeWeight(float maskValue)")),
             "Vulkan mask shader must compute a grayscale weight from the softened alpha edge.");
    QVERIFY2(shader.contains(QStringLiteral("rgb = mix(rgb, vec3(lumaOf(rgb)), edgeGray);")),
             "Vulkan mask shader must desaturate only the feathered mask edge before compositing.");
}

void TestShaderGradingLogic::
    testVulkanShaderRejectsEmptyMaskFragmentsBeforeSourceWork()
{
    QFile shaderFile(QStringLiteral(JCUT_SOURCE_DIR "/shaders/vulkan/effects.frag"));
    QVERIFY2(shaderFile.open(QIODevice::ReadOnly), "Unable to open Vulkan effects shader.");
    const QString shader = QString::fromUtf8(shaderFile.readAll());

    const int mainPosition = shader.indexOf(QStringLiteral("void main()"));
    const int maskPosition = shader.indexOf(
        QStringLiteral("resolvedMaskValue = treatedMaskValue(maskUv)"),
        mainPosition);
    const int discardPosition = shader.indexOf(QStringLiteral("discard;"), maskPosition);
    const int sourceSamplePosition = shader.indexOf(
        QStringLiteral("vec4 c = tileFill"), mainPosition);
    QVERIFY2(mainPosition >= 0 && maskPosition > mainPosition &&
                 discardPosition > maskPosition &&
                 sourceSamplePosition > discardPosition,
             "Masked Vulkan draws must reject zero-coverage fragments before "
             "sampling and grading the source image.");
    QVERIFY2(shader.contains(QStringLiteral(
                 "if (earlyMaskOnly) {\n            outColor =")),
             "Mask-only Vulkan draws must return without sampling the source image.");
}

void TestShaderGradingLogic::testVulkanMaskPreprocessShadersExist()
{
    for (const QString& shaderPath : {
             QStringLiteral(JCUT_SOURCE_DIR "/shaders/vulkan/mask_prepare.comp"),
             QStringLiteral(JCUT_SOURCE_DIR "/shaders/vulkan/mask_morph.comp"),
             QStringLiteral(JCUT_SOURCE_DIR "/shaders/vulkan/mask_blur.comp"),
         }) {
        QFile shaderFile(shaderPath);
        QVERIFY2(shaderFile.open(QIODevice::ReadOnly),
                 qPrintable(QStringLiteral("Unable to open %1").arg(shaderPath)));
        const QString shader = QString::fromUtf8(shaderFile.readAll());
        QVERIFY2(shader.contains(QStringLiteral("layout(local_size_x = 16, local_size_y = 16")),
                 qPrintable(QStringLiteral("%1 must be a tiled compute shader.").arg(shaderPath)));
        QVERIFY2(shader.contains(QStringLiteral("writeonly uniform image2D u_output_mask")),
                 qPrintable(QStringLiteral("%1 must write the processed mask on GPU.").arg(shaderPath)));
    }
}

void TestShaderGradingLogic::testVulkanMaskPrepareUsesBilinearResampling()
{
    QFile shaderFile(QStringLiteral(JCUT_SOURCE_DIR "/shaders/vulkan/mask_prepare.comp"));
    QVERIFY2(shaderFile.open(QIODevice::ReadOnly), "Unable to open mask prepare shader.");
    const QString shader = QString::fromUtf8(shaderFile.readAll());

    QVERIFY2(shader.contains(QStringLiteral("bilinearMaskValue")) &&
                 shader.contains(QStringLiteral("mix(top, bottom, fraction.y)")),
             "Mask scaling must preserve continuous alpha with bilinear reconstruction.");
    QVERIFY2(shader.contains(QStringLiteral("- vec2(0.5)")),
             "Mask scaling must map between texel centers.");
}

void TestShaderGradingLogic::
    testVulkanMaskPrepareUsesMotionTolerantTemporalMedian()
{
    QFile shaderFile(QStringLiteral(JCUT_SOURCE_DIR "/shaders/vulkan/mask_prepare.comp"));
    QVERIFY2(shaderFile.open(QIODevice::ReadOnly), "Unable to open mask prepare shader.");
    const QString shader = QString::fromUtf8(shaderFile.readAll());

    QVERIFY2(shader.contains(QStringLiteral("temporalEnabled")) &&
                 shader.contains(QStringLiteral("temporalStrength")) &&
                 shader.contains(QStringLiteral("temporalMotionRadius")),
             "Temporal stabilization controls must reach the Vulkan compute shader.");
    QVERIFY2(shader.contains(QStringLiteral(
                 "clamped.y += clamp(channel, 0, 2) * pc.inputSize.y")) &&
                 shader.contains(QStringLiteral(
                     "bilinearMaskValue(srcPosition + offset, 0)")) &&
                 shader.contains(QStringLiteral(
                     "bilinearMaskValue(srcPosition + offset, 2)")) &&
                 shader.contains(QStringLiteral("median3(previous, value, next)")),
             "The Vulkan stage must read vertically stacked R8 temporal planes "
             "and median the previous/current/next alpha masks.");
    QVERIFY2(shader.contains(QStringLiteral("return clamp(vec2(current), minimumValue, maximumValue)")),
             "Neighbor masks must be motion matched before the temporal median.");
}

void TestShaderGradingLogic::testVulkanMaskUploadUsesR8Planes()
{
    const auto gray = [](std::initializer_list<std::uint8_t> bytes) {
        jcut::core::ImageBuffer image;
        image.format = jcut::core::PixelFormat::Gray8;
        image.size = {2, 2};
        image.strideBytes = 2;
        image.bytes.assign(bytes);
        return image;
    };
    const jcut::core::ImageBuffer previous = gray({1, 2, 3, 4});
    const jcut::core::ImageBuffer current = gray({11, 12, 13, 14});
    const jcut::core::ImageBuffer next = gray({21, 22, 23, 24});

    std::array<std::uint8_t, 4> singleChannel{};
    QCOMPARE(vulkanMaskUploadByteCount(current, false),
             singleChannel.size());
    QVERIFY(writeVulkanMaskUpload(
        singleChannel.data(), singleChannel.size(), current,
        &previous, &next, false));
    QVERIFY(singleChannel ==
            (std::array<std::uint8_t, 4>{11, 12, 13, 14}));
    std::array<std::uint8_t, 12> temporalUpload{};
    QCOMPARE(vulkanMaskUploadByteCount(current, true),
             temporalUpload.size());
    QVERIFY(writeVulkanMaskUpload(
        temporalUpload.data(), temporalUpload.size(), current,
        &previous, &next, true));
    QVERIFY(temporalUpload ==
            (std::array<std::uint8_t, 12>{
                1, 2, 3, 4,
                11, 12, 13, 14,
                21, 22, 23, 24}));
    std::array<std::uint8_t, 12> boundaryUpload{};
    QVERIFY(writeVulkanMaskUpload(
        boundaryUpload.data(), boundaryUpload.size(), current,
        nullptr, nullptr, true));
    QVERIFY(boundaryUpload ==
            (std::array<std::uint8_t, 12>{
                11, 12, 13, 14,
                11, 12, 13, 14,
                11, 12, 13, 14}));
    QVERIFY(!writeVulkanMaskUpload(
        boundaryUpload.data(), boundaryUpload.size() - 1, current,
        &previous, &next, true));
}

void TestShaderGradingLogic::testVulkanMaskMorphShaderUsesMinMax()
{
    QFile shaderFile(QStringLiteral(JCUT_SOURCE_DIR "/shaders/vulkan/mask_morph.comp"));
    QVERIFY2(shaderFile.open(QIODevice::ReadOnly), "Unable to open mask morph shader.");
    const QString shader = QString::fromUtf8(shaderFile.readAll());

    QVERIFY2(shader.contains(QStringLiteral("max(value, sampleValue)")),
             "Mask dilate must be implemented as a GPU max filter.");
    QVERIFY2(shader.contains(QStringLiteral("min(value, sampleValue)")),
             "Mask erode must be implemented as a GPU min filter.");
    QVERIFY2(shader.contains(QStringLiteral("pc.radius")),
             "Mask morph shader must honor the requested radius.");
}

void TestShaderGradingLogic::testVulkanMaskBlurShaderIsSeparable()
{
    QFile shaderFile(QStringLiteral(JCUT_SOURCE_DIR "/shaders/vulkan/mask_blur.comp"));
    QVERIFY2(shaderFile.open(QIODevice::ReadOnly), "Unable to open mask blur shader.");
    const QString shader = QString::fromUtf8(shaderFile.readAll());

    QVERIFY2(shader.contains(QStringLiteral("pc.horizontal")),
             "Mask blur shader must expose horizontal/vertical passes.");
    QVERIFY2(shader.contains(QStringLiteral("exp(-0.5")) &&
                 shader.contains(QStringLiteral("total / weightTotal")),
             "Mask blur shader must use a normalized Gaussian kernel on GPU.");
}

void TestShaderGradingLogic::testVulkanRenderersLoadRawMasksForGpuPreprocess()
{
    QFile previewSource(QStringLiteral(JCUT_SOURCE_DIR "/vulkan_preview_surface.cpp"));
    QVERIFY2(previewSource.open(QIODevice::ReadOnly), "Unable to open Vulkan preview renderer.");
    const QString previewText = QString::fromUtf8(previewSource.readAll());
    QVERIFY2(previewText.contains(QStringLiteral("rawClipMaskBufferWaitFor(")) &&
                 previewText.contains(QStringLiteral("status.frame")) &&
                 previewText.contains(QStringLiteral("kPreviewExactMaskDecodeWaitMs")) &&
                 previewText.contains(QStringLiteral("&markerStatus.maskIdentity")),
             "Vulkan preview must resolve masks from the actual presented "
             "FrameHandle with bounded waiting for already-prefetched masks.");
    QVERIFY2(!previewText.contains(QStringLiteral("preparedClipMaskImage(clip")),
             "Vulkan preview must not CPU-prepare Vulkan masks.");
    const QString previewResources =
        readSourceText(QStringLiteral("vulkan_resources.cpp"));
    QVERIFY2(
        previewResources.contains(QStringLiteral(
            "writeVulkanMaskUpload(")) &&
            previewResources.contains(QStringLiteral(
                "VK_FORMAT_R8_UNORM")) &&
            previewResources.contains(QStringLiteral(
                "options.temporalStabilizeEnabled")) &&
            previewResources.contains(QStringLiteral(
                "preprocessMaskTexture(commandBuffer, rawSize, options)")) &&
            previewResources.contains(QStringLiteral(
                "reserveStagingUpload(bytes, 4, &stagingOffset)")) &&
            !previewResources.contains(QStringLiteral(
                "const QByteArray packedMask")),
        "Vulkan preview must copy byte-native R8 mask planes directly into "
        "mapped staging memory without allocating a full-frame temporary.");

    const QString exportText =
        readSourceText(QStringLiteral("offscreen_vulkan_renderer_backend.cpp")) +
        readSourceText(QStringLiteral("offscreen_vulkan_renderer_composition.h")) +
        readSourceText(QStringLiteral("offscreen_vulkan_renderer_staging_preview.h"));
    QVERIFY2(!exportText.isEmpty(), "Unable to open offscreen Vulkan renderer modules.");
    QVERIFY2(exportText.contains(QStringLiteral(
                 "rawClipMaskBufferBlocking(")) &&
                 exportText.contains(QStringLiteral(
                     "matteOwner, frame, &maskIdentity")),
             "Definitive Vulkan export must synchronously resolve masks from "
             "the actual rendered FrameHandle.");
    QVERIFY2(!exportText.contains(QStringLiteral("preparedClipMaskImage(clip")),
             "Vulkan export must not CPU-prepare Vulkan masks.");
    QVERIFY2(!exportText.contains(QStringLiteral("maskUpload = maskUpload.scaled")),
             "Vulkan export must not CPU-scale masks before GPU preprocessing.");
    QVERIFY2(
        exportText.contains(QStringLiteral(
            "writeVulkanMaskUpload(")) &&
            exportText.contains(QStringLiteral(
                "writeMaskToStagingTopLeft(")) &&
            exportText.contains(QStringLiteral("VK_FORMAT_R8_UNORM")) &&
            exportText.contains(QStringLiteral("temporalUpload")) &&
            !exportText.contains(QStringLiteral("packedTemporalMask")),
        "Vulkan export must upload ordinary and vertically stacked temporal "
        "masks as native R8 without a temporary interleaving copy.");
    QVERIFY2(
        exportText.contains(QStringLiteral("maxAuxiliaryImageBytes")) &&
            exportText.contains(
                QStringLiteral("ensureActiveStagingCapacity(")) &&
            exportText.contains(
                QStringLiteral("activeStagingRangeAvailable(")),
        "Vulkan export must grow its active frame-slot staging allocation "
        "for raw auxiliary images and bounds-check host writes.");
    QVERIFY2(
        exportText.contains(
            QStringLiteral("ensureMaskRawImage(slot, reference.size())")) &&
            exportText.contains(
                QStringLiteral(
                    "preparedLayers[i].auxiliaryView = slot.maskRawView")),
        "CPU-backed difference references must retain source resolution in "
        "the raw GPU auxiliary image.");
}

void TestShaderGradingLogic::testVulkanMaskComputeUsesDescriptorRings()
{
    QFile directHeader(QStringLiteral(JCUT_SOURCE_DIR "/vulkan_resources.h"));
    QFile directSource(QStringLiteral(JCUT_SOURCE_DIR "/vulkan_resources.cpp"));
    QFile sharedHeader(QStringLiteral(JCUT_SOURCE_DIR "/vulkan_mask_preprocessor.h"));
    QFile sharedSource(QStringLiteral(JCUT_SOURCE_DIR "/vulkan_mask_preprocessor.cpp"));
    QVERIFY2(directHeader.open(QIODevice::ReadOnly), "Unable to open Vulkan resources header.");
    QVERIFY2(directSource.open(QIODevice::ReadOnly), "Unable to open Vulkan resources source.");
    QVERIFY2(sharedHeader.open(QIODevice::ReadOnly), "Unable to open shared Vulkan mask preprocessor header.");
    QVERIFY2(sharedSource.open(QIODevice::ReadOnly), "Unable to open shared Vulkan mask preprocessor source.");

    const QString directHeaderText = QString::fromUtf8(directHeader.readAll());
    const QString directText = QString::fromUtf8(directSource.readAll());
    const QString exportText =
        readSourceText(QStringLiteral("offscreen_vulkan_renderer_backend.cpp")) +
        readSourceText(QStringLiteral("offscreen_vulkan_renderer_staging_preview.h"));
    QVERIFY2(!exportText.isEmpty(), "Unable to open offscreen Vulkan renderer modules.");
    const QString sharedHeaderText = QString::fromUtf8(sharedHeader.readAll());
    const QString sharedText = QString::fromUtf8(sharedSource.readAll());
    const QRegularExpression singleMutableSetMember(
        QStringLiteral("\\bVkDescriptorSet\\s+m_maskComputeDescriptorSet\\b"));

    QVERIFY2(!sharedHeaderText.contains(singleMutableSetMember),
             "Shared mask compute must not keep one mutable descriptor set for all passes.");
    QVERIFY2(directText.contains(QStringLiteral("convertToFormat(QImage::Format_RGBA8888)")) &&
                 !directText.contains(QStringLiteral("Format_RGBA8888_Premultiplied")),
             "Direct Vulkan media upload must preserve straight RGBA so grading runs before premultiplication.");

    QVERIFY2(sharedHeaderText.contains(QStringLiteral("kDescriptorSetCount = 128")) &&
                 sharedHeaderText.contains(QStringLiteral(
                     "std::vector<VkDescriptorSet> m_descriptorSets")),
             "Shared mask preprocessing must own a descriptor ring large "
             "enough for one recorded command buffer.");
    QVERIFY2(sharedText.contains(QStringLiteral(
                 "VkDescriptorSet descriptorSet =")) &&
                 sharedText.contains(QStringLiteral(
                     "(m_descriptorSetIndex + 1) % m_descriptorSets.size()")) &&
                 sharedText.contains(QStringLiteral("vkCmdBindDescriptorSets(")),
             "Shared mask preprocessing must snapshot, advance, and bind one "
             "descriptor set per dispatch.");
    QVERIFY2(directHeaderText.contains(QStringLiteral(
                 "VulkanMaskPreprocessor m_maskPreprocessor")) &&
                 directText.contains(QStringLiteral(
                     "m_maskPreprocessor.record(")) &&
                 exportText.contains(QStringLiteral(
                     "m_maskPreprocessor.record(")),
             "Preview and export must both delegate mask staging and dispatch "
             "to the reusable preprocessor.");
    QVERIFY2(!directText.contains(QStringLiteral(
                 "vkCreateDescriptorSetLayout(m_device, &mask")) &&
                 !exportText.contains(QStringLiteral(
                     "VkDescriptorSetLayoutBinding maskComputeBindings")) &&
                 !directText.contains(QStringLiteral("MaskPreparePush")) &&
                 !exportText.contains(QStringLiteral("MaskPreparePush")),
             "Preview and export must not retain private mask descriptor, "
             "pipeline, or dispatch implementations.");
}

void TestShaderGradingLogic::
    testVulkanMaskUploadCacheUsesStableSemanticIdentity()
{
    VulkanMaskPreprocessOptions options;
    options.sourceIdentity = QStringLiteral(
        "sidecar=s1|presented=media:42:1234|artifact=frame.png:10:20");
    options.erodeRadius = 2;
    options.correctionStorage = QByteArray(16, '\0');
    const QString base =
        vulkanMaskTextureCacheKey(options, QSize(1920, 1080));
    QVERIFY(!base.isEmpty());

    VulkanMaskPreprocessOptions changed = options;
    changed.sourceIdentity += QStringLiteral(":revision-2");
    QVERIFY(base != vulkanMaskTextureCacheKey(changed, QSize(1920, 1080)));
    changed = options;
    changed.invert = true;
    QVERIFY(base != vulkanMaskTextureCacheKey(changed, QSize(1920, 1080)));
    changed = options;
    changed.correctionStorage[0] = '\1';
    QVERIFY(base != vulkanMaskTextureCacheKey(changed, QSize(1920, 1080)));
    changed = options;
    changed.temporalStabilizeEnabled = true;
    QVERIFY(base != vulkanMaskTextureCacheKey(changed, QSize(1920, 1080)));
    changed.temporalStabilizeStrength = 0.25f;
    QVERIFY(base != vulkanMaskTextureCacheKey(changed, QSize(1920, 1080)));
    changed.temporalStabilizeMotionRadius = 12;
    QVERIFY(base != vulkanMaskTextureCacheKey(changed, QSize(1920, 1080)));
    QVERIFY(base != vulkanMaskTextureCacheKey(options, QSize(1280, 720)));

    changed = options;
    changed.sourceIdentity.clear();
    QVERIFY(vulkanMaskTextureCacheKey(changed, QSize(1920, 1080)).isEmpty());

    QFile resourcesFile(
        QStringLiteral(JCUT_SOURCE_DIR "/vulkan_resources.cpp"));
    QVERIFY(resourcesFile.open(QIODevice::ReadOnly));
    const QString resources = QString::fromUtf8(resourcesFile.readAll());
    QVERIFY(!resources.contains(QStringLiteral(
        "reinterpret_cast<std::uintptr_t>(image.bytes.data())")));
    QVERIFY(resources.contains(QStringLiteral(
        "vulkanMaskTextureCacheKey(options, requestedOutputSize)")));

    QFile effectsFile(
        QStringLiteral(JCUT_SOURCE_DIR "/editor_shared_effects.cpp"));
    QVERIFY(effectsFile.open(QIODevice::ReadOnly));
    const QString effects = QString::fromUtf8(effectsFile.readAll());
    QVERIFY(effects.contains(QStringLiteral("sidecar=%1|presented=%2:%3:%4|artifact=%5")));
    QVERIFY(effects.contains(QStringLiteral("version.modifiedNanoseconds")));
    QVERIFY(effects.contains(QStringLiteral("version.inode")));

    const QString preview = readSourceText(
        QStringLiteral("direct_vulkan_preview_renderer_recording.cpp"));
    QVERIFY(!preview.isEmpty());
    QVERIFY(preview.contains(QStringLiteral(
        "QHash<QString, PreparedGpuMask> preparedGpuMasks")));
    QVERIFY(preview.contains(QStringLiteral(
        "preparedGpuMasks.constFind(key)")));
    QVERIFY(preview.contains(QStringLiteral(
        "resources->bindAuxiliaryImage(")));
    QVERIFY(preview.contains(QStringLiteral(
        "resources->preparedMaskImageView()")));
    QVERIFY(preview.contains(QStringLiteral(
        "preparedGpuMasks.insert(key, result)")));

    const QString exportSource = readSourceText(
        QStringLiteral("offscreen_vulkan_renderer_composition.h"));
    QVERIFY(!exportSource.isEmpty());
    QVERIFY(exportSource.contains(QStringLiteral(
        "QHash<QString, PreparedGpuMask> preparedGpuMasks")));
    QVERIFY(exportSource.contains(QStringLiteral(
        "preparedGpuMasks.constFind(maskKey)")));
    QVERIFY(exportSource.contains(QStringLiteral(
        "preparedLayers[i].auxiliaryView = preparedMask->view")));
    QVERIFY(exportSource.contains(QStringLiteral(
        "cached = preparedGpuMasks.erase(cached)")));
}

void TestShaderGradingLogic::
    testVulkanSourceImportCacheUsesStableFrameOwnership()
{
    const QImage pixels(4, 3, QImage::Format_RGBA8888);
    const editor::FrameHandle frame = editor::FrameHandle::createCpuFrame(
        pixels,
        42,
        QStringLiteral("/tmp/source.mp4"),
        1234);
    const QString key = render_detail::vulkanSourceFrameCacheKey(
        QStringLiteral("media-owner"), frame);
    QVERIFY(!key.isEmpty());

    const editor::FrameHandle sameIdentity =
        editor::FrameHandle::createCpuFrame(
            pixels,
            42,
            QStringLiteral("/tmp/source.mp4"),
            1234);
    QCOMPARE(
        key,
        render_detail::vulkanSourceFrameCacheKey(
            QStringLiteral("media-owner"), sameIdentity));
    QVERIFY(key != render_detail::vulkanSourceFrameCacheKey(
                       QStringLiteral("different-owner"), frame));

    const editor::FrameHandle differentPresentedFrame =
        editor::FrameHandle::createCpuFrame(
            pixels,
            42,
            QStringLiteral("/tmp/source.mp4"),
            1235);
    QVERIFY(key != render_detail::vulkanSourceFrameCacheKey(
                       QStringLiteral("media-owner"),
                       differentPresentedFrame));
    QVERIFY(render_detail::vulkanSourceFrameCacheKey({}, frame).isEmpty());

    const QString exportSource =
        readSourceText(QStringLiteral("offscreen_vulkan_renderer_composition.h")) +
        readSourceText(QStringLiteral("offscreen_vulkan_renderer_backend.cpp"));
    QVERIFY(!exportSource.isEmpty());
    QVERIFY(exportSource.contains(QStringLiteral(
        "QHash<QString, PreparedGpuSource> preparedGpuSources")));
    QVERIFY(exportSource.contains(QStringLiteral(
        "preparedGpuSources.constFind(sourceKey)")));
    QVERIFY(exportSource.contains(QStringLiteral(
        "preparedGpuSources.insert(")));
    QVERIFY(exportSource.contains(QStringLiteral(
        "__render_frame_hardware_source_import__")));
    QVERIFY(exportSource.contains(QStringLiteral(
        "__render_frame_hardware_source_reuse__")));
    const int cacheLookup = exportSource.indexOf(QStringLiteral(
        "preparedGpuSources.constFind(sourceKey)"));
    const int hardwareUpload = exportSource.indexOf(QStringLiteral(
        "slot.hardwareFrameHandoff->uploadFrame"), cacheLookup);
    QVERIFY(cacheLookup >= 0);
    QVERIFY(hardwareUpload > cacheLookup);
}

void TestShaderGradingLogic::
    testVulkanStagingFlushRangeUsesNonCoherentAtomAlignment()
{
    const auto middle = render_detail::alignedVulkanStagingFlushRange(
        300, 100, 1024, 256);
    QVERIFY(middle.has_value());
    QCOMPARE(middle->offset, std::uint64_t{256});
    QCOMPARE(middle->size, std::uint64_t{256});

    const auto allocationTail =
        render_detail::alignedVulkanStagingFlushRange(
            900, 100, 1000, 256);
    QVERIFY(allocationTail.has_value());
    QCOMPARE(allocationTail->offset, std::uint64_t{768});
    QCOMPARE(allocationTail->size, std::uint64_t{232});
    QCOMPARE(
        allocationTail->offset + allocationTail->size,
        std::uint64_t{1000});

    const auto coherentGranularity =
        render_detail::alignedVulkanStagingFlushRange(
            17, 23, 128, 1);
    QVERIFY(coherentGranularity.has_value());
    QCOMPARE(coherentGranularity->offset, std::uint64_t{17});
    QCOMPARE(coherentGranularity->size, std::uint64_t{23});

    QVERIFY(!render_detail::alignedVulkanStagingFlushRange(
                 120, 16, 128, 64)
                 .has_value());
    QVERIFY(!render_detail::alignedVulkanStagingFlushRange(
                 0, 16, 128, 0)
                 .has_value());
}

void TestShaderGradingLogic::testVulkanShaderRecomputesLuminanceBeforeSaturation()
{
    const QString shader = QString::fromUtf8(editor::visualEffectsFragmentShaderSourceVulkan());
    const QString contrastLine =
        QStringLiteral("rgb = ((rgb - 0.5) * p.u_contrast) + 0.5 + vec3(p.u_brightness);");
    const QString lumaRefresh =
        QStringLiteral("luminance = dot(rgb, vec3(0.2126, 0.7152, 0.0722));");
    const QString satMix = QStringLiteral("rgb = mix(vec3(luminance), rgb, p.u_saturation);");

    const int contrastPos = shader.indexOf(contrastLine);
    const int lumaPos = shader.indexOf(lumaRefresh, contrastPos);
    const int satPos = shader.indexOf(satMix, contrastPos);
    QVERIFY2(contrastPos >= 0, "Vulkan shader contrast/brightness stage not found.");
    QVERIFY2(lumaPos > contrastPos, "Vulkan shader must recompute luminance after contrast/brightness.");
    QVERIFY2(satPos > lumaPos, "Vulkan shader saturation mix must use refreshed luminance.");
}

void TestShaderGradingLogic::testNv12HandoffShaderStoresCanonicalRgba()
{
    QFile shaderFile(QStringLiteral(JCUT_SOURCE_DIR "/shaders/vulkan/nv12_buffer_to_rgba.comp"));
    QVERIFY2(shaderFile.open(QIODevice::ReadOnly), "Unable to open NV12 handoff shader.");
    const QString shader = QString::fromUtf8(shaderFile.readAll());

    QVERIFY2(shader.contains(QStringLiteral("imageStore(outImage, ivec2(p), vec4(rgb, 1.0));")),
             "NV12 handoff shader must write canonical RGBA after YUV conversion.");
    QVERIFY2(!shader.contains(QStringLiteral("vec4(rgb.g, rgb.r, rgb.b")),
             "NV12 handoff shader must not swap red and green channels.");
    QVERIFY2(shader.contains(QStringLiteral("pc.fullRange")),
             "NV12 handoff shader must honor full-range source metadata.");
    QVERIFY2(shader.contains(QStringLiteral("pc.colorMatrix")),
             "NV12 handoff shader must honor source color-matrix metadata.");
    QVERIFY2(shader.contains(QStringLiteral("pc.colorMatrix == 2")) &&
                 shader.contains(QStringLiteral("1.4746 * v")),
             "NV12 handoff shader must support BT.2020 non-constant-luminance sources.");
    QVERIFY2(shader.contains(QStringLiteral("pc.chromaSwap")),
             "NV12 handoff shader must support decoder paths that expose VU chroma order.");
    QVERIFY2(shader.contains(QStringLiteral("uint chromaX = p.x & ~1u;")) &&
                 shader.contains(QStringLiteral("loadUV(chromaX + 1u, p.y)")),
             "NV12 handoff shader must read both bytes from each interleaved UV pair.");
    QVERIFY2(shader.contains(QStringLiteral("(y >> 1u) * uint(pc.uvPitch) + x * bytesPerSample")),
             "Semiplanar UV loader must preserve both chroma samples at the active byte width.");
    QVERIFY2(shader.contains(QStringLiteral("pc.sampleFormat == 1")) &&
                 shader.contains(QStringLiteral("uint tenBitCode = code >> 6u;")) &&
                 shader.contains(QStringLiteral("255.0 / 1023.0")) &&
                 shader.contains(QStringLiteral("x * bytesPerSample")),
             "Hardware handoff shader must unpack P010's high-aligned 10-bit samples and normalize full-range code values.");
    QVERIFY2(shader.contains(QStringLiteral("1.402 * v")),
             "NV12 handoff shader must support full-range BT.601/SMPTE170M sources.");
    QVERIFY2(
        shader.contains(QStringLiteral("applyBaseGrade(")) &&
            shader.contains(QStringLiteral("applyTonalGrade(")) &&
            shader.contains(QStringLiteral("applyCurves(")) &&
            shader.contains(QStringLiteral("pc.brightness")) &&
            shader.contains(QStringLiteral("pc.contrast")) &&
            shader.contains(QStringLiteral("pc.saturation")) &&
            shader.contains(QStringLiteral("pc.shadowsR")) &&
            shader.contains(QStringLiteral("pc.midtonesG")) &&
            shader.contains(QStringLiteral("pc.highlightsB")) &&
            shader.indexOf(QStringLiteral("nv12ToRgb(yValue")) <
                shader.indexOf(QStringLiteral(
                    "imageStore(outImage")),
        "NV12 hardware handoff must apply neutral tonal, curve, and base BCS grading "
        "on GPU after color conversion and before storing canonical RGBA.");
    const int tonalCall = shader.indexOf(QStringLiteral("applyTonalGrade(rgb)"));
    const int whiteBalanceCall = shader.indexOf(QStringLiteral("rgb = applyWhiteBalance(rgb)"));
    const int sourceConversion = shader.indexOf(QStringLiteral("vec3 rgb = hdrToSdr(nv12ToRgb"));
    QVERIFY(sourceConversion >= 0 && whiteBalanceCall > sourceConversion && tonalCall > whiteBalanceCall);
    const int baseCall = shader.indexOf(
        QStringLiteral("applyBaseGrade(applyCurves(applyTonalGrade("));
    QVERIFY2(tonalCall >= 0 && baseCall >= 0,
             "NV12 handoff must apply tonal and curve grading before base BCS grading.");
    QVERIFY2(
        shader.contains(QStringLiteral(
            "max(rgb, vec3(0.0))")) &&
            shader.contains(QStringLiteral(
                "max(vec3(0.01), vec3(1.0) + midtones * midtoneWeight)")),
        "NV12 tonal midtones must use the same safe-pow bounds as CPU grading.");
    QVERIFY2(
        shader.contains(QStringLiteral(
            "layout(std430, binding = 3) readonly buffer CurveLut")) &&
            shader.contains(QStringLiteral(
                "curveByte(redIndex, 0u)")) &&
            shader.contains(QStringLiteral(
                "curveByte(greenIndex, 8u)")) &&
            shader.contains(QStringLiteral(
                "curveByte(blueIndex, 16u)")) &&
            shader.contains(QStringLiteral(
                "float mappedLuma = curveByte(lumaIndex, 24u);")) &&
            shader.contains(QStringLiteral(
                "rgb *= mappedLuma / mappedInput;")),
        "NV12 direct grading must apply independent RGB LUTs followed by "
        "the compositor's chroma-preserving luma LUT.");
    const int tonalStage = shader.indexOf(
        QStringLiteral("applyTonalGrade("));
    const int curveStage = shader.indexOf(
        QStringLiteral("applyCurves(applyTonalGrade("));
    const int baseStage = shader.indexOf(
        QStringLiteral("applyBaseGrade(applyCurves("));
    QVERIFY2(
        tonalStage >= 0 && curveStage >= 0 && baseStage >= 0,
        "NV12 grading stages must be nested in tonal, curve, then base order.");
}

void TestShaderGradingLogic::testCpuLumaCurvePreservesChroma()
{
    QImage source(1, 1, QImage::Format_ARGB32);
    source.fill(qRgba(24, 42, 180, 255));

    TimelineClip::GradingKeyframe grade;
    grade.curvePointsR = defaultGradingCurvePoints();
    grade.curvePointsG = defaultGradingCurvePoints();
    grade.curvePointsB = defaultGradingCurvePoints();
    grade.curvePointsLuma = QVector<QPointF>{{0.0, 0.18}, {1.0, 1.0}};
    grade.curveSmoothingEnabled = false;

    const QImage graded = applyClipGrade(source, grade).convertToFormat(QImage::Format_ARGB32);
    const QColor color = QColor::fromRgba(graded.pixel(0, 0));

    QVERIFY2(color.blue() > color.red(),
             qPrintable(QStringLiteral("Luma curve desaturated blue pixel: r=%1 g=%2 b=%3")
                            .arg(color.red())
                            .arg(color.green())
                            .arg(color.blue())));
    QVERIFY2(color.blue() > color.green(),
             qPrintable(QStringLiteral("Luma curve desaturated blue pixel: r=%1 g=%2 b=%3")
                            .arg(color.red())
                            .arg(color.green())
                            .arg(color.blue())));
}

void TestShaderGradingLogic::testCpuMaskCurveGradesOnlyMaskedPixels()
{
    QTemporaryDir maskDir;
    QVERIFY2(maskDir.isValid(), "Unable to create temporary mask directory.");

    QImage mask(2, 1, QImage::Format_Grayscale8);
    mask.scanLine(0)[0] = 255;
    mask.scanLine(0)[1] = 0;
    QVERIFY2(mask.save(maskDir.filePath(QStringLiteral("frame_000001.png"))),
             "Unable to write temporary mask frame.");

    QImage source(2, 1, QImage::Format_ARGB32);
    source.setPixel(0, 0, qRgba(64, 80, 160, 255));
    source.setPixel(1, 0, qRgba(64, 80, 160, 255));

    TimelineClip clip;
    clip.mediaType = ClipMediaType::Video;
    clip.maskEnabled = true;
    clip.maskFramesDir = maskDir.path();
    clip.maskOpacity = 1.0;
    clip.maskGradeEnabled = true;
    clip.maskGradeCurvePointsR = defaultGradingCurvePoints();
    clip.maskGradeCurvePointsG = defaultGradingCurvePoints();
    clip.maskGradeCurvePointsB = defaultGradingCurvePoints();
    clip.maskGradeCurvePointsLuma = QVector<QPointF>{{0.0, 0.25}, {1.0, 1.0}};
    clip.maskGradeCurveSmoothingEnabled = false;

    TimelineClip::GradingKeyframe normalGrade;
    normalGrade.curvePointsR = QVector<QPointF>{{0.0, 0.0}, {1.0, 0.75}};
    normalGrade.curvePointsG = defaultGradingCurvePoints();
    normalGrade.curvePointsB = defaultGradingCurvePoints();
    normalGrade.curvePointsLuma = defaultGradingCurvePoints();
    normalGrade.curveSmoothingEnabled = false;

    const QImage normalOnly = applyClipGrade(source, normalGrade).convertToFormat(QImage::Format_ARGB32);
    const QImage masked = applyClipMaskEffectsToImage(source, clip, 0, normalGrade)
                              .convertToFormat(QImage::Format_ARGB32);

    const QColor maskedPixel = QColor::fromRgba(masked.pixel(0, 0));
    const QColor unmaskedPixel = QColor::fromRgba(masked.pixel(1, 0));
    const QColor normalPixel = QColor::fromRgba(normalOnly.pixel(1, 0));

    QVERIFY2(maskedPixel != normalPixel,
             "Mask curve grading did not change the fully masked pixel.");
    QCOMPARE(unmaskedPixel, normalPixel);
}

void TestShaderGradingLogic::testCpuMaskMatteCompositesOpacityAndShadow()
{
    QTemporaryDir maskDir;
    QVERIFY(maskDir.isValid());
    QImage mask(5, 1, QImage::Format_Grayscale8);
    mask.fill(0);
    mask.scanLine(0)[1] = 255;
    QVERIFY(mask.save(maskDir.filePath(QStringLiteral("frame_000001.png"))));

    QImage source(5, 1, QImage::Format_ARGB32);
    source.fill(qRgba(240, 220, 200, 255));
    TimelineClip clip;
    clip.mediaType = ClipMediaType::Video;
    clip.clipRole = ClipRole::MaskMatte;
    clip.maskEnabled = true;
    clip.maskFramesDir = maskDir.path();
    clip.maskOpacity = 0.5;
    clip.maskDropShadowEnabled = true;
    clip.maskDropShadowRadius = 0.0;
    clip.maskDropShadowOffsetX = 2.0;
    clip.maskDropShadowOffsetY = 0.0;
    clip.maskDropShadowOpacity = 0.5;

    const QImage result = applyClipMaskEffectsToImage(
        source, clip, 0, TimelineClip::GradingKeyframe{}).convertToFormat(QImage::Format_ARGB32);
    QCOMPARE(qAlpha(result.pixel(0, 0)), 0);
    QVERIFY(qAlpha(result.pixel(1, 0)) >= 126 && qAlpha(result.pixel(1, 0)) <= 129);
    QVERIFY(qAlpha(result.pixel(3, 0)) >= 126 && qAlpha(result.pixel(3, 0)) <= 129);
    QCOMPARE(qRed(result.pixel(3, 0)), 0);
    QCOMPARE(qGreen(result.pixel(3, 0)), 0);
    QCOMPARE(qBlue(result.pixel(3, 0)), 0);
}

void TestShaderGradingLogic::testDecodeOrdinalMaskWithoutFrameMapFailsClosed()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString maskDirectory =
        root.filePath(QStringLiteral("shot_birefnet_alpha_masks"));
    QVERIFY(QDir().mkpath(maskDirectory));
    const QString sourcePath = root.filePath(QStringLiteral("shot.mp4"));
    QFile sourceFile(sourcePath);
    QVERIFY(sourceFile.open(QIODevice::WriteOnly));
    sourceFile.write("source-a");
    sourceFile.close();

    QImage mask(2, 1, QImage::Format_Grayscale8);
    mask.fill(255);
    QVERIFY(mask.save(QDir(maskDirectory).filePath(
        QStringLiteral("frame_000001.png"))));

    TimelineClip clip;
    clip.mediaType = ClipMediaType::Video;
    clip.filePath = sourcePath;
    clip.maskEnabled = true;
    clip.maskFramesDir = maskDirectory;
    const auto presentedFrame = [&clip](int64_t sourceFrame,
                                         int64_t sourceTimestamp) {
        return editor::FrameHandle::createCpuFrame(
            QImage(),
            sourceFrame,
            clip.filePath,
            sourceTimestamp);
    };
    QVERIFY(rawClipMaskImage(clip, presentedFrame(0, 0)).isNull());

    QFile frameMap(QDir(maskDirectory).filePath(
        QStringLiteral("jcut_frame_map.tsv")));
    QVERIFY(frameMap.open(QIODevice::WriteOnly));
    frameMap.write(
        "# source_frame\tsource_best_effort_timestamp\tmask_frame\n"
        "0\t0\t0\n");
    frameMap.close();
    QVERIFY(rawClipMaskImage(clip, presentedFrame(0, 0)).isNull());

    QVERIFY(mask_sidecar_test::writeSingleFrameMapMetadata(
        maskDirectory, sourcePath));
    QVERIFY(rawClipMaskImage(clip, presentedFrame(0, 0)).isNull());

    QVERIFY(mask_sidecar_test::writeSingleFrameCompletion(
        maskDirectory, sourcePath, true, false));
    QVERIFY(rawClipMaskImage(clip, presentedFrame(0, 0)).isNull());

    QVERIFY(mask_sidecar_test::writeSingleFrameCompletion(
        maskDirectory, sourcePath, true, true));
    QImage initialMask;
    QTRY_VERIFY_WITH_TIMEOUT(
        !(initialMask =
              rawClipMaskImageBlocking(clip, presentedFrame(0, 0))).isNull(),
        3000);
    QCOMPARE(initialMask.convertToFormat(QImage::Format_Grayscale8)
                 .constScanLine(0)[0],
             uchar{255});
    QImage updatedMask(2, 1, QImage::Format_Grayscale8);
    updatedMask.fill(0);
    QVERIFY(updatedMask.save(QDir(maskDirectory).filePath(
        QStringLiteral("frame_000001.png"))));
    QImage reloadedMask;
    QTRY_VERIFY_WITH_TIMEOUT(
        !(reloadedMask =
              rawClipMaskImage(clip, presentedFrame(0, 0))).isNull(),
        3000);
    QCOMPARE(reloadedMask.convertToFormat(QImage::Format_Grayscale8)
                 .constScanLine(0)[0],
             uchar{0});
    QVERIFY(rawClipMaskImage(clip, presentedFrame(1, 1)).isNull());

    // Durable binding is content-based: a byte-identical copy at a different
    // path/inode remains the same source after its full digest is verified.
    const QString copiedSourcePath = root.filePath(QStringLiteral("copied.mp4"));
    QFile copiedSource(copiedSourcePath);
    QVERIFY(copiedSource.open(QIODevice::WriteOnly));
    copiedSource.write("source-a");
    copiedSource.close();
    clip.filePath = copiedSourcePath;
    QVERIFY(!rawClipMaskImage(clip, presentedFrame(0, 0)).isNull());

    const QString otherSourcePath = root.filePath(QStringLiteral("other.mp4"));
    QFile otherSource(otherSourcePath);
    QVERIFY(otherSource.open(QIODevice::WriteOnly));
    otherSource.write("source-b"); // Same size, different content.
    otherSource.close();
    clip.filePath = otherSourcePath;
    QVERIFY(rawClipMaskImage(clip, presentedFrame(0, 0)).isNull());

    // A map makes the sidecar ordinal regardless of its directory name. It
    // must not bypass completion gating, and schema-less legacy completion is
    // not sufficient to bind the artifact to this exact source/map pair.
    const QString customDirectory =
        root.filePath(QStringLiteral("shot_custom_ai_subject_mattes"));
    QVERIFY(QDir().mkpath(customDirectory));
    QVERIFY(mask.save(QDir(customDirectory).filePath(
        QStringLiteral("frame_000001.png"))));
    QFile customMap(QDir(customDirectory).filePath(
        QStringLiteral("jcut_frame_map.tsv")));
    QVERIFY(customMap.open(QIODevice::WriteOnly));
    customMap.write(
        "# source_frame\tsource_best_effort_timestamp\tmask_frame\n"
        "0\t0\t0\n");
    customMap.close();
    QVERIFY(mask_sidecar_test::writeSingleFrameMapMetadata(
        customDirectory, sourcePath));
    clip.filePath = sourcePath;
    clip.maskFramesDir = customDirectory;
    QVERIFY(rawClipMaskImage(clip, presentedFrame(0, 0)).isNull());

    QVERIFY(mask_sidecar_test::writeJson(
        QDir(customDirectory).filePath(QStringLiteral("jcut_alpha.json")),
        QJsonObject{
            {QStringLiteral("source_type"),
             QStringLiteral("birefnet_continuous_alpha")},
            {QStringLiteral("frame_domain"), QStringLiteral("decode_ordinal")},
        }));
    QVERIFY(rawClipMaskImage(clip, presentedFrame(0, 0)).isNull());

    QVERIFY(mask_sidecar_test::writeSingleFrameCompletion(
        customDirectory, sourcePath, true, true));
    QImage customMask;
    QTRY_VERIFY_WITH_TIMEOUT(
        !(customMask =
              rawClipMaskImage(clip, presentedFrame(0, 0))).isNull(),
        3000);
}

QTEST_MAIN(TestShaderGradingLogic)
#include "test_shader_grading_logic.moc"
