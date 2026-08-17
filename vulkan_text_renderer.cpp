#include "vulkan_text_renderer.h"

#include "preview_view_transform.h"
#include "titles.h"
#include "transcript_overlay_cache_key.h"
#include "transform_3d_warp_engine.h"
#include "vulkan_clear_helpers.h"
#include "vulkan_shader_paths.h"

#include <QCryptographicHash>
#include <QFile>
#include <QImage>
#include <QMatrix4x4>
#include <QMutex>
#include <QMutexLocker>
#include <QSet>
#include <QVulkanFunctions>
#include <QVector3D>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

#include <ft2build.h>
#include FT_FREETYPE_H
#include <fontconfig/fontconfig.h>

QByteArray erodeGlyphAlpha(const FT_Bitmap& bitmap, int radius);

namespace {

using jcut::vulkan::clearRect;
using jcut::vulkan::clearRectFromQRect;

constexpr int kAtlasSize = 2048;
constexpr int kMaxSurfaceWarpTitleVertices = 90000;
constexpr int kMaxSurfaceWarpSubdivisionDepth = 6;

jcut::warp3d::SurfaceWarp surfaceWarpForTitle(const EvaluatedTitle& title)
{
    return jcut::warp3d::SurfaceWarp{
        title.surfaceMode,
        title.surfaceAmount,
        title.surfaceRadius,
        title.surfacePhase,
        qBound(1,
               qRound(title.surfaceSegments * qBound<qreal>(0.5, title.vulkan3DMeshQuality, 4.0)),
               256)};
}

TitleMeshVertex interpolateTitleMeshVertex(const TitleMeshVertex& a,
                                           const TitleMeshVertex& b,
                                           float t)
{
    TitleMeshVertex result;
    result.position = a.position + (b.position - a.position) * t;
    result.normal = a.normal + (b.normal - a.normal) * t;
    if (!result.normal.isNull()) {
        result.normal.normalize();
    }
    result.uv = a.uv + (b.uv - a.uv) * t;
    result.barycentric = a.barycentric + (b.barycentric - a.barycentric) * t;
    result.edgeMask = a.edgeMask;
    return result;
}

QVector3D edgeMaskForSubdividedTriangle(const TitleMeshVertex& a,
                                        const TitleMeshVertex& b,
                                        const TitleMeshVertex& c)
{
    const QVector3D requested(
        qMax(a.edgeMask.x(), qMax(b.edgeMask.x(), c.edgeMask.x())),
        qMax(a.edgeMask.y(), qMax(b.edgeMask.y(), c.edgeMask.y())),
        qMax(a.edgeMask.z(), qMax(b.edgeMask.z(), c.edgeMask.z())));
    auto barycentricComponent = [](const TitleMeshVertex& vertex, int component) {
        switch (component) {
        case 0:
            return vertex.barycentric.x();
        case 1:
            return vertex.barycentric.y();
        default:
            return vertex.barycentric.z();
        }
    };
    auto preservesOriginalEdge = [&](int component) {
        int onEdge = 0;
        for (const TitleMeshVertex& vertex : {a, b, c}) {
            if (std::abs(barycentricComponent(vertex, component)) <= 1e-5f) {
                ++onEdge;
            }
        }
        return onEdge >= 2;
    };
    return {
        requested.x() > 0.5f && preservesOriginalEdge(0) ? 1.0f : 0.0f,
        requested.y() > 0.5f && preservesOriginalEdge(1) ? 1.0f : 0.0f,
        requested.z() > 0.5f && preservesOriginalEdge(2) ? 1.0f : 0.0f};
}

void appendSurfaceReadyTriangle(QVector<TitleMeshVertex>* output,
                                const TitleMeshVertex& a,
                                const TitleMeshVertex& b,
                                const TitleMeshVertex& c,
                                qreal maxEdgeLength,
                                int depth,
                                int vertexBudget)
{
    if (!output) {
        return;
    }
    const float ab = (b.position - a.position).length();
    const float bc = (c.position - b.position).length();
    const float ca = (a.position - c.position).length();
    const float longest = qMax(ab, qMax(bc, ca));
    const bool budgetAllowsSplit = output->size() + 6 <= vertexBudget;
    if (longest <= maxEdgeLength ||
        depth >= kMaxSurfaceWarpSubdivisionDepth ||
        !budgetAllowsSplit) {
        TitleMeshVertex aa = a;
        TitleMeshVertex bb = b;
        TitleMeshVertex cc = c;
        const QVector3D edgeMask = edgeMaskForSubdividedTriangle(aa, bb, cc);
        aa.edgeMask = edgeMask;
        bb.edgeMask = edgeMask;
        cc.edgeMask = edgeMask;
        output->push_back(aa);
        output->push_back(bb);
        output->push_back(cc);
        return;
    }
    if (ab >= bc && ab >= ca) {
        const TitleMeshVertex mid = interpolateTitleMeshVertex(a, b, 0.5f);
        appendSurfaceReadyTriangle(output, a, mid, c, maxEdgeLength, depth + 1, vertexBudget);
        appendSurfaceReadyTriangle(output, mid, b, c, maxEdgeLength, depth + 1, vertexBudget);
    } else if (bc >= ab && bc >= ca) {
        const TitleMeshVertex mid = interpolateTitleMeshVertex(b, c, 0.5f);
        appendSurfaceReadyTriangle(output, a, b, mid, maxEdgeLength, depth + 1, vertexBudget);
        appendSurfaceReadyTriangle(output, a, mid, c, maxEdgeLength, depth + 1, vertexBudget);
    } else {
        const TitleMeshVertex mid = interpolateTitleMeshVertex(c, a, 0.5f);
        appendSurfaceReadyTriangle(output, a, b, mid, maxEdgeLength, depth + 1, vertexBudget);
        appendSurfaceReadyTriangle(output, mid, b, c, maxEdgeLength, depth + 1, vertexBudget);
    }
}

QVector<TitleMeshVertex> subdividedTitleMeshForSurfaceWarp(const QVector<TitleMeshVertex>& vertices,
                                                           const jcut::warp3d::SurfaceWarp& warp,
                                                           qreal meshQuality)
{
    if (!jcut::warp3d::isActive(warp) || vertices.size() < 3) {
        return vertices;
    }
    const qreal boundedQuality = qBound<qreal>(0.5, meshQuality, 4.0);
    const qreal maxEdgeLength = qBound<qreal>(0.04, 0.14 / boundedQuality, 0.18);
    const int vertexBudget = qBound(vertices.size(),
                                    qRound(vertices.size() * (2.0 + boundedQuality)),
                                    kMaxSurfaceWarpTitleVertices);
    QVector<TitleMeshVertex> subdivided;
    subdivided.reserve(qMin(vertexBudget, vertices.size() * 4));
    for (int i = 0; i + 2 < vertices.size(); i += 3) {
        appendSurfaceReadyTriangle(&subdivided,
                                   vertices.at(i),
                                   vertices.at(i + 1),
                                   vertices.at(i + 2),
                                   maxEdgeLength,
                                   0,
                                   vertexBudget);
    }
    return subdivided.isEmpty() ? vertices : subdivided;
}

QVector<TitleMeshVertex> warpedTitleMeshVertices(const QVector<TitleMeshVertex>& vertices,
                                                 const jcut::warp3d::SurfaceWarp& warp)
{
    if (!jcut::warp3d::isActive(warp)) {
        return vertices;
    }
    QVector<TitleMeshVertex> warped;
    warped.reserve(vertices.size());
    for (const TitleMeshVertex& vertex : vertices) {
        TitleMeshVertex next = vertex;
        next.position = jcut::warp3d::applySurfaceWarp(vertex.position, warp);
        const QVector3D normalTip =
            jcut::warp3d::applySurfaceWarp(vertex.position + vertex.normal * 0.02f, warp);
        const QVector3D normal = normalTip - next.position;
        if (!normal.isNull()) {
            next.normal = normal.normalized();
        }
        warped.push_back(next);
    }
    return warped;
}

QVector<TitleMeshVertex> titleMeshInSurfaceSpace(
    const QVector<TitleMeshVertex>& vertices,
    const jcut::warp3d::SurfaceWarp& warp,
    const QRectF& textRect,
    const QRectF& surfaceRect)
{
    if (vertices.isEmpty() || textRect.isEmpty() || surfaceRect.isEmpty()) {
        return vertices;
    }
    float minimumX = vertices.constFirst().position.x();
    float maximumX = minimumX;
    float minimumY = vertices.constFirst().position.y();
    float maximumY = minimumY;
    for (const TitleMeshVertex& vertex : vertices) {
        minimumX = std::min(minimumX, vertex.position.x());
        maximumX = std::max(maximumX, vertex.position.x());
        minimumY = std::min(minimumY, vertex.position.y());
        maximumY = std::max(maximumY, vertex.position.y());
    }
    const bool cylinderX =
        jcut::warp3d::normalizedSurfaceMode(warp.mode) ==
        QStringLiteral("cylinder_x");
    const qreal surfaceHalfExtent = qMax<qreal>(
        0.5,
        (cylinderX ? surfaceRect.height() : surfaceRect.width()) * 0.5);
    const float meshExtent = std::max(
        0.0001f,
        cylinderX ? maximumY - minimumY : maximumX - minimumX);
    const qreal textExtent = cylinderX ? textRect.height() : textRect.width();
    const float scale = static_cast<float>(textExtent / meshExtent / surfaceHalfExtent);
    const float meshCenterX = (minimumX + maximumX) * 0.5f;
    const float meshCenterY = (minimumY + maximumY) * 0.5f;
    const float localCenterX = static_cast<float>(
        (textRect.center().x() - surfaceRect.center().x()) / surfaceHalfExtent);
    const float localCenterY = static_cast<float>(
        (textRect.center().y() - surfaceRect.center().y()) / surfaceHalfExtent);
    const float perpendicularScale = static_cast<float>(
        std::max<qreal>(0.0001, std::abs(warp.amount)));
    QVector<TitleMeshVertex> normalized = vertices;
    for (TitleMeshVertex& vertex : normalized) {
        const float localX = localCenterX + ((vertex.position.x() - meshCenterX) * scale);
        const float localY = localCenterY + ((vertex.position.y() - meshCenterY) * scale);
        vertex.position = cylinderX
            ? QVector3D(localX * perpendicularScale, localY, vertex.position.z() * scale)
            : QVector3D(localX, localY * perpendicularScale, vertex.position.z() * scale);
    }
    return normalized;
}

QRectF titleRectInSurfaceSpace(const QRectF& rect,
                               const QRectF& surfaceRect,
                               const jcut::warp3d::SurfaceWarp& warp)
{
    const bool cylinderX =
        jcut::warp3d::normalizedSurfaceMode(warp.mode) ==
        QStringLiteral("cylinder_x");
    const qreal halfExtent = qMax<qreal>(
        0.5,
        (cylinderX ? surfaceRect.height() : surfaceRect.width()) * 0.5);
    QRectF local((rect.left() - surfaceRect.center().x()) / halfExtent,
                 (rect.top() - surfaceRect.center().y()) / halfExtent,
                 rect.width() / halfExtent,
                 rect.height() / halfExtent);
    const qreal perpendicularScale =
        qMax<qreal>(0.0001, std::abs(warp.amount));
    if (cylinderX) {
        return QRectF(local.x() * perpendicularScale,
                      local.y(),
                      local.width() * perpendicularScale,
                      local.height());
    }
    return QRectF(local.x(),
                  local.y() * perpendicularScale,
                  local.width(),
                  local.height() * perpendicularScale);
}

QRectF titleBackgroundRectInSurfaceSpace(const QRectF& rect,
                                         const QRectF& surfaceRect,
                                         const jcut::warp3d::SurfaceWarp& warp,
                                         bool fullCylinderBackground)
{
    QRectF localRect = titleRectInSurfaceSpace(rect, surfaceRect, warp);
    if (!fullCylinderBackground) {
        return localRect;
    }
    const QString mode = jcut::warp3d::normalizedSurfaceMode(warp.mode);
    if (mode != QStringLiteral("cylinder_y") && mode != QStringLiteral("cylinder_x")) {
        return localRect;
    }
    const qreal circumference =
        (2.0 * M_PI * qMax<qreal>(0.05, std::abs(warp.radius))) /
        qMax<qreal>(0.0001, std::abs(warp.amount));
    if (mode == QStringLiteral("cylinder_y")) {
        localRect.setLeft(localRect.center().x() - circumference * 0.5);
        localRect.setWidth(circumference);
    } else {
        localRect.setTop(localRect.center().y() - circumference * 0.5);
        localRect.setHeight(circumference);
    }
    return localRect;
}

qreal titleSurfacePixelScale(const QRectF& surfaceRect,
                             const jcut::warp3d::SurfaceWarp& warp)
{
    const bool cylinderX =
        jcut::warp3d::normalizedSurfaceMode(warp.mode) ==
        QStringLiteral("cylinder_x");
    return qMax<qreal>(
        0.5,
        (cylinderX ? surfaceRect.height() : surfaceRect.width()) * 0.5);
}

QVector<TitleMeshVertex> cameraFacingCylinderTriangles(
    const QVector<TitleMeshVertex>& vertices,
    const jcut::warp3d::SurfaceWarp& warp,
    qreal yawDegrees,
    qreal pitchDegrees)
{
    const QString mode = jcut::warp3d::normalizedSurfaceMode(warp.mode);
    if ((mode != QStringLiteral("cylinder_x") &&
         mode != QStringLiteral("cylinder_y")) ||
        vertices.size() < 3) {
        return vertices;
    }

    const float yaw = qDegreesToRadians(static_cast<float>(yawDegrees));
    const float pitch = qDegreesToRadians(static_cast<float>(pitchDegrees));
    const float cy = std::cos(yaw);
    const float sy = std::sin(yaw);
    const float cx = std::cos(pitch);
    const float sx = std::sin(pitch);
    const float windingSign = warp.amount < 0.0 ? -1.0f : 1.0f;
    auto cameraNormalZ = [&](const QVector3D& normal) {
        const float zAfterYaw = -sy * normal.x() + cy * normal.z();
        return sx * normal.y() + cx * zAfterYaw;
    };

    QVector<TitleMeshVertex> facing;
    facing.reserve(vertices.size());
    for (int i = 0; i + 2 < vertices.size(); i += 3) {
        const QVector3D ab = vertices.at(i + 1).position - vertices.at(i).position;
        const QVector3D ac = vertices.at(i + 2).position - vertices.at(i).position;
        const QVector3D normal = QVector3D::crossProduct(ab, ac);
        if (cameraNormalZ(normal) * windingSign > 0.000001f) {
            facing.push_back(vertices.at(i));
            facing.push_back(vertices.at(i + 1));
            facing.push_back(vertices.at(i + 2));
        }
    }
    return facing;
}

QVector<TitleMeshVertex> verticesForTitleDepthPass(const QVector<TitleMeshVertex>& vertices,
                                                   VulkanTextRenderer::TitleDepthPass depthPass,
                                                   const EvaluatedTitle& title,
                                                   const jcut::warp3d::SurfaceWarp& warp,
                                                   qreal worldScale)
{
    if (depthPass == VulkanTextRenderer::TitleDepthPass::All || vertices.size() < 3) {
        return vertices;
    }
    const QString mode = jcut::warp3d::normalizedSurfaceMode(warp.mode);
    const bool cylinder = mode == QStringLiteral("cylinder_x") ||
                          mode == QStringLiteral("cylinder_y");
    QMatrix4x4 deformation;
    deformation.setToIdentity();
    deformation(0, 1) = static_cast<float>(qBound<qreal>(-2.0, title.warpX, 2.0));
    deformation(1, 0) = static_cast<float>(qBound<qreal>(-2.0, title.warpY, 2.0));
    deformation(2, 0) = static_cast<float>(qBound<qreal>(-2.0, title.warpPerspective, 2.0));
    QMatrix4x4 rotation;
    rotation.setToIdentity();
    rotation.rotate(static_cast<float>(title.vulkan3DYawDegrees), 0.0f, 1.0f, 0.0f);
    rotation.rotate(static_cast<float>(title.vulkan3DPitchDegrees), 1.0f, 0.0f, 0.0f);
    rotation.rotate(static_cast<float>(title.vulkan3DRollDegrees), 0.0f, 0.0f, 1.0f);
    const float cylinderCenterOffset = cylinder
        ? static_cast<float>(std::max<qreal>(0.05, std::abs(warp.radius)))
        : 0.0f;
    const float depthOffset = static_cast<float>(
        qBound<qreal>(-3.0, title.vulkan3DDepth, 3.0));
    const float scale = static_cast<float>(qMax<qreal>(0.0001, worldScale));
    auto subjectRelativeCameraZ = [&](const TitleMeshVertex& vertex) {
        QVector3D centered = vertex.position;
        centered.setZ(centered.z() + cylinderCenterOffset);
        QVector4D transformed(centered * scale, 1.0f);
        transformed = deformation * transformed;
        transformed.setZ(transformed.z() + depthOffset);
        return (rotation * transformed).z();
    };
    QVector<TitleMeshVertex> filtered;
    filtered.reserve(vertices.size());
    for (int i = 0; i + 2 < vertices.size(); i += 3) {
        const float centroidZ =
            (subjectRelativeCameraZ(vertices.at(i)) +
             subjectRelativeCameraZ(vertices.at(i + 1)) +
             subjectRelativeCameraZ(vertices.at(i + 2))) / 3.0f;
        const bool behindSubject = centroidZ < -0.0001f;
        if ((depthPass == VulkanTextRenderer::TitleDepthPass::BehindSubject && behindSubject) ||
            (depthPass == VulkanTextRenderer::TitleDepthPass::InFrontOfSubject && !behindSubject)) {
            filtered.push_back(vertices.at(i));
            filtered.push_back(vertices.at(i + 1));
            filtered.push_back(vertices.at(i + 2));
        }
    }
    return filtered;
}

QVector<TitleMeshVertex> titleSurfaceRectMesh(const QRectF& localRect,
                                              int requestedSegments)
{
    const int segments = qBound(1, requestedSegments, 256);
    QVector<TitleMeshVertex> vertices;
    vertices.reserve(segments * 6);
    auto vertex = [](qreal x, qreal u) {
        return TitleMeshVertex{
            QVector3D(static_cast<float>(x), 0.0f, 0.0f),
            QVector3D(0.0f, 0.0f, 1.0f),
            QVector2D(static_cast<float>(u), 0.0f),
            QVector3D(),
            QVector3D()};
    };
    for (int i = 0; i < segments; ++i) {
        const qreal u0 = static_cast<qreal>(i) / segments;
        const qreal u1 = static_cast<qreal>(i + 1) / segments;
        const qreal x0 = localRect.left() + (u0 * localRect.width());
        const qreal x1 = localRect.left() + (u1 * localRect.width());
        TitleMeshVertex a = vertex(x0, u0);
        TitleMeshVertex b = vertex(x1, u1);
        TitleMeshVertex c = vertex(x0, u0);
        TitleMeshVertex d = vertex(x1, u1);
        a.position.setY(static_cast<float>(localRect.top()));
        b.position.setY(static_cast<float>(localRect.top()));
        c.position.setY(static_cast<float>(localRect.bottom()));
        d.position.setY(static_cast<float>(localRect.bottom()));
        a.uv.setY(0.0f);
        b.uv.setY(0.0f);
        c.uv.setY(1.0f);
        d.uv.setY(1.0f);
        a.barycentric = {1.0f, 0.0f, 0.0f};
        b.barycentric = {0.0f, 1.0f, 0.0f};
        c.barycentric = {0.0f, 0.0f, 1.0f};
        const QVector3D firstTriangleEdges(
            0.0f,
            i == 0 ? 1.0f : 0.0f,
            1.0f);
        a.edgeMask = firstTriangleEdges;
        b.edgeMask = firstTriangleEdges;
        c.edgeMask = firstTriangleEdges;
        TitleMeshVertex c2 = c;
        TitleMeshVertex b2 = b;
        TitleMeshVertex d2 = d;
        c2.barycentric = {1.0f, 0.0f, 0.0f};
        b2.barycentric = {0.0f, 1.0f, 0.0f};
        d2.barycentric = {0.0f, 0.0f, 1.0f};
        const QVector3D secondTriangleEdges(
            i + 1 == segments ? 1.0f : 0.0f,
            1.0f,
            0.0f);
        c2.edgeMask = secondTriangleEdges;
        b2.edgeMask = secondTriangleEdges;
        d2.edgeMask = secondTriangleEdges;
        vertices.push_back(a);
        vertices.push_back(b);
        vertices.push_back(c);
        vertices.push_back(c2);
        vertices.push_back(b2);
        vertices.push_back(d2);
    }
    return vertices;
}
constexpr int kGlyphPadding = 2;
constexpr uint32_t kTextPushSize = sizeof(VulkanTextPipeline::Push);
constexpr size_t kMaxResidentGpuTextAtlases = 8;
constexpr qsizetype kMaxResidentGpuTextAtlasBytes = 128 * 1024 * 1024;

struct FreeTypeLibrary {
    FT_Library library = nullptr;
    FreeTypeLibrary() { FT_Init_FreeType(&library); }
    ~FreeTypeLibrary()
    {
        if (library) {
            FT_Done_FreeType(library);
        }
    }
};

FreeTypeLibrary& ftLibraryHolder()
{
    static FreeTypeLibrary holder;
    return holder;
}

struct ResolvedFontFace {
    QString path;
    int faceIndex = 0;
};

QString normalizedFontFamily(const QString& family)
{
    const QString trimmed = family.trimmed();
    return trimmed.isEmpty() ? QStringLiteral("DejaVu Sans") : trimmed;
}

ResolvedFontFace resolveFontFaceUncached(const QString& family, bool bold)
{
    FcPattern* pattern = FcPatternCreate();
    if (!pattern) {
        return {};
    }
    const QByteArray familyUtf8 = normalizedFontFamily(family).toUtf8();
    FcPatternAddString(pattern, FC_FAMILY, reinterpret_cast<const FcChar8*>(familyUtf8.constData()));
    FcPatternAddInteger(pattern, FC_WEIGHT, bold ? FC_WEIGHT_BOLD : FC_WEIGHT_REGULAR);
    FcPatternAddInteger(pattern, FC_SLANT, FC_SLANT_ROMAN);
    FcConfigSubstitute(nullptr, pattern, FcMatchPattern);
    FcDefaultSubstitute(pattern);
    FcResult result = FcResultNoMatch;
    FcPattern* match = FcFontMatch(nullptr, pattern, &result);
    FcPatternDestroy(pattern);
    if (!match) {
        return {};
    }
    FcChar8* file = nullptr;
    ResolvedFontFace resolved;
    if (FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch && file) {
        resolved.path = QString::fromUtf8(reinterpret_cast<const char*>(file));
    }
    int faceIndex = 0;
    if (FcPatternGetInteger(match, FC_INDEX, 0, &faceIndex) == FcResultMatch) {
        resolved.faceIndex = qMax(0, faceIndex);
    }
    FcPatternDestroy(match);
    return resolved;
}

ResolvedFontFace cachedResolvedFontFace(const QString& family, bool bold)
{
    static QMutex mutex;
    static QHash<QString, ResolvedFontFace> cache;
    const QString key = normalizedFontFamily(family) + QLatin1Char('|') +
        (bold ? QLatin1String("bold") : QLatin1String("regular"));
    {
        QMutexLocker locker(&mutex);
        const auto it = cache.constFind(key);
        if (it != cache.constEnd()) {
            return it.value();
        }
    }

    const ResolvedFontFace resolved = resolveFontFaceUncached(family, bold);
    {
        QMutexLocker locker(&mutex);
        cache.insert(key, resolved);
    }
    return resolved;
}

struct FaceGuard {
    FT_Face face = nullptr;
    QByteArray fontData;
    ~FaceGuard()
    {
        if (face) {
            FT_Done_Face(face);
        }
    }
};

QByteArray cachedFontData(const QString& path)
{
    static QMutex mutex;
    static QHash<QString, QByteArray> cache;
    {
        QMutexLocker locker(&mutex);
        const auto it = cache.constFind(path);
        if (it != cache.constEnd()) {
            return it.value();
        }
    }

    QFile file(path);
    const QByteArray loaded = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
    {
        QMutexLocker locker(&mutex);
        const auto existing = cache.constFind(path);
        if (existing != cache.constEnd()) {
            return existing.value();
        }
        cache.insert(path, loaded);
        return loaded;
    }
}

bool loadFace(const QString& family, bool bold, int pixelSize, FaceGuard* guard)
{
    if (!guard || !ftLibraryHolder().library || pixelSize <= 0) {
        return false;
    }
    const ResolvedFontFace resolved = cachedResolvedFontFace(family, bold);
    if (resolved.path.isEmpty()) {
        return false;
    }
    guard->fontData = cachedFontData(resolved.path);
    if (guard->fontData.isEmpty() ||
        FT_New_Memory_Face(ftLibraryHolder().library,
                           reinterpret_cast<const FT_Byte*>(guard->fontData.constData()),
                           static_cast<FT_Long>(guard->fontData.size()),
                           resolved.faceIndex,
                           &guard->face) != 0 ||
        !guard->face) {
        return false;
    }
    if (FT_Select_Charmap(guard->face, FT_ENCODING_UNICODE) != 0 ||
        FT_Set_Pixel_Sizes(guard->face, 0, pixelSize) != 0) {
        return false;
    }
    return true;
}

QString rectKey(const QRectF& rect)
{
    return QString::number(rect.x(), 'f', 3) + QLatin1Char(',') +
        QString::number(rect.y(), 'f', 3) + QLatin1Char(',') +
        QString::number(rect.width(), 'f', 3) + QLatin1Char(',') +
        QString::number(rect.height(), 'f', 3);
}

QString speakerLabelLayoutKey(const QSize& outputSize, const render_detail::SpeakerLabelOverlaySpec& spec)
{
    const QString material =
        QStringLiteral("speaker-label-layout-v1|") +
        QString::number(outputSize.width()) + QLatin1Char('x') + QString::number(outputSize.height()) + QLatin1Char('|') +
        spec.name + QLatin1Char('|') +
        spec.organization + QLatin1Char('|') +
        QString::number(spec.showName ? 1 : 0) + QLatin1Char('|') +
        QString::number(spec.showOrganization ? 1 : 0) + QLatin1Char('|') +
        QString::number(spec.nameTextScale, 'f', 4) + QLatin1Char('|') +
        QString::number(spec.organizationTextScale, 'f', 4) + QLatin1Char('|') +
        QString::number(spec.nameVerticalPosition, 'f', 4) + QLatin1Char('|') +
        QString::number(spec.organizationVerticalPosition, 'f', 4) + QLatin1Char('|') +
        spec.fontFamily + QLatin1Char('|') +
        QString::number(static_cast<quint32>(spec.nameColor.rgba())) + QLatin1Char('|') +
        QString::number(static_cast<quint32>(spec.organizationColor.rgba())) + QLatin1Char('|') +
        QString::number(static_cast<quint32>(spec.backgroundColor.rgba())) + QLatin1Char('|') +
        QString::number(static_cast<quint32>(spec.borderColor.rgba())) + QLatin1Char('|') +
        QString::number(spec.backgroundCornerRadius, 'f', 2) + QLatin1Char('|') +
        QString::number(spec.borderWidth, 'f', 2) + QLatin1Char('|') +
        QString::number(spec.showShadow ? 1 : 0) + QLatin1Char('|') +
        QString::number(static_cast<int>(spec.textExtrudeMode)) + QLatin1Char('|') +
        QString::number(spec.textExtrudeDepth, 'f', 3) + QLatin1Char('|') +
        QString::number(spec.textExtrudeBevelScale, 'f', 3) + QLatin1Char('|') +
        QString::number(static_cast<quint32>(spec.shadowColor.rgba()));
    return QString::fromLatin1(QCryptographicHash::hash(material.toUtf8(), QCryptographicHash::Sha1).toHex());
}

QString transcriptOverlayLayoutKey(const QSize& outputSize,
                                   const TimelineClip& clip,
                                   const TranscriptOverlayLayout& layout,
                                   const QRectF& outputRect,
                                   const QString& speakerTitle)
{
    QString layoutMaterial;
    for (const TranscriptOverlayLine& line : layout.lines) {
        layoutMaterial += line.words.join(QLatin1Char(' '));
        layoutMaterial += QLatin1Char('#');
        layoutMaterial += QString::number(line.activeWord);
        layoutMaterial += QLatin1Char('|');
    }
    const QString material =
        QStringLiteral("transcript-layout-v2|") +
        clip.id + QLatin1Char('|') +
        QString::number(outputSize.width()) + QLatin1Char('x') + QString::number(outputSize.height()) + QLatin1Char('|') +
        rectKey(outputRect) + QLatin1Char('|') +
        speakerTitle + QLatin1Char('|') +
        QString::number(static_cast<int>(clip.transcriptOverlay.textExtrudeMode)) + QLatin1Char('|') +
        QString::number(clip.transcriptOverlay.textExtrudeDepth, 'f', 3) + QLatin1Char('|') +
        QString::number(clip.transcriptOverlay.textExtrudeBevelScale, 'f', 3) + QLatin1Char('|') +
        transcriptOverlayStyleCacheMaterial(clip) + QLatin1Char('|') +
        layoutMaterial;
    return QString::fromLatin1(QCryptographicHash::hash(material.toUtf8(), QCryptographicHash::Sha1).toHex());
}

struct TranscriptAtlasCodepoints {
    QVector<uint> body;
    QVector<uint> title;
};

TranscriptAtlasCodepoints transcriptAtlasCodepoints(
    const TranscriptOverlayLayout& layout,
    const QString& speakerTitle)
{
    QSet<uint> body;
    QSet<uint> title;
    // Transcript copy and speaker titles overwhelmingly use printable ASCII.
    // Keeping that repertoire resident makes the atlas a font/style resource,
    // rather than allocating a new Vulkan image for every spoken phrase.
    for (uint codepoint = 32; codepoint <= 126; ++codepoint) {
        body.insert(codepoint);
        title.insert(codepoint);
    }
    for (const TranscriptOverlayLine& line : layout.lines) {
        for (const QString& word : line.words) {
            for (uint codepoint : word.toUcs4()) {
                if (codepoint < 32 || codepoint > 126) {
                    body.insert(codepoint);
                }
            }
        }
    }
    for (uint codepoint : speakerTitle.toUcs4()) {
        if (codepoint < 32 || codepoint > 126) {
            title.insert(codepoint);
        }
    }
    TranscriptAtlasCodepoints result{body.values(), title.values()};
    std::sort(result.body.begin(), result.body.end());
    std::sort(result.title.begin(), result.title.end());
    return result;
}

QString transcriptOverlayAtlasKey(const TimelineClip& clip,
                                  const TranscriptOverlayLayout& layout,
                                  const QString& speakerTitle)
{
    const TranscriptAtlasCodepoints codepoints =
        transcriptAtlasCodepoints(layout, speakerTitle);
    auto codepointMaterial = [](const QVector<uint>& values) {
        QStringList parts;
        parts.reserve(values.size());
        for (uint value : values) {
            parts.push_back(QString::number(value));
        }
        return parts.join(QLatin1Char(','));
    };
    const auto& overlay = clip.transcriptOverlay;
    const int bodyPixelSize = qMax(1, static_cast<int>(std::round(overlay.fontPointSize)));
    const int titlePixelSize = qMax(1, static_cast<int>(std::round(overlay.fontPointSize * 0.62)));
    const QString material =
        QStringLiteral("transcript-atlas-v2|") +
        overlay.fontFamily + QLatin1Char('|') +
        QString::number(bodyPixelSize) + QLatin1Char('|') +
        QString::number(titlePixelSize) + QLatin1Char('|') +
        QString::number(overlay.bold ? 1 : 0) + QLatin1Char('|') +
        QString::number(static_cast<int>(overlay.textExtrudeMode)) + QLatin1Char('|') +
        QString::number(overlay.textExtrudeBevelScale, 'f', 3) + QLatin1Char('|') +
        codepointMaterial(codepoints.body) + QLatin1Char('|') +
        codepointMaterial(codepoints.title);
    return QString::fromLatin1(QCryptographicHash::hash(material.toUtf8(), QCryptographicHash::Sha1).toHex());
}

QString glyphKey(uint codepoint, bool bold, int pixelSize)
{
    return QString::number(codepoint) + QLatin1Char('|') +
        (bold ? QLatin1String("b") : QLatin1String("r")) + QLatin1Char('|') +
        QString::number(pixelSize);
}

qreal measureText(FT_Face face, const QString& text)
{
    if (!face || text.isEmpty()) {
        return 0.0;
    }
    qreal width = 0.0;
    FT_UInt previous = 0;
    for (uint codepoint : text.toUcs4()) {
        const FT_UInt glyphIndex = FT_Get_Char_Index(face, codepoint);
        if (FT_HAS_KERNING(face) && previous && glyphIndex) {
            FT_Vector delta{};
            FT_Get_Kerning(face, previous, glyphIndex, FT_KERNING_DEFAULT, &delta);
            width += static_cast<qreal>(delta.x) / 64.0;
        }
        if (FT_Load_Glyph(face, glyphIndex, FT_LOAD_DEFAULT) == 0) {
            width += static_cast<qreal>(face->glyph->advance.x) / 64.0;
        }
        previous = glyphIndex;
    }
    return width;
}

QStringList wrapText(FT_Face face, const QString& text, qreal maxWidth)
{
    const QString normalized = text.simplified();
    if (normalized.isEmpty()) {
        return {};
    }
    const QStringList words = normalized.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    QStringList lines;
    QString current;
    for (const QString& word : words) {
        const QString candidate = current.isEmpty() ? word : current + QLatin1Char(' ') + word;
        if (!current.isEmpty() && measureText(face, candidate) > maxWidth) {
            lines.push_back(current);
            current = word;
        } else {
            current = candidate;
        }
    }
    if (!current.isEmpty()) {
        lines.push_back(current);
    }
    return lines;
}

void blendAtlasPixel(render_detail::OverlayImage* image, int x, int y, unsigned char alpha)
{
    if (!image || x < 0 || y < 0 || x >= image->width || y >= image->height) {
        return;
    }
    const int index = ((y * image->width) + x) * 4;
    image->rgbaPremultiplied[index + 0] = static_cast<char>(255);
    image->rgbaPremultiplied[index + 1] = static_cast<char>(255);
    image->rgbaPremultiplied[index + 2] = static_cast<char>(255);
    image->rgbaPremultiplied[index + 3] = static_cast<char>(
        std::max<int>(static_cast<unsigned char>(image->rgbaPremultiplied[index + 3]), alpha));
}

QImage defaultPatternTile(const QColor& base, int size)
{
    QImage image(size, size, QImage::Format_RGBA8888);
    const QColor hi = base.isValid() ? base.lighter(145) : QColor(Qt::white);
    const QColor lo = base.isValid() ? base.darker(165) : QColor(80, 160, 220);
    for (int y = 0; y < size; ++y) {
        auto* row = image.scanLine(y);
        for (int x = 0; x < size; ++x) {
            const bool stripe = ((x + y) / qMax(2, size / 10)) % 2 == 0;
            const bool dot = ((x / qMax(2, size / 8)) + (y / qMax(2, size / 8))) % 3 == 0;
            QColor c = stripe ? hi : lo;
            if (dot) {
                c = c.lighter(128);
            }
            row[x * 4 + 0] = static_cast<uchar>(c.red());
            row[x * 4 + 1] = static_cast<uchar>(c.green());
            row[x * 4 + 2] = static_cast<uchar>(c.blue());
            row[x * 4 + 3] = 255;
        }
    }
    return image;
}

QRectF packPatternTile(render_detail::OverlayImage* atlas,
                       const QString& imagePath,
                       const QColor& fallbackColor,
                       int slot)
{
    if (!atlas || atlas->width <= 0 || atlas->height <= 0 ||
        atlas->rgbaPremultiplied.size() < atlas->width * atlas->height * 4) {
        return QRectF(0.0, 0.0, 1.0 / kAtlasSize, 1.0 / kAtlasSize);
    }
    constexpr int kPatternSize = 192;
    constexpr int kPatternGap = 12;
    const int x0 = atlas->width - kPatternSize - kPatternGap;
    const int y0 = atlas->height - ((slot + 1) * (kPatternSize + kPatternGap));
    if (x0 < 0 || y0 < 0) {
        return QRectF(0.0, 0.0, 1.0 / kAtlasSize, 1.0 / kAtlasSize);
    }
    QImage source;
    if (!imagePath.trimmed().isEmpty()) {
        source.load(imagePath.trimmed());
    }
    if (source.isNull()) {
        source = defaultPatternTile(fallbackColor, kPatternSize);
    }
    QImage tile = source.convertToFormat(QImage::Format_RGBA8888)
        .scaled(kPatternSize, kPatternSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    for (int y = 0; y < tile.height(); ++y) {
        const uchar* src = tile.constScanLine(y);
        for (int x = 0; x < tile.width(); ++x) {
            const int dstIndex = (((y0 + y) * atlas->width) + (x0 + x)) * 4;
            atlas->rgbaPremultiplied[dstIndex + 0] = static_cast<char>(src[x * 4 + 0]);
            atlas->rgbaPremultiplied[dstIndex + 1] = static_cast<char>(src[x * 4 + 1]);
            atlas->rgbaPremultiplied[dstIndex + 2] = static_cast<char>(src[x * 4 + 2]);
            atlas->rgbaPremultiplied[dstIndex + 3] = static_cast<char>(src[x * 4 + 3]);
        }
    }
    return QRectF(static_cast<qreal>(x0) / atlas->width,
                  static_cast<qreal>(y0) / atlas->height,
                  static_cast<qreal>(kPatternSize) / atlas->width,
                  static_cast<qreal>(kPatternSize) / atlas->height);
}

QRectF packLogoTile(render_detail::OverlayImage* atlas, const QString& imagePath)
{
    if (!atlas || imagePath.trimmed().isEmpty() || atlas->width <= 0 || atlas->height <= 0 ||
        atlas->rgbaPremultiplied.size() < atlas->width * atlas->height * 4) {
        return {};
    }
    constexpr int kLogoSize = 160;
    constexpr int kPatternSize = 192;
    constexpr int kPatternGap = 12;
    const int x0 = atlas->width - kLogoSize - kPatternGap;
    const int y0 = atlas->height - (2 * (kPatternSize + kPatternGap)) - kLogoSize - kPatternGap;
    if (x0 < 0 || y0 < 0) {
        return {};
    }
    QImage source(imagePath.trimmed());
    if (source.isNull()) {
        return {};
    }
    QImage tile = source.convertToFormat(QImage::Format_RGBA8888)
        .scaled(kLogoSize, kLogoSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    const int dx = x0 + ((kLogoSize - tile.width()) / 2);
    const int dy = y0 + ((kLogoSize - tile.height()) / 2);
    for (int y = 0; y < tile.height(); ++y) {
        const uchar* src = tile.constScanLine(y);
        for (int x = 0; x < tile.width(); ++x) {
            const int dstIndex = (((dy + y) * atlas->width) + (dx + x)) * 4;
            atlas->rgbaPremultiplied[dstIndex + 0] = static_cast<char>(src[x * 4 + 0]);
            atlas->rgbaPremultiplied[dstIndex + 1] = static_cast<char>(src[x * 4 + 1]);
            atlas->rgbaPremultiplied[dstIndex + 2] = static_cast<char>(src[x * 4 + 2]);
            atlas->rgbaPremultiplied[dstIndex + 3] = static_cast<char>(src[x * 4 + 3]);
        }
    }
    // Return the tight image rectangle.  A square UV would stretch wide or
    // tall banners when their display rectangle preserves source aspect.
    return QRectF(static_cast<qreal>(dx) / atlas->width,
                  static_cast<qreal>(dy) / atlas->height,
                  static_cast<qreal>(tile.width()) / atlas->width,
                  static_cast<qreal>(tile.height()) / atlas->height);
}

VkClearValue clearValueForColor(const QColor& color)
{
    VkClearValue value{};
    value.color.float32[0] = static_cast<float>(color.redF() * color.alphaF());
    value.color.float32[1] = static_cast<float>(color.greenF() * color.alphaF());
    value.color.float32[2] = static_cast<float>(color.blueF() * color.alphaF());
    value.color.float32[3] = static_cast<float>(color.alphaF());
    return value;
}

QColor colorWithOpacity(QColor color, qreal opacity)
{
    if (!color.isValid()) {
        color = QColor(Qt::black);
    }
    color.setAlphaF(qBound<qreal>(0.0, opacity, 1.0));
    return color;
}

QColor colorWithMultipliedOpacity(QColor color, qreal opacityMultiplier)
{
    if (!color.isValid()) {
        color = QColor(Qt::black);
    }
    color.setAlphaF(qBound<qreal>(
        0.0,
        color.alphaF() * qBound<qreal>(0.0, opacityMultiplier, 1.0),
        1.0));
    return color;
}

bool transcriptSubtitleEffectSupported(ClipEffectPreset preset)
{
    switch (preset) {
    case ClipEffectPreset::RgbSplit:
    case ClipEffectPreset::NeonGlow:
    case ClipEffectPreset::SobelEdges:
    case ClipEffectPreset::HalftoneMosaic:
    case ClipEffectPreset::GlassRefraction:
        return true;
    case ClipEffectPreset::None:
    case ClipEffectPreset::NewsLogoTicker:
    case ClipEffectPreset::PersonOrbit:
    case ClipEffectPreset::AlternatingMotionBackground:
    case ClipEffectPreset::FreezePattern:
    case ClipEffectPreset::StepRepeat:
    case ClipEffectPreset::StepRepeatFill:
    case ClipEffectPreset::SourceMosaicGrid:
    case ClipEffectPreset::SourceMosaicStagger:
    case ClipEffectPreset::SourceMosaicHex:
    case ClipEffectPreset::SourceMosaicRadial:
    case ClipEffectPreset::SourceMosaicFlow:
    case ClipEffectPreset::DirectionalTrimTicker:
    case ClipEffectPreset::SourceTile:
    case ClipEffectPreset::Vulkan3DSynth:
    case ClipEffectPreset::DifferenceMatte:
    case ClipEffectPreset::TemporalEcho:
    case ClipEffectPreset::MirrorRing:
    case ClipEffectPreset::Tessellation:
    case ClipEffectPreset::Kaleidoscope:
    case ClipEffectPreset::HexagonalPrism:
    case ClipEffectPreset::Droste:
    case ClipEffectPreset::RecursiveZoomTile:
    case ClipEffectPreset::RecursiveZoomTunnel:
    case ClipEffectPreset::RecursiveZoomMirrorBox:
    case ClipEffectPreset::RecursiveZoomSpiral:
    case ClipEffectPreset::RecursiveZoomKaleidoscope:
    case ClipEffectPreset::RecursiveZoomRadialRepeat:
    case ClipEffectPreset::RecursiveZoomPixelMosaic:
    case ClipEffectPreset::PolarTunnel:
    case ClipEffectPreset::TinyPlanet:
    case ClipEffectPreset::InfiniteMirror:
    case ClipEffectPreset::QuadMirror:
    case ClipEffectPreset::SlitScan:
    case ClipEffectPreset::DisplacementMap:
    case ClipEffectPreset::TwirlVortex:
    case ClipEffectPreset::RippleShockwave:
    case ClipEffectPreset::PixelSorting:
    case ClipEffectPreset::DatamoshGlitch:
    case ClipEffectPreset::SpeakerMaskDilation:
    case ClipEffectPreset::SpeakerMaskDilationPulse:
    case ClipEffectPreset::SpeakerMaskDilationRings:
    case ClipEffectPreset::DirectionalFrameEcho:
        return false;
    }
    return false;
}

QColor colorWithRgb(qreal red, qreal green, qreal blue, qreal alpha)
{
    QColor color;
    color.setRgbF(qBound<qreal>(0.0, red, 1.0),
                  qBound<qreal>(0.0, green, 1.0),
                  qBound<qreal>(0.0, blue, 1.0),
                  qBound<qreal>(0.0, alpha, 1.0));
    return color;
}

int materialStyleId(TitleMaterialStyle style)
{
    switch (style) {
    case TitleMaterialStyle::Neon:
        return 1;
    case TitleMaterialStyle::DiagonalStripes:
        return 2;
    case TitleMaterialStyle::Grid:
        return 3;
    case TitleMaterialStyle::ImagePattern:
        return 4;
    case TitleMaterialStyle::Solid:
    default:
        return 0;
    }
}

constexpr int kTitleImageBackgroundMaterial = 5;

bool titleBackgroundCanUseFullCylinder(int materialStyle)
{
    return materialStyle != kTitleImageBackgroundMaterial;
}

QVector<qreal> textExtrusionLayerOffsets(TextExtrudeMode mode, qreal depth)
{
    QVector<qreal> offsets;
    if (mode == TextExtrudeMode::None || depth <= 0.001) return offsets;
    const bool stacked = mode == TextExtrudeMode::StackedCopies;
    const int sparseLayers = qBound(1, static_cast<int>(std::ceil(depth * 24.0)), 12);
    const qreal totalDepth = stacked
        ? qBound<qreal>(0.6, depth * 8.0, 4.5) * sparseLayers
        : qBound<qreal>(1.0, depth * 18.0, 36.0);
    const int layers = stacked
        ? sparseLayers
        : qBound(2, static_cast<int>(std::ceil(totalDepth / 0.65)), 64);
    offsets.reserve(layers);
    for (int layer = layers; layer >= 1; --layer) {
        offsets.push_back(totalDepth * static_cast<qreal>(layer) / layers);
    }
    return offsets;
}

QVector<QPointF> dilationOffsets(qreal radius)
{
    QVector<QPointF> offsets;
    const int rings = qBound(0, static_cast<int>(std::ceil(radius)), 24);
    if (rings <= 0) {
        return offsets;
    }

    constexpr qreal kPi = 3.14159265358979323846;
    constexpr int kSamplesPerRing = 16;
    offsets.reserve(rings * kSamplesPerRing);
    auto containsOffset = [&offsets](const QPointF& candidate) {
        for (const QPointF& offset : offsets) {
            if (qFuzzyCompare(offset.x() + 1.0, candidate.x() + 1.0) &&
                qFuzzyCompare(offset.y() + 1.0, candidate.y() + 1.0)) {
                return true;
            }
        }
        return false;
    };

    for (int ring = 1; ring <= rings; ++ring) {
        const qreal ringRadius = qMin<qreal>(radius, ring);
        for (int sample = 0; sample < kSamplesPerRing; ++sample) {
            const qreal angle = (2.0 * kPi * sample) / kSamplesPerRing;
            QPointF offset(std::round(std::cos(angle) * ringRadius),
                           std::round(std::sin(angle) * ringRadius));
            if ((qFuzzyIsNull(offset.x()) && qFuzzyIsNull(offset.y())) ||
                containsOffset(offset)) {
                continue;
            }
            offsets.push_back(offset);
        }
    }
    return offsets;
}

void mvpForScreenRect(const QRectF& rect, const QSize& swapSize, float outMvp[16])
{
    const float fullW = static_cast<float>(std::max(1, swapSize.width()));
    const float fullH = static_cast<float>(std::max(1, swapSize.height()));
    const float halfW = static_cast<float>(std::max<qreal>(1.0, rect.width())) * 0.5f;
    const float halfH = static_cast<float>(std::max<qreal>(1.0, rect.height())) * 0.5f;
    const float cx = static_cast<float>(rect.center().x());
    const float cy = static_cast<float>(rect.center().y());
    const float m[16] = {
        (2.0f * halfW) / fullW, 0.f, 0.f, 0.f,
        0.f, (2.0f * halfH) / fullH, 0.f, 0.f,
        0.f, 0.f, 1.f, 0.f,
        (2.0f * cx / fullW) - 1.0f,
        (2.0f * cy / fullH) - 1.0f,
        0.f,
        1.f
    };
    std::copy(std::begin(m), std::end(m), outMvp);
}

QMatrix4x4 outputNdcToSwapNdc(const QSize& outputSize,
                              const QRectF& outputTargetRect,
                              const QSize& swapSize)
{
    const qreal outputW = qMax<qreal>(1.0, outputSize.width());
    const qreal outputH = qMax<qreal>(1.0, outputSize.height());
    const qreal swapW = qMax<qreal>(1.0, swapSize.width());
    const qreal swapH = qMax<qreal>(1.0, swapSize.height());
    const qreal scaleX = outputTargetRect.width() / outputW;
    const qreal scaleY = outputTargetRect.height() / outputH;
    const qreal centerX =
        outputTargetRect.left() + (outputW * scaleX * 0.5);
    const qreal centerY =
        outputTargetRect.top() + (outputH * scaleY * 0.5);

    QMatrix4x4 matrix;
    matrix.setToIdentity();
    matrix(0, 0) = static_cast<float>((outputW * scaleX) / swapW);
    matrix(1, 1) = static_cast<float>((outputH * scaleY) / swapH);
    matrix(0, 3) = static_cast<float>((2.0 * centerX / swapW) - 1.0);
    matrix(1, 3) = static_cast<float>((2.0 * centerY / swapH) - 1.0);
    return matrix;
}

void mvpForTitle3DRect(const QRectF& rect,
                       const QPointF& titleCenter,
                       const QSize& projectionSize,
                       const EvaluatedTitle& title,
                       float outMvp[16])
{
    const qreal w = qMax<qreal>(1.0, projectionSize.width());
    const qreal h = qMax<qreal>(1.0, projectionSize.height());
    const qreal aspect = w / h;
    const float cameraDistance = 5.2f;
    const float fovDegrees = 43.0f;
    const qreal halfViewH = std::tan((fovDegrees * M_PI / 180.0) * 0.5) * cameraDistance;
    const qreal halfViewW = halfViewH * aspect;
    auto screenToWorld = [&](const QPointF& point) {
        const qreal ndcX = (2.0 * point.x() / w) - 1.0;
        const qreal ndcY = (2.0 * point.y() / h) - 1.0;
        return QVector3D(static_cast<float>(ndcX * halfViewW),
                         static_cast<float>(ndcY * halfViewH),
                         0.0f);
    };
    const QVector3D centerWorld = screenToWorld(titleCenter);
    const QPointF localCenter = rect.center() - titleCenter;
    const QVector3D localWorld(static_cast<float>((localCenter.x() / w) * 2.0 * halfViewW),
                               static_cast<float>((localCenter.y() / h) * 2.0 * halfViewH),
                               0.0f);
    const qreal titleScale = qBound<qreal>(0.05, title.vulkan3DScale, 4.0);
    const QVector3D halfSize(static_cast<float>((rect.width() / w) * halfViewW * titleScale),
                             static_cast<float>((rect.height() / h) * halfViewH * titleScale),
                             1.0f);

    QMatrix4x4 projection;
    projection.perspective(fovDegrees, static_cast<float>(aspect), 0.1f, 32.0f);
    QMatrix4x4 view;
    view.lookAt(QVector3D(0.0f, 0.0f, cameraDistance),
                QVector3D(0.0f, 0.0f, 0.0f),
                QVector3D(0.0f, 1.0f, 0.0f));
    QMatrix4x4 model;
    const qreal titleDepth = qBound<qreal>(-3.0, title.vulkan3DDepth, 3.0);
    model.translate(centerWorld.x(),
                    centerWorld.y(),
                    0.0f);
    model.rotate(static_cast<float>(title.vulkan3DYawDegrees), 0.0f, 1.0f, 0.0f);
    model.rotate(static_cast<float>(title.vulkan3DPitchDegrees), 1.0f, 0.0f, 0.0f);
    model.rotate(static_cast<float>(title.vulkan3DRollDegrees), 0.0f, 0.0f, 1.0f);
    model.translate(localWorld.x(),
                    localWorld.y(),
                    static_cast<float>(titleDepth));
    QMatrix4x4 warp;
    warp.setToIdentity();
    warp(0, 1) = static_cast<float>(qBound<qreal>(-2.0, title.warpX, 2.0));
    warp(1, 0) = static_cast<float>(qBound<qreal>(-2.0, title.warpY, 2.0));
    warp(2, 0) = static_cast<float>(qBound<qreal>(-2.0, title.warpPerspective, 2.0));
    model *= warp;
    model.scale(halfSize);

    const QMatrix4x4 mvp = projection * view * model;
    std::copy(mvp.constData(), mvp.constData() + 16, outMvp);
}

qreal titleMeshWorldScale(qreal pixelHeight,
                          const QSize& projectionSize,
                          const EvaluatedTitle& title)
{
    constexpr qreal cameraDistance = 5.2;
    constexpr qreal fovDegrees = 43.0;
    const qreal halfViewH = std::tan((fovDegrees * M_PI / 180.0) * .5) * cameraDistance;
    return (pixelHeight / qMax<qreal>(1.0, projectionSize.height())) *
           2.0 * halfViewH * qBound<qreal>(.05, title.vulkan3DScale, 4.0);
}

void mvpForTitleMesh(const QPointF& center, qreal pixelHeight, const QSize& projectionSize,
                     const EvaluatedTitle& title, float outMvp[16])
{
    const qreal w = qMax<qreal>(1.0, projectionSize.width());
    const qreal h = qMax<qreal>(1.0, projectionSize.height());
    const qreal aspect = w / h;
    constexpr float cameraDistance = 5.2f;
    constexpr float fovDegrees = 43.0f;
    const qreal halfViewH = std::tan((fovDegrees * M_PI / 180.0) * .5) * cameraDistance;
    const qreal halfViewW = halfViewH * aspect;
    const QVector3D centerWorld(static_cast<float>(((2.0 * center.x() / w) - 1.0) * halfViewW),
                                static_cast<float>(((2.0 * center.y() / h) - 1.0) * halfViewH), 0.0f);
    QMatrix4x4 projection; projection.perspective(fovDegrees, static_cast<float>(aspect), .1f, 32.0f);
    QMatrix4x4 view; view.lookAt(QVector3D(0, 0, cameraDistance), QVector3D(0, 0, 0), QVector3D(0, 1, 0));
    QMatrix4x4 model;
    const qreal titleDepth = qBound<qreal>(-3.0, title.vulkan3DDepth, 3.0);
    model.translate(centerWorld.x(),
                    centerWorld.y(),
                    0.0f);
    model.rotate(static_cast<float>(title.vulkan3DYawDegrees), 0, 1, 0);
    model.rotate(static_cast<float>(title.vulkan3DPitchDegrees), 1, 0, 0);
    model.rotate(static_cast<float>(title.vulkan3DRollDegrees), 0, 0, 1);
    model.translate(0, 0, static_cast<float>(titleDepth));
    QMatrix4x4 warp;
    warp.setToIdentity();
    warp(0, 1) = static_cast<float>(qBound<qreal>(-2.0, title.warpX, 2.0));
    warp(1, 0) = static_cast<float>(qBound<qreal>(-2.0, title.warpY, 2.0));
    warp(2, 0) = static_cast<float>(qBound<qreal>(-2.0, title.warpPerspective, 2.0));
    model *= warp;
    const qreal scale = titleMeshWorldScale(pixelHeight, projectionSize, title);
    model.scale(static_cast<float>(scale));
    const QMatrix4x4 mvp = projection * view * model;
    std::copy(mvp.constData(), mvp.constData() + 16, outMvp);
}

} // namespace

VulkanTextPipeline::~VulkanTextPipeline()
{
    destroy();
}

bool VulkanTextPipeline::initialize(VkDevice device,
                                    QVulkanDeviceFunctions* funcs,
                                    VkRenderPass renderPass,
                                    VkDescriptorSetLayout descriptorSetLayout,
                                    QString* errorMessage)
{
    destroy();
    Q_UNUSED(funcs);
    if (!device || renderPass == VK_NULL_HANDLE || descriptorSetLayout == VK_NULL_HANDLE) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Vulkan text pipeline init received invalid handles.");
        }
        return false;
    }
    m_device = device;

    const QString shaderDir = jcutVulkanShaderDirectory();
    m_vertShader = createShaderModule(shaderDir + QStringLiteral("/text.vert.spv"), errorMessage);
    m_fragShader = createShaderModule(shaderDir + QStringLiteral("/text.frag.spv"), errorMessage);
    m_meshVertShader = createShaderModule(shaderDir + QStringLiteral("/title_mesh.vert.spv"), errorMessage);
    m_meshFragShader = createShaderModule(shaderDir + QStringLiteral("/title_mesh.frag.spv"), errorMessage);
    if (m_vertShader == VK_NULL_HANDLE || m_fragShader == VK_NULL_HANDLE ||
        m_meshVertShader == VK_NULL_HANDLE || m_meshFragShader == VK_NULL_HANDLE) {
        destroy();
        return false;
    }

    VkPushConstantRange pushRange{};
    pushRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    pushRange.offset = 0;
    pushRange.size = kTextPushSize;
    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &descriptorSetLayout;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &pushRange;
    if (vkCreatePipelineLayout(m_device, &layoutInfo, nullptr, &m_pipelineLayout) != VK_SUCCESS) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Failed to create Vulkan text pipeline layout.");
        }
        destroy();
        return false;
    }

    VkPipelineShaderStageCreateInfo shaderStages[2]{};
    shaderStages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    shaderStages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    shaderStages[0].module = m_vertShader;
    shaderStages[0].pName = "main";
    shaderStages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    shaderStages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    shaderStages[1].module = m_fragShader;
    shaderStages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.lineWidth = 1.0f;
    rasterizer.cullMode = VK_CULL_MODE_NONE;
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_FALSE;
    depthStencil.depthWriteEnable = VK_FALSE;
    depthStencil.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    depthStencil.depthBoundsTestEnable = VK_FALSE;
    depthStencil.stencilTestEnable = VK_FALSE;
    VkPipelineColorBlendAttachmentState blendAttachment{};
    blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                     VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    blendAttachment.blendEnable = VK_TRUE;
    blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
    blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
    VkPipelineColorBlendStateCreateInfo colorBlend{};
    colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlend.attachmentCount = 1;
    colorBlend.pAttachments = &blendAttachment;
    VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = 2;
    dynamicState.pDynamicStates = dynamicStates;
    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = shaderStages;
    pipelineInfo.pVertexInputState = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlend;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = m_pipelineLayout;
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;
    if (vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &m_pipeline) != VK_SUCCESS) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Failed to create Vulkan text graphics pipeline.");
        }
        destroy();
        return false;
    }
    VkVertexInputBindingDescription meshBinding{};
    meshBinding.binding = 0;
    meshBinding.stride = sizeof(TitleMeshVertex);
    meshBinding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    VkVertexInputAttributeDescription meshAttributes[5]{};
    meshAttributes[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<uint32_t>(offsetof(TitleMeshVertex, position))};
    meshAttributes[1] = {1, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<uint32_t>(offsetof(TitleMeshVertex, normal))};
    meshAttributes[2] = {2, 0, VK_FORMAT_R32G32_SFLOAT, static_cast<uint32_t>(offsetof(TitleMeshVertex, uv))};
    meshAttributes[3] = {3, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<uint32_t>(offsetof(TitleMeshVertex, barycentric))};
    meshAttributes[4] = {4, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<uint32_t>(offsetof(TitleMeshVertex, edgeMask))};
    VkPipelineVertexInputStateCreateInfo meshVertexInput{};
    meshVertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    meshVertexInput.vertexBindingDescriptionCount = 1;
    meshVertexInput.pVertexBindingDescriptions = &meshBinding;
    meshVertexInput.vertexAttributeDescriptionCount = 5;
    meshVertexInput.pVertexAttributeDescriptions = meshAttributes;
    VkPipelineInputAssemblyStateCreateInfo meshAssembly{};
    meshAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    meshAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineShaderStageCreateInfo meshStages[2] = {shaderStages[0], shaderStages[1]};
    meshStages[0].module = m_meshVertShader;
    meshStages[1].module = m_meshFragShader;
    VkGraphicsPipelineCreateInfo meshPipelineInfo = pipelineInfo;
    meshPipelineInfo.pStages = meshStages;
    meshPipelineInfo.pVertexInputState = &meshVertexInput;
    meshPipelineInfo.pInputAssemblyState = &meshAssembly;
    if (vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &meshPipelineInfo, nullptr, &m_meshPipeline) != VK_SUCCESS) {
        if (errorMessage) *errorMessage = QStringLiteral("Failed to create Vulkan title mesh pipeline.");
        destroy();
        return false;
    }

    m_ready = true;
    return true;
}

void VulkanTextPipeline::destroy()
{
    if (!m_device) {
        m_device = VK_NULL_HANDLE;
        m_funcs = nullptr;
        m_ready = false;
        return;
    }
    if (m_pipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(m_device, m_pipeline, nullptr);
        m_pipeline = VK_NULL_HANDLE;
    }
    if (m_meshPipeline != VK_NULL_HANDLE) { vkDestroyPipeline(m_device, m_meshPipeline, nullptr); m_meshPipeline = VK_NULL_HANDLE; }
    if (m_pipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(m_device, m_pipelineLayout, nullptr);
        m_pipelineLayout = VK_NULL_HANDLE;
    }
    if (m_vertShader != VK_NULL_HANDLE) {
        vkDestroyShaderModule(m_device, m_vertShader, nullptr);
        m_vertShader = VK_NULL_HANDLE;
    }
    if (m_fragShader != VK_NULL_HANDLE) {
        vkDestroyShaderModule(m_device, m_fragShader, nullptr);
        m_fragShader = VK_NULL_HANDLE;
    }
    if (m_meshVertShader != VK_NULL_HANDLE) { vkDestroyShaderModule(m_device, m_meshVertShader, nullptr); m_meshVertShader = VK_NULL_HANDLE; }
    if (m_meshFragShader != VK_NULL_HANDLE) { vkDestroyShaderModule(m_device, m_meshFragShader, nullptr); m_meshFragShader = VK_NULL_HANDLE; }
    m_ready = false;
    m_device = VK_NULL_HANDLE;
    m_funcs = nullptr;
}

VkShaderModule VulkanTextPipeline::createShaderModule(const QString& path, QString* errorMessage)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Failed to open Vulkan text shader module: %1").arg(path);
        }
        return VK_NULL_HANDLE;
    }
    const QByteArray code = file.readAll();
    if (code.isEmpty() || (code.size() % 4) != 0) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Invalid Vulkan text shader module: %1").arg(path);
        }
        return VK_NULL_HANDLE;
    }
    VkShaderModuleCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    createInfo.codeSize = static_cast<size_t>(code.size());
    createInfo.pCode = reinterpret_cast<const uint32_t*>(code.constData());
    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(m_device, &createInfo, nullptr, &module) != VK_SUCCESS) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Failed to create Vulkan text shader module: %1").arg(path);
        }
        return VK_NULL_HANDLE;
    }
    return module;
}

void VulkanTextPipeline::bindAndDraw(VkCommandBuffer commandBuffer,
                                     const VkViewport& viewport,
                                     const VkRect2D& scissor,
                                     VkDescriptorSet descriptorSet,
                                     uint32_t dynamicUniformOffset,
                                     const Push& push) const
{
    if (!m_ready || commandBuffer == VK_NULL_HANDLE || descriptorSet == VK_NULL_HANDLE) {
        return;
    }
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline);
    vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
    vkCmdSetScissor(commandBuffer, 0, 1, &scissor);
    vkCmdBindDescriptorSets(commandBuffer,
                                     VK_PIPELINE_BIND_POINT_GRAPHICS,
                                     m_pipelineLayout,
                                     0,
                                     1,
                                     &descriptorSet,
                                     1,
                                     &dynamicUniformOffset);
    vkCmdPushConstants(commandBuffer,
                                m_pipelineLayout,
                                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                0,
                                sizeof(Push),
                                &push);
    vkCmdDraw(commandBuffer, 4, 1, 0, 0);
}

void VulkanTextPipeline::bindAndDrawMesh(VkCommandBuffer commandBuffer,
                                         const VkViewport& viewport,
                                         const VkRect2D& scissor,
                                         VkDescriptorSet descriptorSet,
                                         uint32_t dynamicUniformOffset,
                                         VkBuffer vertexBuffer,
                                         uint32_t vertexCount,
                                         const Push& push,
                                         uint32_t firstVertex) const
{
    if (!m_ready || m_meshPipeline == VK_NULL_HANDLE || commandBuffer == VK_NULL_HANDLE ||
        descriptorSet == VK_NULL_HANDLE || vertexBuffer == VK_NULL_HANDLE || vertexCount == 0) return;
    VkDeviceSize offset = 0;
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m_meshPipeline);
    vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
    vkCmdSetScissor(commandBuffer, 0, 1, &scissor);
    vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipelineLayout,
                            0, 1, &descriptorSet, 1, &dynamicUniformOffset);
    vkCmdBindVertexBuffers(commandBuffer, 0, 1, &vertexBuffer, &offset);
    vkCmdPushConstants(commandBuffer, m_pipelineLayout,
                       VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push), &push);
    vkCmdDraw(commandBuffer, vertexCount, 1, firstVertex, 0);
}

VulkanTextRenderer::~VulkanTextRenderer()
{
    destroy();
}

bool VulkanTextRenderer::initialize(VkPhysicalDevice physicalDevice,
                                    VkDevice device,
                                    QVulkanDeviceFunctions* funcs,
                                    VkRenderPass renderPass,
                                    QString* errorMessage)
{
    destroy();
    if (!physicalDevice || !device || renderPass == VK_NULL_HANDLE) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Invalid Vulkan text renderer initialization handles.");
        }
        return false;
    }
    m_physicalDevice = physicalDevice;
    m_device = device;
    m_funcs = funcs;
    m_atlasResources = std::make_unique<VulkanResources>();
    if (!m_atlasResources->initialize(physicalDevice, device, funcs)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Failed to initialize Vulkan text atlas resources.");
        }
        destroy();
        return false;
    }
    m_pipeline = std::make_unique<VulkanTextPipeline>();
    if (!m_pipeline->initialize(device, funcs, renderPass, m_atlasResources->descriptorSetLayout(), errorMessage)) {
        destroy();
        return false;
    }
    return true;
}

void VulkanTextRenderer::destroy()
{
    for (auto it = m_titleMeshBuffers.begin(); it != m_titleMeshBuffers.end(); ++it) {
        destroyTitleMeshBuffer(&it.value());
    }
    m_titleMeshBuffers.clear();
    for (RetiredTitleMeshBuffer& retired : m_retiredTitleMeshBuffers) {
        if (retired.buffer != VK_NULL_HANDLE) {
            vkDestroyBuffer(m_device, retired.buffer, nullptr);
            retired.buffer = VK_NULL_HANDLE;
        }
        if (retired.memory != VK_NULL_HANDLE) {
            vkFreeMemory(m_device, retired.memory, nullptr);
            retired.memory = VK_NULL_HANDLE;
        }
    }
    m_retiredTitleMeshBuffers.clear();
    m_titleMeshUseSerial = 0;
    m_titleMeshFrameGeneration = 0;
    m_titleMeshHitCount = 0;
    m_titleMeshRebuildCount = 0;
    m_titleMeshEvictionCount = 0;
    m_pipeline.reset();
    m_gpuAtlasCache.clear();
    m_activeAtlasResources = nullptr;
    m_atlasResources.reset();
    m_frameUploadSlot = 0;
    m_frameUploadSlotCount = VulkanResources::kDescriptorSetCount;
    m_gpuAtlasUseSerial = 0;
    m_uploadedAtlasKey.clear();
    m_speakerLayoutCache = SpeakerLayoutCache{};
    m_transcriptLayoutCache = TranscriptLayoutCache{};
    m_titleLayoutCache.clear();
    m_titleLayoutCacheUseSerial = 0;
    m_physicalDevice = VK_NULL_HANDLE;
    m_device = VK_NULL_HANDLE;
    m_funcs = nullptr;
}

uint32_t VulkanTextRenderer::findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags properties) const
{
    VkPhysicalDeviceMemoryProperties memory{};
    vkGetPhysicalDeviceMemoryProperties(m_physicalDevice, &memory);
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
        if ((typeBits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & properties) == properties) return i;
    return UINT32_MAX;
}

bool VulkanTextRenderer::ensureTitleMeshBuffer(const QString& key,
                                               VkDeviceSize bytes,
                                               TitleMeshBufferEntry** entryOut)
{
    if (!entryOut) return false;
    *entryOut = nullptr;
    if (key.isEmpty()) return false;

    const bool newKey = !m_titleMeshBuffers.contains(key);
    if (newKey) {
        pruneTitleMeshBuffersForCurrentFrameSlot(bytes);
    }
    TitleMeshBufferEntry& entry = m_titleMeshBuffers[key];
    if (entry.buffer != VK_NULL_HANDLE && entry.capacity >= bytes) {
        *entryOut = &entry;
        return true;
    }
    if (entry.buffer != VK_NULL_HANDLE || entry.memory != VK_NULL_HANDLE) {
        m_retiredTitleMeshBuffers.push_back(RetiredTitleMeshBuffer{
            entry.buffer,
            entry.memory,
            entry.capacity,
            entry.lastUseFrameSlot});
    }
    entry = TitleMeshBufferEntry{};

    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = qMax<VkDeviceSize>(bytes, 1);
    info.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(m_device, &info, nullptr, &entry.buffer) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(m_device, entry.buffer, &requirements);
    const uint32_t type = findMemoryType(requirements.memoryTypeBits,
                                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (type == UINT32_MAX) {
        vkDestroyBuffer(m_device, entry.buffer, nullptr);
        entry = TitleMeshBufferEntry{};
        return false;
    }
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.allocationSize = requirements.size;
    allocation.memoryTypeIndex = type;
    if (vkAllocateMemory(m_device, &allocation, nullptr, &entry.memory) != VK_SUCCESS ||
        vkBindBufferMemory(m_device, entry.buffer, entry.memory, 0) != VK_SUCCESS) {
        if (entry.memory != VK_NULL_HANDLE) {
            vkFreeMemory(m_device, entry.memory, nullptr);
        }
        if (entry.buffer != VK_NULL_HANDLE) {
            vkDestroyBuffer(m_device, entry.buffer, nullptr);
        }
        entry = TitleMeshBufferEntry{};
        return false;
    }
    entry.capacity = requirements.size;
    entry.lastUseFrameSlot = m_frameUploadSlot;
    *entryOut = &entry;
    return true;
}

void VulkanTextRenderer::destroyTitleMeshBuffer(TitleMeshBufferEntry* entry)
{
    if (!entry) {
        return;
    }
    if (entry->buffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(m_device, entry->buffer, nullptr);
    }
    if (entry->memory != VK_NULL_HANDLE) {
        vkFreeMemory(m_device, entry->memory, nullptr);
    }
    *entry = TitleMeshBufferEntry{};
}

void VulkanTextRenderer::pruneTitleMeshBuffersForCurrentFrameSlot(
    VkDeviceSize incomingBytes)
{
    constexpr qsizetype kMaxResidentTitleMeshBuffers = 128;
    constexpr VkDeviceSize kMaxResidentTitleMeshBytes = 64ull * 1024ull * 1024ull;
    auto residentBytes = [this]() {
        VkDeviceSize bytes = 0;
        for (auto it = m_titleMeshBuffers.cbegin();
             it != m_titleMeshBuffers.cend(); ++it) {
            bytes += it->capacity;
        }
        return bytes;
    };
    while (m_titleMeshBuffers.size() >= kMaxResidentTitleMeshBuffers ||
           residentBytes() + incomingBytes > kMaxResidentTitleMeshBytes) {
        auto oldestSafe = m_titleMeshBuffers.end();
        for (auto it = m_titleMeshBuffers.begin();
             it != m_titleMeshBuffers.end(); ++it) {
            if (it->lastUseFrameSlot != m_frameUploadSlot ||
                it->lastUseFrameGeneration >= m_titleMeshFrameGeneration) {
                continue;
            }
            if (oldestSafe == m_titleMeshBuffers.end() ||
                it->lastUseSerial < oldestSafe->lastUseSerial) {
                oldestSafe = it;
            }
        }
        if (oldestSafe == m_titleMeshBuffers.end()) {
            break;
        }
        destroyTitleMeshBuffer(&oldestSafe.value());
        m_titleMeshBuffers.erase(oldestSafe);
        ++m_titleMeshEvictionCount;
    }
}

VulkanTitleMeshCacheStats VulkanTextRenderer::titleMeshCacheStats() const
{
    VulkanTitleMeshCacheStats stats;
    stats.entryCount = m_titleMeshBuffers.size();
    stats.retiredCount = m_retiredTitleMeshBuffers.size();
    for (auto it = m_titleMeshBuffers.cbegin();
         it != m_titleMeshBuffers.cend(); ++it) {
        stats.residentBytes += it->capacity;
    }
    for (const RetiredTitleMeshBuffer& retired : m_retiredTitleMeshBuffers) {
        stats.retiredBytes += retired.capacity;
    }
    stats.hitCount = m_titleMeshHitCount;
    stats.rebuildCount = m_titleMeshRebuildCount;
    stats.evictionCount = m_titleMeshEvictionCount;
    return stats;
}

bool VulkanTextRenderer::isReady() const
{
    return m_atlasResources && m_atlasResources->isReady() && m_pipeline && m_pipeline->isReady();
}

bool VulkanTextRenderer::beginFrameUploads(size_t frameSlot, size_t frameSlotCount)
{
    if (!m_atlasResources) {
        return false;
    }
    m_frameUploadSlot = frameSlot;
    m_frameUploadSlotCount = qMax<size_t>(1, frameSlotCount);
    ++m_titleMeshFrameGeneration;
    for (qsizetype i = m_retiredTitleMeshBuffers.size() - 1; i >= 0; --i) {
        RetiredTitleMeshBuffer& retired = m_retiredTitleMeshBuffers[i];
        if (retired.releaseFrameSlot != m_frameUploadSlot) {
            continue;
        }
        if (retired.buffer != VK_NULL_HANDLE) {
            vkDestroyBuffer(m_device, retired.buffer, nullptr);
        }
        if (retired.memory != VK_NULL_HANDLE) {
            vkFreeMemory(m_device, retired.memory, nullptr);
        }
        m_retiredTitleMeshBuffers.removeAt(i);
    }
    pruneTitleMeshBuffersForCurrentFrameSlot();
    if (!m_atlasResources->beginFrameUploads(m_frameUploadSlot, m_frameUploadSlotCount)) {
        return false;
    }
    for (GpuAtlasCacheEntry& entry : m_gpuAtlasCache) {
        if (!entry.resources) {
            return false;
        }
        if (entry.stagingReleaseEligible && entry.uploadFrameSlot == m_frameUploadSlot) {
            entry.resources->releaseUploadStaging();
            entry.stagingReleaseEligible = false;
        }
        if (!entry.resources->beginFrameUploads(m_frameUploadSlot, m_frameUploadSlotCount)) {
            return false;
        }
    }
    return true;
}

bool VulkanTextRenderer::fail(const QString& reason) const
{
    m_lastFailureReason = reason;
    return false;
}

VulkanTextLayoutDebug VulkanTextRenderer::buildSpeakerLabelLayoutForTesting(
    const QSize& outputSize,
    const render_detail::SpeakerLabelOverlaySpec& spec) const
{
    Atlas atlas;
    QVector<LaidOutGlyph> glyphs;
    QVector<QRectF> cards;
    VulkanTextLayoutDebug debug;
    debug.valid = buildAtlasAndLayout(outputSize, spec, &atlas, &glyphs, &cards);
    debug.atlasKey = atlas.key;
    debug.layoutKey = speakerLabelLayoutKey(outputSize, spec);
    debug.atlasSize = QSize(atlas.image.width, atlas.image.height);
    debug.glyphAtlasEntryCount = atlas.glyphs.size();
    debug.glyphDrawCount = glyphs.size();
    debug.cardCount = cards.size();
    debug.cards = cards;
    debug.glyphRects.reserve(glyphs.size());
    debug.glyphColors.reserve(glyphs.size());
    for (const LaidOutGlyph& glyph : glyphs) {
        debug.glyphRects.push_back(glyph.rect);
        debug.glyphColors.push_back(glyph.color);
    }
    return debug;
}

VulkanTextLayoutDebug VulkanTextRenderer::buildTranscriptOverlayLayoutForTesting(
    const QSize& outputSize,
    const TimelineClip& clip,
    const TranscriptOverlayLayout& layout,
    const QRectF& outputRect,
    const QString& speakerTitle) const
{
    Atlas atlas;
    QVector<LaidOutGlyph> glyphs;
    QVector<TranscriptBackground> backgrounds;
    QVector<TranscriptHighlight> highlights;
    VulkanTextLayoutDebug debug;
    debug.valid = buildTranscriptAtlasAndLayout(
        outputSize, clip, layout, outputRect, speakerTitle, &atlas, &glyphs, &backgrounds, &highlights);
    debug.atlasKey = atlas.key;
    debug.layoutKey = transcriptOverlayLayoutKey(outputSize, clip, layout, outputRect, speakerTitle);
    debug.atlasSize = QSize(atlas.image.width, atlas.image.height);
    debug.glyphAtlasEntryCount = atlas.glyphs.size();
    debug.glyphDrawCount = glyphs.size();
    debug.backgroundCount = backgrounds.size();
    debug.highlightCount = highlights.size();
    debug.backgrounds.reserve(backgrounds.size());
    for (const TranscriptBackground& background : backgrounds) {
        debug.backgrounds.push_back(background.rect);
    }
    debug.highlights.reserve(highlights.size());
    for (const TranscriptHighlight& highlight : highlights) {
        debug.highlights.push_back(highlight.rect);
    }
    debug.glyphRects.reserve(glyphs.size());
    debug.glyphColors.reserve(glyphs.size());
    for (const LaidOutGlyph& glyph : glyphs) {
        debug.glyphRects.push_back(glyph.rect);
        debug.glyphColors.push_back(glyph.color);
    }
    return debug;
}

VulkanTextLayoutDebug VulkanTextRenderer::buildTitleLayoutForTesting(
    const QSize& outputSize,
    const EvaluatedTitle& title) const
{
    Atlas atlas;
    QVector<LaidOutGlyph> glyphs;
    QVector<TranscriptBackground> backgrounds;
    QPointF center;
    QRectF surfaceRect;
    VulkanTextLayoutDebug debug;
    debug.valid = buildTitleAtlasAndLayout(
        outputSize, title, &atlas, &glyphs, &backgrounds, &center, &surfaceRect);
    debug.atlasKey = atlas.key;
    debug.atlasSize = QSize(atlas.image.width, atlas.image.height);
    debug.glyphAtlasEntryCount = atlas.glyphs.size();
    debug.glyphDrawCount = glyphs.size();
    debug.backgroundCount = backgrounds.size();
    debug.surfaceRect = surfaceRect;
    for (const LaidOutGlyph& glyph : glyphs) {
        debug.glyphRects.push_back(glyph.rect);
        if (glyph.extrudable && !glyph.rect.isEmpty()) {
            debug.textRect = debug.textRect.isNull()
                ? glyph.rect
                : debug.textRect.united(glyph.rect);
        }
    }
    for (const TranscriptBackground& background : backgrounds) {
        debug.backgrounds.push_back(background.rect);
    }
    const jcut::warp3d::SurfaceWarp surfaceWarp = surfaceWarpForTitle(title);
    if (jcut::warp3d::isActive(surfaceWarp)) {
        for (const TranscriptBackground& background : backgrounds) {
            debug.surfaceBackgrounds.push_back(
                titleBackgroundRectInSurfaceSpace(
                    background.rect,
                    surfaceRect,
                    surfaceWarp,
                    title.surfaceBackground360 &&
                        titleBackgroundCanUseFullCylinder(background.materialStyle)));
        }
    }
    if (debug.valid && jcut::warp3d::isActive(surfaceWarp) && !debug.textRect.isEmpty()) {
        const TitleMeshExtrusionOptions options{
            title.fontFamily,
            title.bold,
            qBound(24, qRound(title.fontSize * 4.0), 1024),
            0.0,
            0.0};
        const QVector<TitleMeshVertex> mesh = titleMeshInSurfaceSpace(
            buildExtrudedTitleMesh(title.text, options, nullptr),
            surfaceWarp,
            debug.textRect,
            surfaceRect);
        if (!mesh.isEmpty()) {
            qreal left = mesh.constFirst().position.x();
            qreal right = left;
            qreal top = mesh.constFirst().position.y();
            qreal bottom = top;
            for (const TitleMeshVertex& vertex : mesh) {
                left = qMin<qreal>(left, vertex.position.x());
                right = qMax<qreal>(right, vertex.position.x());
                top = qMin<qreal>(top, vertex.position.y());
                bottom = qMax<qreal>(bottom, vertex.position.y());
            }
            debug.titleMeshSurfaceBounds = QRectF(
                QPointF(left, top), QPointF(right, bottom));
            const QVector<TitleMeshVertex> warped = warpedTitleMeshVertices(
                subdividedTitleMeshForSurfaceWarp(
                    mesh, surfaceWarp, title.vulkan3DMeshQuality),
                surfaceWarp);
            debug.surfaceTextTriangleCount = warped.size() / 3;
            debug.visibleSurfaceTextTriangleCount = title.hideReverseFacing
                ? cameraFacingCylinderTriangles(
                      warped,
                      surfaceWarp,
                      title.vulkan3DYawDegrees,
                      title.vulkan3DPitchDegrees).size() / 3
                : debug.surfaceTextTriangleCount;
        }
    }
    return debug;
}

bool VulkanTextRenderer::buildTitleAtlasAndLayout(const QSize& outputSize,
                                                  const EvaluatedTitle& title,
                                                  Atlas* atlas,
                                                  QVector<LaidOutGlyph>* glyphs,
                                                  QVector<TranscriptBackground>* backgrounds,
                                                  QPointF* center,
                                                  QRectF* surfaceRect) const
{
    if (!atlas || !glyphs || !backgrounds || !center || !surfaceRect ||
        !outputSize.isValid() ||
        !title.valid || title.text.trimmed().isEmpty()) {
        return fail(QStringLiteral("title_invalid_input"));
    }

    const int pixelSize = qBound(1, static_cast<int>(std::round(title.fontSize)), 220);
    FaceGuard face;
    if (!loadFace(title.fontFamily, title.bold, pixelSize, &face)) {
        return fail(QStringLiteral("title_font_load_failed"));
    }

    QStringList lines = title.text.split(QLatin1Char('\n'));
    lines.erase(std::remove_if(lines.begin(), lines.end(), [](const QString& line) {
        return line.trimmed().isEmpty();
    }), lines.end());
    if (lines.isEmpty()) {
        return fail(QStringLiteral("title_empty_lines"));
    }

    atlas->image.width = kAtlasSize;
    atlas->image.height = kAtlasSize;
    atlas->image.rgbaPremultiplied = QByteArray(kAtlasSize * kAtlasSize * 4, char(0));
    blendAtlasPixel(&atlas->image, 0, 0, 255);
    atlas->solidUv = QRectF(0.0, 0.0, 1.0 / kAtlasSize, 1.0 / kAtlasSize);
    atlas->textPatternUv = packPatternTile(&atlas->image,
                                           title.textPatternImagePath,
                                           title.color,
                                           0);
    atlas->framePatternUv = packPatternTile(&atlas->image,
                                            title.windowFramePatternImagePath,
                                            title.windowFrameColor,
                                            1);
    atlas->logoUv = packLogoTile(&atlas->image, title.logoPath);
    int penX = kGlyphPadding;
    int penY = kGlyphPadding;
    int rowHeight = 0;

    auto addGlyph = [&](uint codepoint) -> bool {
        const QString key = glyphKey(codepoint, title.bold, pixelSize);
        if (atlas->glyphs.contains(key)) {
            return true;
        }
        const FT_UInt glyphIndex = FT_Get_Char_Index(face.face, codepoint);
        if (FT_Load_Glyph(face.face, glyphIndex, FT_LOAD_DEFAULT) != 0 ||
            FT_Render_Glyph(face.face->glyph, FT_RENDER_MODE_NORMAL) != 0) {
            return fail(QStringLiteral("title_glyph_render_failed"));
        }
        const FT_GlyphSlot slot = face.face->glyph;
        const FT_Bitmap& bitmap = slot->bitmap;
        const int width = static_cast<int>(bitmap.width);
        const int height = static_cast<int>(bitmap.rows);
        const int erosionRadius = title.vulkan3DExtrudeEnabled &&
                title.textExtrudeMode == TextExtrudeMode::ErodedSolid
            ? qBound(1, qRound(1.0 + title.vulkan3DBevelScale * 1.5), 4) : 0;
        const int packedWidth = width + (erosionRadius > 0 ? width + kGlyphPadding : 0);
        if (penX + packedWidth + kGlyphPadding >= kAtlasSize) {
            penX = kGlyphPadding;
            penY += rowHeight + kGlyphPadding;
            rowHeight = 0;
        }
        if (penY + height + kGlyphPadding >= kAtlasSize) {
            return fail(QStringLiteral("title_atlas_full"));
        }
        for (int row = 0; row < height; ++row) {
            for (int col = 0; col < width; ++col) {
                const unsigned char alpha = bitmap.buffer[row * bitmap.pitch + col];
                blendAtlasPixel(&atlas->image, penX + col, penY + row, alpha);
            }
        }
        Glyph glyph;
        glyph.uv = QRectF(static_cast<qreal>(penX) / kAtlasSize,
                          static_cast<qreal>(penY) / kAtlasSize,
                          static_cast<qreal>(width) / kAtlasSize,
                          static_cast<qreal>(height) / kAtlasSize);
        if (erosionRadius > 0) {
            const QByteArray eroded = erodeGlyphAlpha(bitmap, erosionRadius);
            const int erodedX = penX + width + kGlyphPadding;
            for (int row = 0; row < height; ++row) {
                for (int col = 0; col < width; ++col) {
                    blendAtlasPixel(&atlas->image, erodedX + col, penY + row,
                                    static_cast<unsigned char>(eroded.at(row * width + col)));
                }
            }
            glyph.erodedUv = QRectF(static_cast<qreal>(erodedX) / kAtlasSize,
                                    static_cast<qreal>(penY) / kAtlasSize,
                                    static_cast<qreal>(width) / kAtlasSize,
                                    static_cast<qreal>(height) / kAtlasSize);
        }
        glyph.size = QSize(width, height);
        glyph.bearing = QPointF(slot->bitmap_left, slot->bitmap_top);
        glyph.advance = static_cast<qreal>(slot->advance.x) / 64.0;
        atlas->glyphs.insert(key, glyph);
        penX += packedWidth + kGlyphPadding;
        rowHeight = std::max(rowHeight, height);
        return true;
    };
    for (const QString& line : lines) {
        for (uint codepoint : line.toUcs4()) {
            if (!addGlyph(codepoint)) {
                return false;
            }
        }
    }

    const qreal lineHeight = static_cast<qreal>(face.face->size->metrics.height) / 64.0;
    const qreal ascender = static_cast<qreal>(face.face->size->metrics.ascender) / 64.0;
    const qreal lineGap = qMax<qreal>(2.0, pixelSize * 0.08);
    qreal contentWidth = 0.0;
    for (const QString& line : lines) {
        contentWidth = qMax(contentWidth, measureText(face.face, line));
    }
    if (title.windowWidth > 0.0) {
        contentWidth = qMax(contentWidth, title.windowWidth - (qMax<qreal>(0.0, title.windowPadding) * 2.0));
    }
    const qreal contentHeight = lines.size() * lineHeight + qMax(0, lines.size() - 1) * lineGap;
    *center = QPointF((outputSize.width() - 1) * 0.5 + title.x,
                      (outputSize.height() - 1) * 0.5 + title.y);
    const qreal padding = qMax<qreal>(0.0, title.windowPadding);
    const QRectF contentRect(center->x() - contentWidth * 0.5,
                             center->y() - contentHeight * 0.5,
                             contentWidth,
                             contentHeight);
    qreal y = contentRect.top();
    QRectF inkBounds;
    for (const QString& line : lines) {
        qreal cursor = center->x() - measureText(face.face, line) * 0.5;
        const qreal baseline = y + ascender;
        FT_UInt previous = 0;
        for (uint codepoint : line.toUcs4()) {
            const FT_UInt glyphIndex = FT_Get_Char_Index(face.face, codepoint);
            if (FT_HAS_KERNING(face.face) && previous && glyphIndex) {
                FT_Vector delta{};
                FT_Get_Kerning(face.face, previous, glyphIndex, FT_KERNING_DEFAULT, &delta);
                cursor += static_cast<qreal>(delta.x) / 64.0;
            }
            const Glyph glyph = atlas->glyphs.value(glyphKey(codepoint, title.bold, pixelSize));
            const QRectF glyphRect(cursor + glyph.bearing.x(),
                                   baseline - glyph.bearing.y(),
                                   glyph.size.width(),
                                   glyph.size.height());
            if (!glyphRect.isEmpty()) {
                inkBounds = inkBounds.isNull() ? glyphRect : inkBounds.united(glyphRect);
                if (title.dropShadowEnabled && title.dropShadowOpacity > 0.0) {
                    QColor shadow = title.dropShadowColor.isValid() ? title.dropShadowColor : QColor(Qt::black);
                    shadow.setAlphaF(qBound<qreal>(0.0, title.dropShadowOpacity * title.opacity, 1.0));
                    glyphs->push_back(LaidOutGlyph{
                        glyphRect.translated(title.dropShadowOffsetX, title.dropShadowOffsetY),
                        glyph.uv,
                        shadow,
                        0,
                        1.0,
                        atlas->solidUv,
                        QRectF(),
                        false});
                }
                QColor color = title.color.isValid() ? title.color : QColor(Qt::white);
                color.setAlphaF(qBound<qreal>(0.0, color.alphaF() * title.opacity, 1.0));
                glyphs->push_back(LaidOutGlyph{
                    glyphRect,
                    glyph.uv,
                    color,
                    materialStyleId(title.textMaterialStyle),
                    qBound<qreal>(0.10, title.textPatternScale, 8.0),
                    atlas->textPatternUv,
                    glyph.erodedUv,
                    true});
            }
            cursor += glyph.advance;
            previous = glyphIndex;
        }
        y += lineHeight + lineGap;
    }

    QRectF panelContentRect = inkBounds.isNull() ? contentRect : inkBounds;
    if (title.windowWidth > 0.0) {
        const qreal minimumWidth =
            qMax<qreal>(0.0, title.windowWidth - (qMax<qreal>(0.0, title.windowPadding) * 2.0));
        if (panelContentRect.width() < minimumWidth) {
            panelContentRect.setLeft(center->x() - minimumWidth * 0.5);
            panelContentRect.setRight(center->x() + minimumWidth * 0.5);
        }
    }
    QRectF logoRect;
    if (!atlas->logoUv.isEmpty()) {
        const qreal logoScale = qBound<qreal>(0.1, title.logoScale, 3.0);
        const qreal logoHeight = title.logoAfterTextArcFit
            ? qBound<qreal>(4.0, pixelSize * 0.55 * logoScale, 216.0)
            : qBound<qreal>(4.0, pixelSize * 1.35 * logoScale, 420.0);
        const qreal logoAspect = qBound<qreal>(0.10,
                                               atlas->logoUv.width() / atlas->logoUv.height(),
                                               10.0);
        const qreal logoWidth = logoHeight * logoAspect;
        const qreal gap = qMax<qreal>(8.0, padding * 0.45);
        if (title.logoAfterTextArcFit) {
            const qreal combinedWidth = panelContentRect.width() + gap + logoWidth;
            const qreal shiftX = (combinedWidth - panelContentRect.width()) * 0.5;
            for (LaidOutGlyph& glyph : *glyphs) {
                glyph.rect.translate(-shiftX, 0.0);
            }
            panelContentRect.translate(-shiftX, 0.0);
            logoRect = QRectF(panelContentRect.right() + gap,
                              panelContentRect.center().y() - logoHeight * 0.5,
                              logoWidth,
                              logoHeight);
        } else {
            logoRect = QRectF(panelContentRect.left() - padding - logoWidth - gap,
                              center->y() - logoHeight * 0.5,
                              logoWidth,
                              logoHeight);
        }
    }

    *surfaceRect = title.logoAfterTextArcFit && !logoRect.isEmpty()
        ? panelContentRect.united(logoRect)
        : panelContentRect;
    if (title.logoAfterTextArcFit && !logoRect.isEmpty() &&
        jcut::warp3d::normalizedSurfaceMode(title.surfaceMode) == QStringLiteral("cylinder_y")) {
        const qreal radius = qMax<qreal>(0.05, std::abs(title.surfaceRadius));
        const qreal arcDegrees = qRadiansToDegrees(
            2.0 * std::abs(title.surfaceAmount) / radius);
        const qreal sidePadding = qBound<qreal>(
            0.0,
            title.logoArcPaddingDegrees,
            qMax<qreal>(0.0, (arcDegrees * 0.5) - 0.5));
        if (arcDegrees > 1.0 && sidePadding > 0.0) {
            const qreal occupiedFraction =
                qBound<qreal>(0.05, (arcDegrees - (2.0 * sidePadding)) / arcDegrees, 1.0);
            const qreal extra = surfaceRect->width() *
                ((1.0 / occupiedFraction) - 1.0) * 0.5;
            surfaceRect->adjust(-extra, 0.0, extra, 0.0);
        }
    }
    if (title.windowEnabled && title.windowOpacity > 0.0) {
        QColor bg = title.windowColor.isValid() ? title.windowColor : QColor(Qt::black);
        bg.setAlphaF(qBound<qreal>(0.0, title.windowOpacity * title.opacity, 1.0));
        qreal paddingX = padding;
        qreal paddingY = padding;
        const QString surfaceMode = jcut::warp3d::normalizedSurfaceMode(title.surfaceMode);
        const qreal surfaceAmount = qMax<qreal>(0.0001, std::abs(title.surfaceAmount));
        if (surfaceMode == QStringLiteral("cylinder_y")) {
            paddingY /= surfaceAmount;
        } else if (surfaceMode == QStringLiteral("cylinder_x")) {
            paddingX /= surfaceAmount;
        }
        backgrounds->prepend(TranscriptBackground{
            panelContentRect.adjusted(-paddingX, -paddingY, paddingX, paddingY),
            atlas->solidUv,
            bg,
            qMax<qreal>(0.0, padding * 0.45),
            0,
            1.0,
            atlas->solidUv});
    }
    if (title.windowFrameEnabled && title.windowFrameOpacity > 0.0 && title.windowFrameWidth > 0.0) {
        QColor frame = title.windowFrameColor.isValid() ? title.windowFrameColor : QColor(Qt::white);
        frame.setAlphaF(qBound<qreal>(0.0, title.windowFrameOpacity * title.opacity, 1.0));
        const QRectF outer = panelContentRect.adjusted(-padding - title.windowFrameGap,
                                                       -padding - title.windowFrameGap,
                                                       padding + title.windowFrameGap,
                                                       padding + title.windowFrameGap);
        const qreal fw = qMax<qreal>(1.0, title.windowFrameWidth);
        const int material = materialStyleId(title.windowFrameMaterialStyle);
        const qreal patternScale = qBound<qreal>(0.10, title.windowFramePatternScale, 8.0);
        backgrounds->push_back(TranscriptBackground{QRectF(outer.left(), outer.top(), outer.width(), fw), atlas->solidUv, frame, 0.0, material, patternScale, atlas->framePatternUv});
        backgrounds->push_back(TranscriptBackground{QRectF(outer.left(), outer.bottom() - fw, outer.width(), fw), atlas->solidUv, frame, 0.0, material, patternScale, atlas->framePatternUv});
        backgrounds->push_back(TranscriptBackground{QRectF(outer.left(), outer.top(), fw, outer.height()), atlas->solidUv, frame, 0.0, material, patternScale, atlas->framePatternUv});
        backgrounds->push_back(TranscriptBackground{QRectF(outer.right() - fw, outer.top(), fw, outer.height()), atlas->solidUv, frame, 0.0, material, patternScale, atlas->framePatternUv});
    }
    if (!logoRect.isEmpty()) {
        QColor logoTint(Qt::white);
        logoTint.setAlphaF(qBound<qreal>(0.0, title.opacity, 1.0));
        backgrounds->push_back(TranscriptBackground{
            logoRect,
            atlas->logoUv,
            logoTint,
            qMin(logoRect.width(), logoRect.height()) * 0.12,
            5,
            1.0,
            atlas->logoUv});
    }

    const QString keyMaterial =
        QStringLiteral("title-vktext-v2|") + title.fontFamily + QLatin1Char('|') +
        QString::number(pixelSize) + QLatin1Char('|') +
        QString::number(title.bold ? 1 : 0) + QLatin1Char('|') +
        title.text + QLatin1Char('|') +
        title.logoPath + QLatin1Char('|') +
        QString::number(title.logoAfterTextArcFit ? 1 : 0) + QLatin1Char('|') +
        QString::number(title.logoArcPaddingDegrees, 'f', 2) + QLatin1Char('|') +
        QString::number(title.logoScale, 'f', 3) + QLatin1Char('|') +
        QString::number(title.hideReverseFacing ? 1 : 0) + QLatin1Char('|') +
        QString::number(title.vulkan3DExtrudeEnabled ? 1 : 0) + QLatin1Char('|') +
        QString::number(static_cast<int>(title.textExtrudeMode)) + QLatin1Char('|') +
        QString::number(title.vulkan3DBevelScale, 'f', 3) + QLatin1Char('|') +
        title.textPatternImagePath + QLatin1Char('|') +
        title.windowFramePatternImagePath;
    atlas->key = QString::fromLatin1(QCryptographicHash::hash(keyMaterial.toUtf8(), QCryptographicHash::Sha1).toHex());
    return !glyphs->isEmpty() || !backgrounds->isEmpty();
}

bool VulkanTextRenderer::buildAtlasAndLayout(const QSize& outputSize,
                                             const render_detail::SpeakerLabelOverlaySpec& spec,
                                             Atlas* atlas,
                                             QVector<LaidOutGlyph>* glyphs,
                                             QVector<QRectF>* cards) const
{
    if (!atlas || !glyphs || !cards || !outputSize.isValid()) {
        return fail(QStringLiteral("speaker_invalid_input"));
    }
    const QString name = spec.name.trimmed();
    const QString organization = spec.organization.trimmed();
    if ((spec.showName && name.isEmpty()) && (spec.showOrganization && organization.isEmpty())) {
        return fail(QStringLiteral("speaker_empty_text"));
    }

    const qreal base = qMax<qreal>(1.0, qMin(outputSize.width(), outputSize.height()));
    const int namePixelSize = qBound(8, static_cast<int>(std::round(base * 0.042 * qBound<qreal>(0.25, spec.nameTextScale, 3.0))), 160);
    const int orgPixelSize = qBound(8, static_cast<int>(std::round(base * 0.030 * qBound<qreal>(0.25, spec.organizationTextScale, 3.0))), 140);

    FaceGuard nameFace;
    FaceGuard orgFace;
    if (!loadFace(spec.fontFamily, true, namePixelSize, &nameFace) ||
        !loadFace(spec.fontFamily, false, orgPixelSize, &orgFace)) {
        return fail(QStringLiteral("speaker_font_load_failed"));
    }

    struct Line {
        QString text;
        bool name = false;
    };
    QVector<Line> nameLines;
    QVector<Line> orgLines;
    const qreal maxTextWidth = qMax<qreal>(180.0, outputSize.width() * 0.72);
    if (spec.showName && !name.isEmpty()) {
        for (const QString& line : wrapText(nameFace.face, name, maxTextWidth)) {
            nameLines.push_back(Line{line, true});
        }
    }
    if (spec.showOrganization && !organization.isEmpty()) {
        for (const QString& line : wrapText(orgFace.face, organization, maxTextWidth)) {
            orgLines.push_back(Line{line, false});
        }
    }
    if (nameLines.isEmpty() && orgLines.isEmpty()) {
        return false;
    }

    atlas->image.width = kAtlasSize;
    atlas->image.height = kAtlasSize;
    atlas->image.rgbaPremultiplied = QByteArray(kAtlasSize * kAtlasSize * 4, char(0));
    blendAtlasPixel(&atlas->image, 0, 0, 255);
    atlas->solidUv = QRectF(0.0, 0.0, 1.0 / kAtlasSize, 1.0 / kAtlasSize);
    int penX = kGlyphPadding;
    int penY = kGlyphPadding;
    int rowHeight = 0;

    auto addGlyph = [&](FT_Face face, uint codepoint, bool bold, int pixelSize) -> bool {
        const QString key = glyphKey(codepoint, bold, pixelSize);
        if (atlas->glyphs.contains(key)) {
            return true;
        }
        const FT_UInt glyphIndex = FT_Get_Char_Index(face, codepoint);
        if (FT_Load_Glyph(face, glyphIndex, FT_LOAD_DEFAULT) != 0 ||
            FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL) != 0) {
            return fail(QStringLiteral("speaker_glyph_render_failed"));
        }
        const FT_GlyphSlot slot = face->glyph;
        const FT_Bitmap& bitmap = slot->bitmap;
        const int width = static_cast<int>(bitmap.width);
        const int height = static_cast<int>(bitmap.rows);
        const int erosionRadius = spec.textExtrudeMode == TextExtrudeMode::ErodedSolid
            ? qBound(1, qRound(1.0 + spec.textExtrudeBevelScale * 1.5), 4) : 0;
        const int packedWidth = width + (erosionRadius > 0 ? width + kGlyphPadding : 0);
        if (penX + packedWidth + kGlyphPadding >= kAtlasSize) {
            penX = kGlyphPadding;
            penY += rowHeight + kGlyphPadding;
            rowHeight = 0;
        }
        if (penY + height + kGlyphPadding >= kAtlasSize) {
            return fail(QStringLiteral("speaker_atlas_full"));
        }
        for (int row = 0; row < height; ++row) {
            for (int col = 0; col < width; ++col) {
                const unsigned char alpha = bitmap.buffer[row * bitmap.pitch + col];
                blendAtlasPixel(&atlas->image, penX + col, penY + row, alpha);
            }
        }
        Glyph glyph;
        glyph.uv = QRectF(static_cast<qreal>(penX) / kAtlasSize,
                          static_cast<qreal>(penY) / kAtlasSize,
                          static_cast<qreal>(width) / kAtlasSize,
                          static_cast<qreal>(height) / kAtlasSize);
        if (erosionRadius > 0) {
            const QByteArray eroded = erodeGlyphAlpha(bitmap, erosionRadius);
            const int erodedX = penX + width + kGlyphPadding;
            for (int row = 0; row < height; ++row) {
                for (int col = 0; col < width; ++col) {
                    blendAtlasPixel(&atlas->image, erodedX + col, penY + row,
                                    static_cast<unsigned char>(eroded.at(row * width + col)));
                }
            }
            glyph.erodedUv = QRectF(static_cast<qreal>(erodedX) / kAtlasSize,
                                    static_cast<qreal>(penY) / kAtlasSize,
                                    static_cast<qreal>(width) / kAtlasSize,
                                    static_cast<qreal>(height) / kAtlasSize);
        }
        glyph.size = QSize(width, height);
        glyph.bearing = QPointF(slot->bitmap_left, slot->bitmap_top);
        glyph.advance = static_cast<qreal>(slot->advance.x) / 64.0;
        atlas->glyphs.insert(key, glyph);
        penX += packedWidth + kGlyphPadding;
        rowHeight = std::max(rowHeight, height);
        return true;
    };

    auto addLineGlyphs = [&](const QVector<Line>& lines) -> bool {
        for (const Line& line : lines) {
            for (uint codepoint : line.text.toUcs4()) {
                FT_Face face = line.name ? nameFace.face : orgFace.face;
                if (!addGlyph(face, codepoint, line.name, line.name ? namePixelSize : orgPixelSize)) {
                    return false;
                }
            }
        }
        return true;
    };
    if (!addLineGlyphs(nameLines) || !addLineGlyphs(orgLines)) {
        return fail(m_lastFailureReason.isEmpty()
                        ? QStringLiteral("speaker_add_glyph_failed")
                        : m_lastFailureReason);
    }

    auto lineHeight = [](FT_Face face) {
        return static_cast<qreal>(face->size->metrics.height) / 64.0;
    };
    auto ascender = [](FT_Face face) {
        return static_cast<qreal>(face->size->metrics.ascender) / 64.0;
    };

    const qreal paddingX = qMax<qreal>(18.0, base * 0.028);
    const qreal paddingY = qMax<qreal>(10.0, base * 0.018);
    const qreal lineGap = qMax<qreal>(4.0, base * 0.008);
    const auto layoutBlock = [&](const QVector<Line>& lines, qreal verticalPosition) {
        if (lines.isEmpty()) {
            return;
        }
        qreal contentWidth = 0.0;
        qreal contentHeight = 0.0;
        for (int i = 0; i < lines.size(); ++i) {
            FT_Face face = lines.at(i).name ? nameFace.face : orgFace.face;
            contentWidth = qMax(contentWidth, measureText(face, lines.at(i).text));
            contentHeight += lineHeight(face);
            if (i + 1 < lines.size()) {
                contentHeight += lineGap;
            }
        }
        const qreal cardWidth = qMin<qreal>(outputSize.width() - 32.0,
                                            qMax<qreal>(220.0, contentWidth + paddingX * 2.0));
        const qreal cardHeight = contentHeight + paddingY * 2.0;
        const qreal centerY = qBound<qreal>(cardHeight * 0.5,
                                            outputSize.height() * qBound<qreal>(0.0, verticalPosition, 1.0),
                                            outputSize.height() - cardHeight * 0.5);
        const QRectF cardRect((outputSize.width() - cardWidth) * 0.5,
                              centerY - cardHeight * 0.5,
                              cardWidth,
                              cardHeight);
        cards->push_back(cardRect);
        qreal y = cardRect.top() + paddingY;
        for (const Line& line : lines) {
            FT_Face face = line.name ? nameFace.face : orgFace.face;
            const int pixelSize = line.name ? namePixelSize : orgPixelSize;
            const qreal width = measureText(face, line.text);
            qreal cursor = cardRect.left() + qMax<qreal>(paddingX, (cardRect.width() - width) * 0.5);
            const qreal baseline = y + ascender(face);
            FT_UInt previous = 0;
            for (uint codepoint : line.text.toUcs4()) {
                const FT_UInt glyphIndex = FT_Get_Char_Index(face, codepoint);
                if (FT_HAS_KERNING(face) && previous && glyphIndex) {
                    FT_Vector delta{};
                    FT_Get_Kerning(face, previous, glyphIndex, FT_KERNING_DEFAULT, &delta);
                    cursor += static_cast<qreal>(delta.x) / 64.0;
                }
                const QString key = glyphKey(codepoint, line.name, pixelSize);
                const Glyph glyph = atlas->glyphs.value(key);
                const QRectF glyphRect(cursor + glyph.bearing.x(),
                                       baseline - glyph.bearing.y(),
                                       glyph.size.width(),
                                       glyph.size.height());
                if (!glyphRect.isEmpty()) {
                    if (spec.showShadow) {
                        glyphs->push_back(
                            LaidOutGlyph{glyphRect.translated(2.0, 2.0), glyph.uv, spec.shadowColor});
                    }
                    glyphs->push_back(LaidOutGlyph{glyphRect, glyph.uv, line.name ? spec.nameColor : spec.organizationColor});
                }
                cursor += glyph.advance;
                previous = glyphIndex;
            }
            y += lineHeight(face) + lineGap;
        }
    };

    layoutBlock(nameLines, spec.nameVerticalPosition);
    layoutBlock(orgLines, spec.organizationVerticalPosition);

    const QString keyMaterial =
        QStringLiteral("speaker-label-vktext|") + spec.fontFamily + QLatin1Char('|') +
        QString::number(namePixelSize) + QLatin1Char('|') +
        QString::number(orgPixelSize) + QLatin1Char('|') +
        name + QLatin1Char('|') + organization + QLatin1Char('|') +
        QString::number(spec.nameTextScale, 'f', 3) + QLatin1Char('|') +
        QString::number(spec.organizationTextScale, 'f', 3) + QLatin1Char('|') +
        QString::number(spec.showShadow ? 1 : 0) + QLatin1Char('|') +
        QString::number(static_cast<int>(spec.textExtrudeMode)) + QLatin1Char('|') +
        QString::number(spec.textExtrudeBevelScale, 'f', 3) + QLatin1Char('|') +
        QString::number(static_cast<quint32>(spec.shadowColor.rgba()));
    atlas->key = QString::fromLatin1(QCryptographicHash::hash(keyMaterial.toUtf8(), QCryptographicHash::Sha1).toHex());
    return !glyphs->isEmpty() ? true : fail(QStringLiteral("speaker_empty_glyph_layout"));
}

bool VulkanTextRenderer::buildTranscriptAtlasAndLayout(const QSize& outputSize,
                                                       const TimelineClip& clip,
                                                       const TranscriptOverlayLayout& layout,
                                                       const QRectF& outputRect,
                                                       const QString& speakerTitle,
                                                       Atlas* atlas,
                                                       QVector<LaidOutGlyph>* glyphs,
                                                       QVector<TranscriptBackground>* backgrounds,
                                                       QVector<TranscriptHighlight>* highlights) const
{
    if (!atlas || !glyphs || !backgrounds || !highlights) {
        return fail(QStringLiteral("transcript_invalid_output"));
    }
    if (!buildTranscriptAtlas(clip, layout, speakerTitle, atlas)) {
        return false;
    }
    return buildTranscriptLayout(outputSize,
                                 clip,
                                 layout,
                                 outputRect,
                                 speakerTitle,
                                 *atlas,
                                 glyphs,
                                 backgrounds,
                                 highlights);
}

bool VulkanTextRenderer::buildTranscriptAtlas(const TimelineClip& clip,
                                              const TranscriptOverlayLayout& layout,
                                              const QString& speakerTitle,
                                              Atlas* atlas) const
{
    if (!atlas || layout.lines.isEmpty()) {
        return fail(QStringLiteral("transcript_empty_layout"));
    }
    const int bodyPixelSize = qMax(1, static_cast<int>(std::round(clip.transcriptOverlay.fontPointSize)));
    const int titlePixelSize = qMax(1, static_cast<int>(std::round(clip.transcriptOverlay.fontPointSize * 0.62)));
    FaceGuard bodyFace;
    if (!loadFace(clip.transcriptOverlay.fontFamily,
                  clip.transcriptOverlay.bold,
                  bodyPixelSize,
                  &bodyFace)) {
        return fail(QStringLiteral("transcript_font_load_failed"));
    }
    FaceGuard titleFace;
    if (!loadFace(clip.transcriptOverlay.fontFamily,
                  true,
                  titlePixelSize,
                  &titleFace)) {
        return fail(QStringLiteral("transcript_title_font_load_failed"));
    }

    atlas->image.width = kAtlasSize;
    atlas->image.height = kAtlasSize;
    atlas->image.rgbaPremultiplied = QByteArray(kAtlasSize * kAtlasSize * 4, char(0));
    blendAtlasPixel(&atlas->image, 0, 0, 255);
    atlas->solidUv = QRectF(0.0, 0.0, 1.0 / kAtlasSize, 1.0 / kAtlasSize);
    int penX = kGlyphPadding;
    int penY = kGlyphPadding;
    int rowHeight = 0;

    auto addGlyph = [&](FT_Face face, uint codepoint, bool bold, int pixelSize) -> bool {
        const QString key = glyphKey(codepoint, bold, pixelSize);
        if (atlas->glyphs.contains(key)) {
            return true;
        }
        const FT_UInt glyphIndex = FT_Get_Char_Index(face, codepoint);
        if (FT_Load_Glyph(face, glyphIndex, FT_LOAD_DEFAULT) != 0 ||
            FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL) != 0) {
            return fail(QStringLiteral("transcript_glyph_render_failed"));
        }
        const FT_GlyphSlot slot = face->glyph;
        const FT_Bitmap& bitmap = slot->bitmap;
        const int width = static_cast<int>(bitmap.width);
        const int height = static_cast<int>(bitmap.rows);
        const int erosionRadius =
            clip.transcriptOverlay.textExtrudeMode == TextExtrudeMode::ErodedSolid
            ? qBound(1, qRound(1.0 + clip.transcriptOverlay.textExtrudeBevelScale * 1.5), 4)
            : 0;
        const int packedWidth = width + (erosionRadius > 0 ? width + kGlyphPadding : 0);
        if (penX + packedWidth + kGlyphPadding >= kAtlasSize) {
            penX = kGlyphPadding;
            penY += rowHeight + kGlyphPadding;
            rowHeight = 0;
        }
        if (penY + height + kGlyphPadding >= kAtlasSize) {
            return fail(QStringLiteral("transcript_atlas_full"));
        }
        for (int row = 0; row < height; ++row) {
            for (int col = 0; col < width; ++col) {
                const unsigned char alpha = bitmap.buffer[row * bitmap.pitch + col];
                blendAtlasPixel(&atlas->image, penX + col, penY + row, alpha);
            }
        }
        Glyph glyph;
        glyph.uv = QRectF(static_cast<qreal>(penX) / kAtlasSize,
                          static_cast<qreal>(penY) / kAtlasSize,
                          static_cast<qreal>(width) / kAtlasSize,
                          static_cast<qreal>(height) / kAtlasSize);
        if (erosionRadius > 0) {
            const QByteArray eroded = erodeGlyphAlpha(bitmap, erosionRadius);
            const int erodedX = penX + width + kGlyphPadding;
            for (int row = 0; row < height; ++row) {
                for (int col = 0; col < width; ++col) {
                    blendAtlasPixel(&atlas->image, erodedX + col, penY + row,
                                    static_cast<unsigned char>(eroded.at(row * width + col)));
                }
            }
            glyph.erodedUv = QRectF(static_cast<qreal>(erodedX) / kAtlasSize,
                                    static_cast<qreal>(penY) / kAtlasSize,
                                    static_cast<qreal>(width) / kAtlasSize,
                                    static_cast<qreal>(height) / kAtlasSize);
        }
        glyph.size = QSize(width, height);
        glyph.bearing = QPointF(slot->bitmap_left, slot->bitmap_top);
        glyph.advance = static_cast<qreal>(slot->advance.x) / 64.0;
        atlas->glyphs.insert(key, glyph);
        penX += packedWidth + kGlyphPadding;
        rowHeight = std::max(rowHeight, height);
        return true;
    };

    const TranscriptAtlasCodepoints codepoints =
        transcriptAtlasCodepoints(layout, speakerTitle);
    for (uint codepoint : codepoints.title) {
        if (!addGlyph(titleFace.face, codepoint, true, titlePixelSize)) {
            return fail(m_lastFailureReason.isEmpty()
                            ? QStringLiteral("transcript_add_title_glyph_failed")
                            : m_lastFailureReason);
        }
    }
    for (uint codepoint : codepoints.body) {
        if (!addGlyph(bodyFace.face,
                      codepoint,
                      clip.transcriptOverlay.bold,
                      bodyPixelSize)) {
            return fail(m_lastFailureReason.isEmpty()
                            ? QStringLiteral("transcript_add_body_glyph_failed")
                            : m_lastFailureReason);
        }
    }

    atlas->key = transcriptOverlayAtlasKey(clip, layout, speakerTitle);
    return !atlas->glyphs.isEmpty();
}

bool VulkanTextRenderer::buildTranscriptLayout(const QSize& outputSize,
                                               const TimelineClip& clip,
                                               const TranscriptOverlayLayout& layout,
                                               const QRectF& outputRect,
                                               const QString& speakerTitle,
                                               const Atlas& atlas,
                                               QVector<LaidOutGlyph>* glyphs,
                                               QVector<TranscriptBackground>* backgrounds,
                                               QVector<TranscriptHighlight>* highlights) const
{
    if (!glyphs || !backgrounds || !highlights ||
        !outputSize.isValid() || layout.lines.isEmpty() || outputRect.isEmpty() || atlas.key.isEmpty()) {
        return fail(QStringLiteral("transcript_layout_invalid_input"));
    }
    const int bodyPixelSize = qMax(1, static_cast<int>(std::round(clip.transcriptOverlay.fontPointSize)));
    const int titlePixelSize = qMax(1, static_cast<int>(std::round(clip.transcriptOverlay.fontPointSize * 0.62)));
    FaceGuard bodyFace;
    if (!loadFace(clip.transcriptOverlay.fontFamily,
                  clip.transcriptOverlay.bold,
                  bodyPixelSize,
                  &bodyFace)) {
        return fail(QStringLiteral("transcript_layout_font_load_failed"));
    }
    FaceGuard titleFace;
    const bool hasTitle = !speakerTitle.trimmed().isEmpty() &&
        loadFace(clip.transcriptOverlay.fontFamily, true, titlePixelSize, &titleFace);

    auto lineHeight = [](FT_Face face) {
        return static_cast<qreal>(face->size->metrics.height) / 64.0;
    };
    auto ascender = [](FT_Face face) {
        return static_cast<qreal>(face->size->metrics.ascender) / 64.0;
    };
    const qreal padding = qBound<qreal>(0.0, clip.transcriptOverlay.backgroundPadding, 400.0);
    const QRectF textBounds = outputRect.adjusted(padding, padding, -padding, -padding);
    if (textBounds.isEmpty()) {
        return fail(QStringLiteral("transcript_text_bounds_empty"));
    }
    if (clip.transcriptOverlay.showBackground) {
        if (clip.transcriptOverlay.backgroundFrameEnabled &&
            clip.transcriptOverlay.backgroundFrameWidth > 0.0) {
            QColor frameColor = clip.transcriptOverlay.backgroundFrameColor.isValid()
                ? clip.transcriptOverlay.backgroundFrameColor : QColor(Qt::white);
            frameColor.setAlphaF(clip.transcriptOverlay.backgroundFrameOpacity);
            const qreal inset = qMax<qreal>(0.0, clip.transcriptOverlay.backgroundFrameGap);
            backgrounds->push_back(TranscriptBackground{
                outputRect.adjusted(inset, inset, -inset, -inset), atlas.solidUv, frameColor,
                qBound<qreal>(0.0, clip.transcriptOverlay.backgroundCornerRadius, 128.0)});
        }
        QColor backgroundColor = clip.transcriptOverlay.backgroundColor.isValid()
            ? clip.transcriptOverlay.backgroundColor
            : QColor(Qt::black);
        backgroundColor.setAlphaF(qBound<qreal>(0.0, clip.transcriptOverlay.backgroundOpacity, 1.0));
        const qreal frameInset = clip.transcriptOverlay.backgroundFrameEnabled
            ? qMax<qreal>(0.0, clip.transcriptOverlay.backgroundFrameGap + clip.transcriptOverlay.backgroundFrameWidth)
            : 0.0;
        backgrounds->push_back(TranscriptBackground{
            outputRect.adjusted(frameInset, frameInset, -frameInset, -frameInset),
            atlas.solidUv,
            backgroundColor,
            qBound<qreal>(0.0, clip.transcriptOverlay.backgroundCornerRadius, 128.0)});
    }

    QVector<qreal> lineWidths;
    lineWidths.reserve(layout.lines.size());
    qreal contentWidth = 0.0;
    for (const TranscriptOverlayLine& line : layout.lines) {
        qreal width = 0.0;
        for (int wordIndex = 0; wordIndex < line.words.size(); ++wordIndex) {
            width += measureText(bodyFace.face, line.words.at(wordIndex));
            if (wordIndex + 1 < line.words.size()) {
                width += measureText(bodyFace.face, QStringLiteral(" "));
            }
        }
        lineWidths.push_back(width);
        contentWidth = qMax(contentWidth, width);
    }
    const qreal titleWidth = hasTitle ? measureText(titleFace.face, speakerTitle) : 0.0;
    contentWidth = qMax(contentWidth, titleWidth);
    const qreal titleGap = hasTitle ? clip.transcriptOverlay.fontPointSize * 0.30 : 0.0;
    const qreal contentHeight =
        (hasTitle ? lineHeight(titleFace.face) + titleGap : 0.0) +
        (lineHeight(bodyFace.face) * layout.lines.size());
    const qreal docScale = qMin(contentWidth > textBounds.width() ? textBounds.width() / contentWidth : 1.0,
                                contentHeight > textBounds.height() ? textBounds.height() / contentHeight : 1.0);
    qreal cursorY = textBounds.top();
    const QColor shadowColor = colorWithOpacity(clip.transcriptOverlay.shadowColor,
                                                clip.transcriptOverlay.shadowOpacity);
    const qreal shadowOffsetX = clip.transcriptOverlay.shadowOffsetX * docScale;
    const qreal shadowOffsetY = clip.transcriptOverlay.shadowOffsetY * docScale;
    const QColor outlineColor = colorWithOpacity(clip.transcriptOverlay.textOutlineColor,
                                                 clip.transcriptOverlay.textOutlineOpacity);
    const QVector<QPointF> outlineOffsets = clip.transcriptOverlay.textOutlineEnabled
        ? dilationOffsets(qMax<qreal>(0.0, clip.transcriptOverlay.textOutlineWidth) * docScale)
        : QVector<QPointF>{};

    auto emitRun = [&](FT_Face face,
                       const QString& text,
                       qreal x,
                       qreal baseline,
                       bool bold,
                       int pixelSize,
                       const QColor& color) {
        qreal cursor = x;
        FT_UInt previous = 0;
        for (uint codepoint : text.toUcs4()) {
            const FT_UInt glyphIndex = FT_Get_Char_Index(face, codepoint);
            if (FT_HAS_KERNING(face) && previous && glyphIndex) {
                FT_Vector delta{};
                FT_Get_Kerning(face, previous, glyphIndex, FT_KERNING_DEFAULT, &delta);
                cursor += (static_cast<qreal>(delta.x) / 64.0) * docScale;
            }
            const QString key = glyphKey(codepoint, bold, pixelSize);
            if (!atlas.glyphs.contains(key)) {
                continue;
            }
            const Glyph glyph = atlas.glyphs.value(key);
            const QRectF glyphRect(cursor + (glyph.bearing.x() * docScale),
                                   baseline - (glyph.bearing.y() * docScale),
                                   glyph.size.width() * docScale,
                                   glyph.size.height() * docScale);
            if (!glyphRect.isEmpty()) {
                glyphs->push_back(LaidOutGlyph{glyphRect, glyph.uv, color});
            }
            cursor += glyph.advance * docScale;
            previous = glyphIndex;
        }
    };

    auto emitDilatedRun = [&](FT_Face face,
                              const QString& text,
                              qreal x,
                              qreal baseline,
                              bool bold,
                              int pixelSize) {
        if (outlineOffsets.isEmpty()) {
            return;
        }
        for (const QPointF& offset : outlineOffsets) {
            emitRun(face,
                    text,
                    x + offset.x(),
                    baseline + offset.y(),
                    bold,
                    pixelSize,
                    outlineColor);
        }
    };

    QColor textColor = clip.transcriptOverlay.textColor.isValid()
        ? clip.transcriptOverlay.textColor
        : QColor(Qt::white);
    textColor.setAlphaF(textColor.alphaF() * qBound<qreal>(0.0, clip.transcriptOverlay.textOpacity, 1.0));
    const QColor highlightFillColor = clip.transcriptOverlay.highlightColor.isValid()
        ? clip.transcriptOverlay.highlightColor
        : QColor(QStringLiteral("#fff2a8"));
    const QColor highlightTextColor = clip.transcriptOverlay.highlightTextColor.isValid()
        ? clip.transcriptOverlay.highlightTextColor
        : QColor(QStringLiteral("#181818"));

    if (hasTitle) {
        const qreal x = textBounds.left() + qMax<qreal>(0.0, (textBounds.width() - (titleWidth * docScale)) / 2.0);
        const qreal baseline = cursorY + ascender(titleFace.face) * docScale;
        if (clip.transcriptOverlay.showShadow) {
            emitRun(titleFace.face,
                    speakerTitle,
                    x + shadowOffsetX,
                    baseline + shadowOffsetY,
                    true,
                    titlePixelSize,
                    shadowColor);
        }
        emitDilatedRun(titleFace.face, speakerTitle, x, baseline, true, titlePixelSize);
        emitRun(titleFace.face, speakerTitle, x, baseline, true, titlePixelSize, textColor);
        cursorY += (lineHeight(titleFace.face) + titleGap) * docScale;
    }

    const qreal spaceWidth = measureText(bodyFace.face, QStringLiteral(" ")) * docScale;
    const qreal bodyLineHeight = lineHeight(bodyFace.face) * docScale;
    const qreal bodyAscender = ascender(bodyFace.face) * docScale;
    const qreal bodyTextHeight =
        (static_cast<qreal>(bodyFace.face->size->metrics.height) / 64.0) * docScale;
    for (int lineIndex = 0; lineIndex < layout.lines.size(); ++lineIndex) {
        const TranscriptOverlayLine& line = layout.lines.at(lineIndex);
        qreal cursorX = textBounds.left() + qMax<qreal>(0.0, (textBounds.width() - (lineWidths.at(lineIndex) * docScale)) / 2.0);
        const qreal baseline = cursorY + bodyAscender;
        for (int wordIndex = 0; wordIndex < line.words.size(); ++wordIndex) {
            const QString& word = line.words.at(wordIndex);
            const qreal wordWidth = measureText(bodyFace.face, word) * docScale;
            const bool active = clip.transcriptOverlay.highlightCurrentWord &&
                                wordIndex == line.activeWord;
            if (active) {
                const qreal padX = 0.18 * clip.transcriptOverlay.fontPointSize * docScale;
                const qreal padY = 0.02 * clip.transcriptOverlay.fontPointSize * docScale;
                highlights->push_back(TranscriptHighlight{
                    QRectF(cursorX - padX,
                           baseline - bodyAscender - padY,
                           wordWidth + padX * 2.0,
                           bodyTextHeight + padY * 2.0),
                    highlightFillColor});
            }
            const QColor glyphColor = active ? highlightTextColor : textColor;
            if (clip.transcriptOverlay.showShadow && !active) {
                emitRun(bodyFace.face,
                        word,
                        cursorX + shadowOffsetX,
                        baseline + shadowOffsetY,
                        clip.transcriptOverlay.bold,
                        bodyPixelSize,
                        shadowColor);
            }
            emitDilatedRun(bodyFace.face,
                           word,
                           cursorX,
                           baseline,
                           clip.transcriptOverlay.bold,
                           bodyPixelSize);
            emitRun(bodyFace.face,
                    word,
                    cursorX,
                    baseline,
                    clip.transcriptOverlay.bold,
                    bodyPixelSize,
                    glyphColor);
            cursorX += wordWidth;
            if (wordIndex + 1 < line.words.size()) {
                cursorX += spaceWidth;
            }
        }
        cursorY += bodyLineHeight;
    }

    return !glyphs->isEmpty() ? true : fail(QStringLiteral("transcript_empty_glyph_layout"));
}

bool VulkanTextRenderer::ensureAtlasUploaded(VkCommandBuffer commandBuffer, const Atlas& atlas)
{
    if (!m_atlasResources || atlas.key.isEmpty()) {
        return fail(QStringLiteral("text_atlas_invalid"));
    }
    for (GpuAtlasCacheEntry& entry : m_gpuAtlasCache) {
        if (entry.key == atlas.key && entry.resources) {
            entry.lastUseSerial = ++m_gpuAtlasUseSerial;
            m_activeAtlasResources = entry.resources.get();
            m_uploadedAtlasKey = atlas.key;
            // beginFrameUploads() selects the descriptor owned by the acquired
            // swapchain/export frame slot. Rebind the persistent atlas for
            // that set even when no pixels changed; the other descriptor sets
            // may belong to in-flight frames.
            return entry.resources->setSampledImage(entry.resources->sampledImageView(),
                                                    entry.resources->sampledImageLayout());
        }
    }

    auto residentAtlasBytes = [&]() {
        qsizetype bytes = 0;
        for (const GpuAtlasCacheEntry& entry : m_gpuAtlasCache) {
            bytes += qMax<qsizetype>(0, entry.bytes);
        }
        return bytes;
    };
    auto evictOldestAtlas = [&]() {
        auto oldest = m_gpuAtlasCache.end();
        for (auto it = m_gpuAtlasCache.begin(); it != m_gpuAtlasCache.end(); ++it) {
            if (it->key == atlas.key) {
                continue;
            }
            if (oldest == m_gpuAtlasCache.end() ||
                it->lastUseSerial < oldest->lastUseSerial) {
                oldest = it;
            }
        }
        if (oldest == m_gpuAtlasCache.end()) {
            return false;
        }
        if (m_activeAtlasResources == oldest->resources.get()) {
            m_activeAtlasResources = nullptr;
        }
        if (m_uploadedAtlasKey == oldest->key) {
            m_uploadedAtlasKey.clear();
        }
        m_gpuAtlasCache.erase(oldest);
        return true;
    };
    auto pruneResidentAtlasCache = [&]() {
        while ((m_gpuAtlasCache.size() > kMaxResidentGpuTextAtlases ||
                residentAtlasBytes() > kMaxResidentGpuTextAtlasBytes) &&
               evictOldestAtlas()) {
        }
    };
    auto makeRoomForNewAtlas = [&]() {
        while ((m_gpuAtlasCache.size() >= kMaxResidentGpuTextAtlases ||
                residentAtlasBytes() >= kMaxResidentGpuTextAtlasBytes) &&
               evictOldestAtlas()) {
        }
    };
    auto createAndUpload = [&]() -> std::unique_ptr<VulkanResources> {
        auto resources = std::make_unique<VulkanResources>();
        if (!resources->initialize(m_physicalDevice,
                                   m_device,
                                   m_funcs,
                                   m_atlasResources->descriptorSetLayout()) ||
            !resources->beginFrameUploads(m_frameUploadSlot, m_frameUploadSlotCount)) {
            const QString resourceFailure = resources->lastError().trimmed();
            fail(resourceFailure.isEmpty()
                     ? QStringLiteral("text_atlas_resource_create_failed")
                     : QStringLiteral("text_atlas_resource_create_failed: %1")
                           .arg(resourceFailure));
            return nullptr;
        }
        if (!resources->uploadImageTexture(commandBuffer, atlas.image)) {
            const QString resourceFailure = resources->lastError().trimmed();
            fail(resourceFailure.isEmpty()
                     ? QStringLiteral("text_atlas_upload_failed")
                     : QStringLiteral("text_atlas_upload_failed: %1")
                           .arg(resourceFailure));
            return nullptr;
        }
        return resources;
    };

    makeRoomForNewAtlas();
    std::unique_ptr<VulkanResources> resources = createAndUpload();
    if (!resources && !m_gpuAtlasCache.empty()) {
        const QString firstFailure = m_lastFailureReason;
        vkDeviceWaitIdle(m_device);
        while (evictOldestAtlas()) {
        }
        resources = createAndUpload();
        if (!resources && !firstFailure.isEmpty() && !m_lastFailureReason.contains(firstFailure)) {
            m_lastFailureReason += QStringLiteral("; first_attempt=%1").arg(firstFailure);
        }
    }
    if (!resources) {
        return false;
    }
    m_gpuAtlasCache.push_back(GpuAtlasCacheEntry{
        atlas.key,
        std::move(resources),
        atlas.image.rgbaPremultiplied.size(),
        ++m_gpuAtlasUseSerial,
        m_frameUploadSlot,
        true,
    });
    m_activeAtlasResources = m_gpuAtlasCache.back().resources.get();
    m_uploadedAtlasKey = atlas.key;
    pruneResidentAtlasCache();
    return true;
}

bool VulkanTextRenderer::atlasIsResident(const QString& atlasKey) const
{
    if (atlasKey.isEmpty()) {
        return false;
    }
    for (const GpuAtlasCacheEntry& entry : m_gpuAtlasCache) {
        if (entry.key == atlasKey && entry.resources) {
            return true;
        }
    }
    return false;
}

VulkanResources* VulkanTextRenderer::activeAtlasResources() const
{
    return m_activeAtlasResources ? m_activeAtlasResources : m_atlasResources.get();
}

const VulkanTextRenderer::SpeakerLayoutCache* VulkanTextRenderer::speakerLabelLayout(
    const QSize& outputSize,
    const render_detail::SpeakerLabelOverlaySpec& spec) const
{
    const QString layoutKey = speakerLabelLayoutKey(outputSize, spec);
    if (m_speakerLayoutCache.valid && m_speakerLayoutCache.layoutKey == layoutKey) {
        return &m_speakerLayoutCache;
    }

    SpeakerLayoutCache rebuilt;
    rebuilt.layoutKey = layoutKey;
    rebuilt.valid = buildAtlasAndLayout(outputSize,
                                        spec,
                                        &rebuilt.atlas,
                                        &rebuilt.glyphs,
                                        &rebuilt.cards);
    if (!rebuilt.valid) {
        m_speakerLayoutCache = SpeakerLayoutCache{};
        return nullptr;
    }
    m_speakerLayoutCache = rebuilt;
    return &m_speakerLayoutCache;
}

const VulkanTextRenderer::TranscriptLayoutCache* VulkanTextRenderer::transcriptOverlayLayout(
    const QSize& outputSize,
    const TimelineClip& clip,
    const TranscriptOverlayLayout& layout,
    const QRectF& outputRect,
    const QString& speakerTitle) const
{
    const QString layoutKey = transcriptOverlayLayoutKey(outputSize, clip, layout, outputRect, speakerTitle);
    if (m_transcriptLayoutCache.valid && m_transcriptLayoutCache.layoutKey == layoutKey) {
        return &m_transcriptLayoutCache;
    }
    const QString atlasKey = transcriptOverlayAtlasKey(clip, layout, speakerTitle);

    TranscriptLayoutCache rebuilt;
    rebuilt.layoutKey = layoutKey;
    rebuilt.atlasKey = atlasKey;
    if (m_transcriptLayoutCache.valid && m_transcriptLayoutCache.atlasKey == atlasKey) {
        rebuilt.atlas = m_transcriptLayoutCache.atlas;
        rebuilt.valid = buildTranscriptLayout(outputSize,
                                              clip,
                                              layout,
                                              outputRect,
                                              speakerTitle,
                                              rebuilt.atlas,
                                              &rebuilt.glyphs,
                                              &rebuilt.backgrounds,
                                              &rebuilt.highlights);
    } else {
        rebuilt.valid = buildTranscriptAtlasAndLayout(outputSize,
                                                      clip,
                                                      layout,
                                                      outputRect,
                                                      speakerTitle,
                                                      &rebuilt.atlas,
                                                      &rebuilt.glyphs,
                                                      &rebuilt.backgrounds,
                                                      &rebuilt.highlights);
        rebuilt.atlasKey = rebuilt.atlas.key;
    }
    if (!rebuilt.valid) {
        m_transcriptLayoutCache = TranscriptLayoutCache{};
        return nullptr;
    }
    m_transcriptLayoutCache = rebuilt;
    return &m_transcriptLayoutCache;
}

const VulkanTextRenderer::TitleLayoutCache* VulkanTextRenderer::titleOverlayLayout(
    const QSize& outputSize,
    const EvaluatedTitle& title) const
{
    // Title animation state is deliberately excluded here. The glyph atlas,
    // pattern tiles, window geometry, and mesh vertices are stable across
    // fly-in/fade frames; position and opacity are applied at draw time.
    const QString layoutMaterial =
        QStringLiteral("title-layout-v1|") +
        QString::number(outputSize.width()) + QLatin1Char('x') + QString::number(outputSize.height()) + QLatin1Char('|') +
        title.text + QLatin1Char('|') +
        title.fontFamily + QLatin1Char('|') +
        QString::number(title.fontSize, 'f', 3) + QLatin1Char('|') +
        QString::number(title.bold ? 1 : 0) + QLatin1Char('|') +
        QString::number(static_cast<quint32>(title.color.rgba())) + QLatin1Char('|') +
        title.logoPath + QLatin1Char('|') +
        QString::number(title.logoAfterTextArcFit ? 1 : 0) + QLatin1Char('|') +
        QString::number(title.logoArcPaddingDegrees, 'f', 2) + QLatin1Char('|') +
        QString::number(title.logoScale, 'f', 3) + QLatin1Char('|') +
        QString::number(title.hideReverseFacing ? 1 : 0) + QLatin1Char('|') +
        title.surfaceMode + QLatin1Char('|') +
        QString::number(title.surfaceAmount, 'f', 4) + QLatin1Char('|') +
        QString::number(title.surfaceRadius, 'f', 4) + QLatin1Char('|') +
        title.textPatternImagePath + QLatin1Char('|') +
        QString::number(static_cast<int>(title.textMaterialStyle)) + QLatin1Char('|') +
        QString::number(title.textPatternScale, 'f', 3) + QLatin1Char('|') +
        QString::number(title.windowEnabled ? 1 : 0) + QLatin1Char('|') +
        QString::number(static_cast<quint32>(title.windowColor.rgba())) + QLatin1Char('|') +
        QString::number(title.windowOpacity, 'f', 3) + QLatin1Char('|') +
        QString::number(title.windowPadding, 'f', 3) + QLatin1Char('|') +
        QString::number(title.windowFrameEnabled ? 1 : 0) + QLatin1Char('|') +
        QString::number(static_cast<quint32>(title.windowFrameColor.rgba())) + QLatin1Char('|') +
        QString::number(title.windowFrameOpacity, 'f', 3) + QLatin1Char('|') +
        QString::number(title.windowFrameWidth, 'f', 3) + QLatin1Char('|') +
        QString::number(title.windowFrameGap, 'f', 3) + QLatin1Char('|') +
        title.windowFramePatternImagePath + QLatin1Char('|') +
        QString::number(static_cast<int>(title.windowFrameMaterialStyle)) + QLatin1Char('|') +
        QString::number(title.windowFramePatternScale, 'f', 3) + QLatin1Char('|') +
        QString::number(title.vulkan3DExtrudeEnabled ? 1 : 0) + QLatin1Char('|') +
        QString::number(static_cast<int>(title.textExtrudeMode)) + QLatin1Char('|') +
        QString::number(title.vulkan3DExtrudeDepth, 'f', 3) + QLatin1Char('|') +
        QString::number(title.vulkan3DBevelScale, 'f', 3) + QLatin1Char('|') +
        QString::number(title.dropShadowEnabled ? 1 : 0) + QLatin1Char('|') +
        QString::number(static_cast<quint32>(title.dropShadowColor.rgba())) + QLatin1Char('|') +
        QString::number(title.dropShadowOpacity, 'f', 3) + QLatin1Char('|') +
        QString::number(title.dropShadowOffsetX, 'f', 3) + QLatin1Char('|') +
        QString::number(title.dropShadowOffsetY, 'f', 3);
    const QString layoutKey =
        QString::fromLatin1(QCryptographicHash::hash(layoutMaterial.toUtf8(), QCryptographicHash::Sha1).toHex());
    if (auto it = m_titleLayoutCache.find(layoutKey); it != m_titleLayoutCache.end()) {
        it->lastUseSerial = ++m_titleLayoutCacheUseSerial;
        return &it->layout;
    }

    EvaluatedTitle stableTitle = title;
    stableTitle.x = 0.0;
    stableTitle.y = 0.0;
    stableTitle.opacity = 1.0;

    TitleLayoutCache rebuilt;
    rebuilt.layoutKey = layoutKey;
    rebuilt.valid = buildTitleAtlasAndLayout(outputSize,
                                             stableTitle,
                                             &rebuilt.atlas,
                                             &rebuilt.glyphs,
                                             &rebuilt.backgrounds,
                                             &rebuilt.center,
                                             &rebuilt.surfaceRect);
    for (const LaidOutGlyph& glyph : rebuilt.glyphs) {
        if (!glyph.extrudable || glyph.rect.isEmpty()) {
            continue;
        }
        rebuilt.textRect = rebuilt.textRect.isNull()
            ? glyph.rect
            : rebuilt.textRect.united(glyph.rect);
    }
    const bool surfaceMeshRequired =
        jcut::warp3d::isActive(surfaceWarpForTitle(title));
    const bool extrusionMeshRequired =
        title.vulkan3DExtrudeEnabled &&
        title.textExtrudeMode != TextExtrudeMode::None &&
        title.vulkan3DExtrudeDepth > 0.001;
    if (rebuilt.valid && (surfaceMeshRequired || extrusionMeshRequired)) {
        const qreal meshQuality = qBound<qreal>(0.5, title.vulkan3DMeshQuality, 4.0);
        const TitleMeshExtrusionOptions meshOptions{
            title.fontFamily,
            title.bold,
            qBound(24, qRound(title.fontSize * 4.0 * meshQuality), 1024),
            extrusionMeshRequired && !surfaceMeshRequired
                ? title.vulkan3DExtrudeDepth
                : 0.0,
            extrusionMeshRequired && !surfaceMeshRequired &&
                    title.textExtrudeMode == TextExtrudeMode::ErodedSolid
                ? title.vulkan3DBevelScale
                : 0.0};
        const QString meshMaterial =
            title.text + QLatin1Char('|') +
            meshOptions.fontFamily + QLatin1Char('|') +
            QString::number(meshOptions.bold ? 1 : 0) + QLatin1Char('|') +
            QString::number(meshOptions.pixelHeight) + QLatin1Char('|') +
            QString::number(meshOptions.depth, 'f', 3) + QLatin1Char('|') +
            QString::number(meshOptions.bevelScale, 'f', 3) + QLatin1Char('|') +
            QString::number(meshQuality, 'f', 2);
        rebuilt.meshKey = QString::fromLatin1(
            QCryptographicHash::hash(meshMaterial.toUtf8(), QCryptographicHash::Sha1).toHex());
        for (auto it = m_titleLayoutCache.cbegin(); it != m_titleLayoutCache.cend(); ++it) {
            if (it->layout.valid && it->layout.meshKey == rebuilt.meshKey) {
                rebuilt.meshVertices = it->layout.meshVertices;
                break;
            }
        }
        if (rebuilt.meshVertices.isEmpty()) {
            rebuilt.meshVertices = buildExtrudedTitleMesh(title.text, meshOptions, nullptr);
        }
    }
    rebuilt.atlasKey = rebuilt.atlas.key;
    if (!rebuilt.valid) {
        return nullptr;
    }
    constexpr qsizetype kMaxTitleLayoutCacheEntries = 32;
    while (m_titleLayoutCache.size() >= kMaxTitleLayoutCacheEntries) {
        auto oldest = m_titleLayoutCache.begin();
        for (auto it = m_titleLayoutCache.begin(); it != m_titleLayoutCache.end(); ++it) {
            if (it->lastUseSerial < oldest->lastUseSerial) {
                oldest = it;
            }
        }
        m_titleLayoutCache.erase(oldest);
    }
    TitleLayoutCacheEntry entry;
    entry.layout = std::move(rebuilt);
    entry.lastUseSerial = ++m_titleLayoutCacheUseSerial;
    auto inserted = m_titleLayoutCache.insert(layoutKey, std::move(entry));
    return &inserted->layout;
}

void VulkanTextRenderer::drawGlyph(VkCommandBuffer commandBuffer,
                                   const QSize& swapSize,
                                   const QRectF& rect,
                                   const QRectF& uv,
                                   const QColor& color)
{
    VulkanResources* atlasResources = activeAtlasResources();
    if (!isReady() || !atlasResources || !color.isValid() || color.alpha() <= 0 || rect.isEmpty()) {
        return;
    }
    VkViewport viewport{};
    viewport.x = 0.0f;
    viewport.y = 0.0f;
    viewport.width = static_cast<float>(std::max(1, swapSize.width()));
    viewport.height = static_cast<float>(std::max(1, swapSize.height()));
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    VkRect2D scissor{};
    scissor.offset = {0, 0};
    scissor.extent = {static_cast<uint32_t>(std::max(1, swapSize.width())),
                      static_cast<uint32_t>(std::max(1, swapSize.height()))};

    VulkanTextPipeline::Push push{};
    mvpForScreenRect(rect, swapSize, push.mvp);
    push.uvRect[0] = static_cast<float>(uv.x());
    push.uvRect[1] = static_cast<float>(uv.y());
    push.uvRect[2] = static_cast<float>(uv.width());
    push.uvRect[3] = static_cast<float>(uv.height());
    push.color[0] = static_cast<float>(color.redF());
    push.color[1] = static_cast<float>(color.greenF());
    push.color[2] = static_cast<float>(color.blueF());
    push.color[3] = static_cast<float>(color.alphaF());
    push.material[0] = 0.0f;
    push.material[1] = 1.0f;
    push.material[2] = 0.0f;
    push.material[3] = 0.0f;
    push.patternRect[0] = static_cast<float>(uv.x());
    push.patternRect[1] = static_cast<float>(uv.y());
    push.patternRect[2] = static_cast<float>(uv.width());
    push.patternRect[3] = static_cast<float>(uv.height());
    m_pipeline->bindAndDraw(commandBuffer,
                            viewport,
                            scissor,
                            atlasResources->descriptorSet(),
                            atlasResources->frameUniformDynamicOffset(),
                            push);
}

void VulkanTextRenderer::drawGlyphWithMvp(VkCommandBuffer commandBuffer,
                                          const QSize& swapSize,
                                          const float mvp[16],
                                          const QRectF& uv,
                                          const QColor& color,
                                          int materialStyle,
                                          qreal patternScale,
                                          const QRectF& patternUv)
{
    VulkanResources* atlasResources = activeAtlasResources();
    if (!isReady() || !atlasResources || !color.isValid() || color.alpha() <= 0 || !mvp) {
        return;
    }
    VkViewport viewport{};
    viewport.x = 0.0f;
    viewport.y = 0.0f;
    viewport.width = static_cast<float>(std::max(1, swapSize.width()));
    viewport.height = static_cast<float>(std::max(1, swapSize.height()));
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    VkRect2D scissor{};
    scissor.offset = {0, 0};
    scissor.extent = {static_cast<uint32_t>(std::max(1, swapSize.width())),
                      static_cast<uint32_t>(std::max(1, swapSize.height()))};

    VulkanTextPipeline::Push push{};
    std::copy(mvp, mvp + 16, push.mvp);
    push.uvRect[0] = static_cast<float>(uv.x());
    push.uvRect[1] = static_cast<float>(uv.y());
    push.uvRect[2] = static_cast<float>(uv.width());
    push.uvRect[3] = static_cast<float>(uv.height());
    push.color[0] = static_cast<float>(color.redF());
    push.color[1] = static_cast<float>(color.greenF());
    push.color[2] = static_cast<float>(color.blueF());
    push.color[3] = static_cast<float>(color.alphaF());
    push.material[0] = static_cast<float>(qBound(0, materialStyle, 4));
    push.material[1] = static_cast<float>(qBound<qreal>(0.10, patternScale, 8.0));
    push.material[2] = 0.0f;
    push.material[3] = 0.0f;
    const QRectF pattern = patternUv.isEmpty() ? uv : patternUv;
    push.patternRect[0] = static_cast<float>(pattern.x());
    push.patternRect[1] = static_cast<float>(pattern.y());
    push.patternRect[2] = static_cast<float>(pattern.width());
    push.patternRect[3] = static_cast<float>(pattern.height());
    m_pipeline->bindAndDraw(commandBuffer,
                            viewport,
                            scissor,
                            atlasResources->descriptorSet(),
                            atlasResources->frameUniformDynamicOffset(),
                            push);
}

bool VulkanTextRenderer::drawTitleMesh(VkCommandBuffer commandBuffer,
                                       const QSize& swapSize,
                                       const QSize& outputSize,
                                       const QRectF& outputTargetRect,
                                       const EvaluatedTitle& title,
                                       const TitleLayoutCache& layout,
                                       TitleDepthPass depthPass,
                                       qreal opacityMultiplier,
                                       const QColor& colorOverride,
                                       const QPointF& centerOffset)
{
    VulkanResources* atlasResources = activeAtlasResources();
    if (!atlasResources || layout.meshVertices.isEmpty()) return false;
    EvaluatedTitle meshTitle = title;
    const jcut::warp3d::SurfaceWarp surfaceWarp = surfaceWarpForTitle(meshTitle);
    const bool surfaceActive = jcut::warp3d::isActive(surfaceWarp);
    const qreal surfacePixelScale = surfaceActive
        ? titleSurfacePixelScale(layout.surfaceRect, surfaceWarp)
        : meshTitle.fontSize;
    const qreal worldScale = titleMeshWorldScale(
        surfacePixelScale, outputSize, meshTitle);
    const QString meshBufferKey = layout.layoutKey + QLatin1Char('|') +
        QString::number(meshTitle.vulkan3DYawDegrees, 'f', 3) + QLatin1Char('|') +
        QString::number(meshTitle.vulkan3DPitchDegrees, 'f', 3) + QLatin1Char('|') +
        QString::number(meshTitle.vulkan3DRollDegrees, 'f', 3) + QLatin1Char('|') +
        QString::number(meshTitle.vulkan3DDepth, 'f', 3) + QLatin1Char('|') +
        jcut::warp3d::normalizedSurfaceMode(surfaceWarp.mode) + QLatin1Char('|') +
        QString::number(surfaceWarp.amount, 'f', 3) + QLatin1Char('|') +
        QString::number(surfaceWarp.radius, 'f', 3) + QLatin1Char('|') +
        QString::number(surfaceWarp.phaseDegrees, 'f', 3) + QLatin1Char('|') +
        QString::number(surfaceWarp.segments) + QLatin1Char('|') +
        QString::number(qBound<qreal>(0.5, meshTitle.vulkan3DMeshQuality, 4.0), 'f', 2) + QLatin1Char('|') +
        (depthPass == TitleDepthPass::All
             ? QStringLiteral("all")
             : QStringLiteral("split"));
    auto meshIt = m_titleMeshBuffers.find(meshBufferKey);
    TitleMeshBufferEntry* meshBuffer =
        meshIt != m_titleMeshBuffers.end() && meshIt.value().uploaded
            ? &meshIt.value()
            : nullptr;
    if (meshBuffer) {
        ++m_titleMeshHitCount;
        meshBuffer->lastUseSerial = ++m_titleMeshUseSerial;
        meshBuffer->lastUseFrameGeneration = m_titleMeshFrameGeneration;
        meshBuffer->lastUseFrameSlot = m_frameUploadSlot;
    } else {
        ++m_titleMeshRebuildCount;
    }
    QVector<TitleMeshVertex> orderedVertices;
    uint32_t preparedBehindVertexCount = 0;
    if (!meshBuffer) {
        const QVector<TitleMeshVertex> sourceVertices =
            jcut::warp3d::isActive(surfaceWarp)
                ? titleMeshInSurfaceSpace(layout.meshVertices,
                                          surfaceWarp,
                                          layout.textRect,
                                          layout.surfaceRect)
                : layout.meshVertices;
        QVector<TitleMeshVertex> warpedVertices = warpedTitleMeshVertices(
            subdividedTitleMeshForSurfaceWarp(sourceVertices,
                                              surfaceWarp,
                                              meshTitle.vulkan3DMeshQuality),
            surfaceWarp);
        if (meshTitle.hideReverseFacing) {
            warpedVertices = cameraFacingCylinderTriangles(
                warpedVertices,
                surfaceWarp,
                meshTitle.vulkan3DYawDegrees,
                meshTitle.vulkan3DPitchDegrees);
        }
        const float yaw = qDegreesToRadians(static_cast<float>(meshTitle.vulkan3DYawDegrees));
        const float pitch = qDegreesToRadians(static_cast<float>(meshTitle.vulkan3DPitchDegrees));
        const float cy = std::cos(yaw), sy = std::sin(yaw);
        const float cx = std::cos(pitch), sx = std::sin(pitch);
        auto orderedForPass = [&](TitleDepthPass pass) {
            QVector<TitleMeshVertex> passVertices = verticesForTitleDepthPass(
                warpedVertices, pass, meshTitle, surfaceWarp, worldScale);
            // The overlay render passes do not universally expose a depth
            // attachment. Keep transparent bevels and side walls ordered in
            // camera space, but prepare both subject-depth halves from one
            // warped mesh instead of repeating all geometry work.
            QVector<int> triangles;
            triangles.reserve(passVertices.size() / 3);
            for (int i = 0; i + 2 < passVertices.size(); i += 3) {
                triangles.push_back(i);
            }
            const auto cameraZ = [&](int index) {
                const QVector3D p =
                    (passVertices.at(index).position +
                     passVertices.at(index + 1).position +
                     passVertices.at(index + 2).position) / 3.0f;
                const float zAfterYaw = -sy * p.x() + cy * p.z();
                return sx * p.y() + cx * zAfterYaw;
            };
            std::stable_sort(
                triangles.begin(), triangles.end(),
                [&](int left, int right) {
                    return cameraZ(left) < cameraZ(right);
                });
            QVector<TitleMeshVertex> sorted;
            sorted.reserve(passVertices.size());
            for (int index : triangles) {
                sorted.append(passVertices.at(index));
                sorted.append(passVertices.at(index + 1));
                sorted.append(passVertices.at(index + 2));
            }
            return sorted;
        };
        if (depthPass == TitleDepthPass::All) {
            orderedVertices = orderedForPass(TitleDepthPass::All);
        } else {
            QVector<TitleMeshVertex> behind =
                orderedForPass(TitleDepthPass::BehindSubject);
            QVector<TitleMeshVertex> front =
                orderedForPass(TitleDepthPass::InFrontOfSubject);
            preparedBehindVertexCount =
                static_cast<uint32_t>(behind.size());
            orderedVertices.reserve(behind.size() + front.size());
            orderedVertices += behind;
            orderedVertices += front;
        }
    }
    const uint32_t uploadedVertexCount =
        meshBuffer ? meshBuffer->vertexCount
                   : static_cast<uint32_t>(orderedVertices.size());
    if (uploadedVertexCount == 0) {
        return false;
    }
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(
        qMax<uint32_t>(1, uploadedVertexCount) * sizeof(TitleMeshVertex));
    if (!meshBuffer && !ensureTitleMeshBuffer(meshBufferKey, bytes, &meshBuffer)) return false;
    if (!meshBuffer) {
        return false;
    }
    if (!meshBuffer->uploaded) {
        void* mapped = nullptr;
        if (vkMapMemory(m_device, meshBuffer->memory, 0, bytes, 0, &mapped) != VK_SUCCESS || !mapped) return false;
        std::memcpy(mapped, orderedVertices.constData(), static_cast<size_t>(bytes));
        vkUnmapMemory(m_device, meshBuffer->memory);
        meshBuffer->vertexCount = static_cast<uint32_t>(orderedVertices.size());
        if (depthPass != TitleDepthPass::All) {
            meshBuffer->behindVertexCount = preparedBehindVertexCount;
            meshBuffer->frontFirstVertex = meshBuffer->behindVertexCount;
            meshBuffer->frontVertexCount =
                meshBuffer->vertexCount - meshBuffer->behindVertexCount;
        }
        meshBuffer->uploaded = true;
    }
    uint32_t firstVertex = 0;
    uint32_t drawVertexCount = meshBuffer->vertexCount;
    if (depthPass == TitleDepthPass::BehindSubject) {
        drawVertexCount = meshBuffer->behindVertexCount;
    } else if (depthPass == TitleDepthPass::InFrontOfSubject) {
        firstVertex = meshBuffer->frontFirstVertex;
        drawVertexCount = meshBuffer->frontVertexCount;
    }
    if (drawVertexCount == 0) {
        return false;
    }
    meshBuffer->lastUseSerial = ++m_titleMeshUseSerial;
    meshBuffer->lastUseFrameGeneration = m_titleMeshFrameGeneration;
    meshBuffer->lastUseFrameSlot = m_frameUploadSlot;
    VkViewport viewport{0.0f, 0.0f, static_cast<float>(qMax(1, swapSize.width())),
                        static_cast<float>(qMax(1, swapSize.height())), 0.0f, 1.0f};
    VkRect2D scissor{};
    scissor.offset = {0, 0};
    scissor.extent = {static_cast<uint32_t>(qMax(1, swapSize.width())), static_cast<uint32_t>(qMax(1, swapSize.height()))};
    const QPointF baseCenter = surfaceActive
        ? layout.surfaceRect.center()
        : layout.center;
    const QPointF animatedCenter =
        baseCenter + QPointF(title.x, title.y) + centerOffset;
    const QPointF center(animatedCenter.x(), animatedCenter.y());
    VulkanTextPipeline::Push push{};
    float outputMvp[16];
    mvpForTitleMesh(center, surfacePixelScale, outputSize, meshTitle, outputMvp);
    const QMatrix4x4 previewMap =
        outputNdcToSwapNdc(outputSize, outputTargetRect, swapSize);
    QMatrix4x4 outputMvpMatrix;
    std::copy(outputMvp, outputMvp + 16, outputMvpMatrix.data());
    const QMatrix4x4 mappedMvp = previewMap * outputMvpMatrix;
    std::copy(mappedMvp.constData(), mappedMvp.constData() + 16, push.mvp);
    const QColor color = colorOverride.isValid()
        ? colorOverride
        : (title.color.isValid() ? title.color : QColor(Qt::white));
    push.color[0] = color.redF(); push.color[1] = color.greenF(); push.color[2] = color.blueF();
    push.color[3] = qBound<qreal>(
        0.0,
        color.alphaF() * title.opacity * qBound<qreal>(0.0, opacityMultiplier, 1.0),
        1.0);
    push.material[0] = -1.0f;
    push.material[1] = 1.0f;
    push.material[2] = qDegreesToRadians(static_cast<float>(meshTitle.vulkan3DYawDegrees));
    push.material[3] = qDegreesToRadians(static_cast<float>(meshTitle.vulkan3DPitchDegrees));
    push.uvRect[2] = 1.0f;
    push.uvRect[3] = 1.0f;
    push.extra[0] = qDegreesToRadians(static_cast<float>(meshTitle.vulkan3DRollDegrees));
    push.extra[1] = static_cast<float>(qBound<qreal>(0.25, meshTitle.surfaceBrightness, 2.0));
    m_pipeline->bindAndDrawMesh(commandBuffer,
                                viewport,
                                scissor,
                                atlasResources->descriptorSet(),
                                atlasResources->frameUniformDynamicOffset(),
                                meshBuffer->buffer,
                                drawVertexCount,
                                push,
                                firstVertex);
    return true;
}

bool VulkanTextRenderer::drawTitleSurfaceBackground(VkCommandBuffer commandBuffer,
                                                    const QSize& swapSize,
                                                    const QSize& outputSize,
                                                    const QRectF& outputTargetRect,
                                                    const EvaluatedTitle& title,
                                                    const TitleLayoutCache& layout,
                                                    const TranscriptBackground& background,
                                                    const QPointF& animationOffset,
                                                    TitleDepthPass depthPass,
                                                    qreal opacityMultiplier)
{
    VulkanResources* atlasResources = activeAtlasResources();
    const jcut::warp3d::SurfaceWarp surfaceWarp = surfaceWarpForTitle(title);
    if (!atlasResources || !jcut::warp3d::isActive(surfaceWarp) || background.rect.isEmpty()) {
        return false;
    }

    const QRectF backingRect = titleBackgroundRectInSurfaceSpace(
        background.rect,
        layout.surfaceRect,
        surfaceWarp,
        title.surfaceBackground360 &&
            titleBackgroundCanUseFullCylinder(background.materialStyle));
    const qreal surfacePixelScale = titleSurfacePixelScale(
        layout.surfaceRect, surfaceWarp);
    const qreal worldScale = titleMeshWorldScale(
        surfacePixelScale, outputSize, title);
    const QString meshBufferKey = QStringLiteral("surface-bg|") +
        layout.layoutKey + QLatin1Char('|') +
        QString::number(backingRect.x(), 'f', 4) + QLatin1Char('|') +
        QString::number(backingRect.y(), 'f', 4) + QLatin1Char('|') +
        QString::number(backingRect.width(), 'f', 4) + QLatin1Char('|') +
        QString::number(backingRect.height(), 'f', 4) + QLatin1Char('|') +
        jcut::warp3d::normalizedSurfaceMode(surfaceWarp.mode) + QLatin1Char('|') +
        QString::number(surfaceWarp.amount, 'f', 3) + QLatin1Char('|') +
        QString::number(surfaceWarp.radius, 'f', 3) + QLatin1Char('|') +
        QString::number(surfaceWarp.phaseDegrees, 'f', 3) + QLatin1Char('|') +
        QString::number(surfaceWarp.segments) + QLatin1Char('|') +
        (title.surfaceBackground360 ? QStringLiteral("bg360") : QStringLiteral("bg-local")) + QLatin1Char('|') +
        QString::number(title.vulkan3DYawDegrees, 'f', 3) + QLatin1Char('|') +
        QString::number(title.vulkan3DPitchDegrees, 'f', 3) + QLatin1Char('|') +
        QString::number(title.vulkan3DRollDegrees, 'f', 3) + QLatin1Char('|') +
        QString::number(title.vulkan3DDepth, 'f', 3) + QLatin1Char('|') +
        (depthPass == TitleDepthPass::All
             ? QStringLiteral("all")
             : QStringLiteral("split"));
    auto meshIt = m_titleMeshBuffers.find(meshBufferKey);
    TitleMeshBufferEntry* meshBuffer =
        meshIt != m_titleMeshBuffers.end() && meshIt.value().uploaded
            ? &meshIt.value()
            : nullptr;
    if (meshBuffer) {
        ++m_titleMeshHitCount;
        meshBuffer->lastUseSerial = ++m_titleMeshUseSerial;
        meshBuffer->lastUseFrameGeneration = m_titleMeshFrameGeneration;
        meshBuffer->lastUseFrameSlot = m_frameUploadSlot;
    } else {
        ++m_titleMeshRebuildCount;
    }
    QVector<TitleMeshVertex> vertices;
    uint32_t preparedBehindVertexCount = 0;
    if (!meshBuffer) {
        vertices = warpedTitleMeshVertices(
            titleSurfaceRectMesh(backingRect, surfaceWarp.segments),
            surfaceWarp);
        if (title.hideReverseFacing) {
            vertices = cameraFacingCylinderTriangles(
                vertices, surfaceWarp,
                title.vulkan3DYawDegrees,
                title.vulkan3DPitchDegrees);
        }
        if (depthPass == TitleDepthPass::All) {
            vertices = verticesForTitleDepthPass(
                vertices, depthPass, title, surfaceWarp, worldScale);
        } else {
            QVector<TitleMeshVertex> behind = verticesForTitleDepthPass(
                vertices,
                TitleDepthPass::BehindSubject,
                title,
                surfaceWarp,
                worldScale);
            QVector<TitleMeshVertex> front = verticesForTitleDepthPass(
                vertices,
                TitleDepthPass::InFrontOfSubject,
                title,
                surfaceWarp,
                worldScale);
            preparedBehindVertexCount =
                static_cast<uint32_t>(behind.size());
            vertices.clear();
            vertices.reserve(behind.size() + front.size());
            vertices += behind;
            vertices += front;
        }
    }
    const int vertexCount =
        meshBuffer
            ? static_cast<int>(meshBuffer->vertexCount)
            : vertices.size();
    if (vertexCount <= 0) {
        return false;
    }
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(
        qMax(1, vertexCount) * static_cast<int>(sizeof(TitleMeshVertex)));
    if (!meshBuffer && !ensureTitleMeshBuffer(meshBufferKey, bytes, &meshBuffer)) {
        return false;
    }
    if (!meshBuffer) {
        return false;
    }
    if (!meshBuffer->uploaded) {
        void* mapped = nullptr;
        if (vkMapMemory(m_device, meshBuffer->memory, 0, bytes, 0, &mapped) != VK_SUCCESS || !mapped) {
            return false;
        }
        std::memcpy(mapped, vertices.constData(), static_cast<size_t>(bytes));
        vkUnmapMemory(m_device, meshBuffer->memory);
        meshBuffer->vertexCount = static_cast<uint32_t>(vertices.size());
        if (depthPass != TitleDepthPass::All) {
            meshBuffer->behindVertexCount = preparedBehindVertexCount;
            meshBuffer->frontFirstVertex = preparedBehindVertexCount;
            meshBuffer->frontVertexCount =
                meshBuffer->vertexCount - preparedBehindVertexCount;
        }
        meshBuffer->uploaded = true;
    }
    uint32_t firstVertex = 0;
    uint32_t drawVertexCount = meshBuffer->vertexCount;
    if (depthPass == TitleDepthPass::BehindSubject) {
        drawVertexCount = meshBuffer->behindVertexCount;
    } else if (depthPass == TitleDepthPass::InFrontOfSubject) {
        firstVertex = meshBuffer->frontFirstVertex;
        drawVertexCount = meshBuffer->frontVertexCount;
    }
    if (drawVertexCount == 0) {
        return false;
    }
    meshBuffer->lastUseSerial = ++m_titleMeshUseSerial;
    meshBuffer->lastUseFrameGeneration = m_titleMeshFrameGeneration;
    meshBuffer->lastUseFrameSlot = m_frameUploadSlot;

    VkViewport viewport{0.0f, 0.0f, static_cast<float>(qMax(1, swapSize.width())),
                        static_cast<float>(qMax(1, swapSize.height())), 0.0f, 1.0f};
    VkRect2D scissor{};
    scissor.offset = {0, 0};
    scissor.extent = {static_cast<uint32_t>(qMax(1, swapSize.width())),
                      static_cast<uint32_t>(qMax(1, swapSize.height()))};

    float outputMvp[16];
    mvpForTitleMesh(layout.surfaceRect.center() + animationOffset,
                    surfacePixelScale,
                    outputSize,
                    title,
                    outputMvp);
    const QMatrix4x4 previewMap =
        outputNdcToSwapNdc(outputSize, outputTargetRect, swapSize);
    QMatrix4x4 outputMvpMatrix;
    std::copy(outputMvp, outputMvp + 16, outputMvpMatrix.data());
    const QMatrix4x4 mappedMvp = previewMap * outputMvpMatrix;

    VulkanTextPipeline::Push push{};
    std::copy(mappedMvp.constData(), mappedMvp.constData() + 16, push.mvp);
    push.color[0] = background.color.redF();
    push.color[1] = background.color.greenF();
    push.color[2] = background.color.blueF();
    push.color[3] = static_cast<float>(
        qBound<qreal>(
            0.0,
            background.color.alphaF() * qBound<qreal>(0.0, opacityMultiplier, 1.0),
            1.0));
    const QRectF uv = background.uv.isEmpty() ? layout.atlas.solidUv : background.uv;
    const QRectF pattern = background.patternUv.isEmpty() ? uv : background.patternUv;
    push.uvRect[0] = static_cast<float>(uv.x());
    push.uvRect[1] = static_cast<float>(uv.y());
    push.uvRect[2] = static_cast<float>(uv.width());
    push.uvRect[3] = static_cast<float>(uv.height());
    push.material[0] = background.materialStyle == 0
        ? -2.0f
        : static_cast<float>(qBound(0, background.materialStyle, 5));
    push.material[1] = static_cast<float>(qBound<qreal>(0.10, background.patternScale, 8.0));
    push.material[2] = qDegreesToRadians(static_cast<float>(title.vulkan3DYawDegrees));
    push.material[3] = qDegreesToRadians(static_cast<float>(title.vulkan3DPitchDegrees));
    push.patternRect[0] = static_cast<float>(pattern.x());
    push.patternRect[1] = static_cast<float>(pattern.y());
    push.patternRect[2] = static_cast<float>(pattern.width());
    push.patternRect[3] = static_cast<float>(pattern.height());
    push.extra[0] = qDegreesToRadians(static_cast<float>(title.vulkan3DRollDegrees));
    push.extra[1] = static_cast<float>(qBound<qreal>(0.25, title.surfaceBrightness, 2.0));
    m_pipeline->bindAndDrawMesh(commandBuffer,
                                viewport,
                                scissor,
                                atlasResources->descriptorSet(),
                                atlasResources->frameUniformDynamicOffset(),
                                meshBuffer->buffer,
                                drawVertexCount,
                                push,
                                firstVertex);
    return true;
}

void VulkanTextRenderer::drawSolidRoundedRect(VkCommandBuffer commandBuffer,
                                              const QSize& swapSize,
                                              const QRectF& rect,
                                              qreal radius,
                                              const QRectF& uv,
                                              const QColor& color)
{
    if (!isReady() || !color.isValid() || color.alpha() <= 0 || rect.isEmpty()) {
        return;
    }
    const QRect bounded = rect.normalized().toAlignedRect().intersected(
        QRect(0, 0, std::max(1, swapSize.width()), std::max(1, swapSize.height())));
    if (bounded.isEmpty()) {
        return;
    }
    const int r = std::max(0, std::min({
        static_cast<int>(std::round(radius)),
        bounded.width() / 2,
        bounded.height() / 2
    }));
    auto drawSpan = [&](int x, int y, int w, int h) {
        if (w <= 0 || h <= 0) {
            return;
        }
        drawGlyph(commandBuffer, swapSize, QRectF(x, y, w, h), uv, color);
    };
    const int x = bounded.x();
    const int y = bounded.y();
    const int w = bounded.width();
    const int h = bounded.height();
    if (r <= 0) {
        drawSpan(x, y, w, h);
        return;
    }
    drawSpan(x + r, y, w - (2 * r), h);
    drawSpan(x, y + r, r, h - (2 * r));
    drawSpan(x + w - r, y + r, r, h - (2 * r));
    for (int dy = 0; dy < r; ++dy) {
        const double yCenter = static_cast<double>(r) - static_cast<double>(dy) - 0.5;
        const int dx = static_cast<int>(std::floor(
            std::sqrt(std::max(0.0, static_cast<double>(r * r) - (yCenter * yCenter)))));
        const int inset = std::max(0, r - dx);
        drawSpan(x + inset, y + dy, w - (2 * inset), 1);
        drawSpan(x + inset, y + h - dy - 1, w - (2 * inset), 1);
    }
}

bool VulkanTextRenderer::drawSpeakerLabel(VkCommandBuffer commandBuffer,
                                          const QSize& swapSize,
                                          const QSize& outputSize,
                                          const QRectF& outputTargetRect,
                                          const render_detail::SpeakerLabelOverlaySpec& spec)
{
    m_lastFailureReason.clear();
    if (!isReady() || commandBuffer == VK_NULL_HANDLE || !swapSize.isValid() || !outputSize.isValid()) {
        return fail(QStringLiteral("speaker_draw_invalid_state"));
    }
    const SpeakerLayoutCache* layout = speakerLabelLayout(outputSize, spec);
    if (!layout || !ensureAtlasUploaded(commandBuffer, layout->atlas)) {
        return fail(m_lastFailureReason.isEmpty()
                        ? QStringLiteral("speaker_draw_atlas_unavailable")
                        : m_lastFailureReason);
    }

    const qreal scaleX = outputTargetRect.width() / qMax<qreal>(1.0, outputSize.width());
    const qreal scaleY = outputTargetRect.height() / qMax<qreal>(1.0, outputSize.height());
    auto mapRect = [&](const QRectF& rect) {
        return QRectF(outputTargetRect.left() + rect.left() * scaleX,
                      outputTargetRect.top() + rect.top() * scaleY,
                      rect.width() * scaleX,
                      rect.height() * scaleY);
    };

    for (const QRectF& card : layout->cards) {
        const QRectF mapped = mapRect(card);
        const qreal scale = qMin(scaleX, scaleY);
        const qreal borderWidth = qBound<qreal>(0.0, spec.borderWidth, 16.0) * scale;
        const qreal radius = qBound<qreal>(0.0, spec.backgroundCornerRadius, 128.0) * scale;
        if (borderWidth > 0.0 && spec.borderColor.alpha() > 0) {
            drawSolidRoundedRect(commandBuffer,
                                 swapSize,
                                 mapped,
                                 radius,
                                 layout->atlas.solidUv,
                                 spec.borderColor);
        }
        const QRectF backgroundRect = borderWidth > 0.0
            ? mapped.adjusted(borderWidth, borderWidth, -borderWidth, -borderWidth)
            : mapped;
        drawSolidRoundedRect(commandBuffer,
                             swapSize,
                             backgroundRect,
                             qMax<qreal>(0.0, radius - borderWidth),
                             layout->atlas.solidUv,
                             spec.backgroundColor);
    }
    const QVector<qreal> speakerExtrusion = textExtrusionLayerOffsets(
        spec.textExtrudeMode, spec.textExtrudeDepth);
    for (int layerIndex = 0; layerIndex < speakerExtrusion.size(); ++layerIndex) {
        const int layer = speakerExtrusion.size() - layerIndex;
        for (const LaidOutGlyph& glyph : layout->glyphs) {
            QColor side = glyph.color.darker(175);
            const QRectF uv = spec.textExtrudeMode == TextExtrudeMode::ErodedSolid &&
                    layer <= qRound(1.0 + spec.textExtrudeBevelScale * 2.0) &&
                    !glyph.erodedUv.isEmpty()
                ? glyph.erodedUv : glyph.uv;
            const qreal offset = speakerExtrusion.at(layerIndex);
            drawGlyph(commandBuffer, swapSize,
                      mapRect(glyph.rect.translated(offset, offset * 0.58)), uv, side);
        }
    }
    for (const LaidOutGlyph& glyph : layout->glyphs) {
        drawGlyph(commandBuffer, swapSize, mapRect(glyph.rect), glyph.uv, glyph.color);
    }
    return true;
}

bool VulkanTextRenderer::prepareSpeakerLabelAtlas(VkCommandBuffer commandBuffer,
                                                  const QSize& outputSize,
                                                  const render_detail::SpeakerLabelOverlaySpec& spec)
{
    m_lastFailureReason.clear();
    if (!isReady() || commandBuffer == VK_NULL_HANDLE || !outputSize.isValid()) {
        return fail(QStringLiteral("speaker_prepare_invalid_state"));
    }
    const SpeakerLayoutCache* layout = speakerLabelLayout(outputSize, spec);
    if (!layout) {
        return fail(m_lastFailureReason.isEmpty()
                        ? QStringLiteral("speaker_layout_failed")
                        : m_lastFailureReason);
    }
    if (!ensureAtlasUploaded(commandBuffer, layout->atlas)) {
        return fail(m_lastFailureReason.isEmpty()
                        ? QStringLiteral("speaker_atlas_upload_failed")
                        : m_lastFailureReason);
    }
    return true;
}

bool VulkanTextRenderer::speakerLabelAtlasNeedsUpload(
    const QSize& outputSize,
    const render_detail::SpeakerLabelOverlaySpec& spec) const
{
    const SpeakerLayoutCache* layout = speakerLabelLayout(outputSize, spec);
    return !layout || !atlasIsResident(layout->atlas.key);
}

bool VulkanTextRenderer::drawTranscriptOverlay(VkCommandBuffer commandBuffer,
                                               const QSize& swapSize,
                                               const QSize& outputSize,
                                               const QRectF& outputTargetRect,
                                               const TimelineClip& clip,
                                               const TranscriptOverlayLayout& layout,
                                               const QRectF& outputRect,
                                               const QString& speakerTitle,
                                               qreal opacityMultiplier)
{
    m_lastFailureReason.clear();
    if (!isReady() || commandBuffer == VK_NULL_HANDLE || !swapSize.isValid() ||
        !outputSize.isValid() || layout.lines.isEmpty() || outputRect.isEmpty()) {
        return fail(QStringLiteral("transcript_draw_invalid_state"));
    }
    const qreal overlayOpacity =
        qBound<qreal>(0.0, opacityMultiplier, 1.0);
    if (overlayOpacity <= 0.001) {
        return true;
    }
    const TranscriptLayoutCache* cachedLayout =
        transcriptOverlayLayout(outputSize, clip, layout, outputRect, speakerTitle);
    if (!cachedLayout || !ensureAtlasUploaded(commandBuffer, cachedLayout->atlas)) {
        return fail(m_lastFailureReason.isEmpty()
                        ? QStringLiteral("transcript_draw_atlas_unavailable")
                        : m_lastFailureReason);
    }

    const qreal scaleX = outputTargetRect.width() / qMax<qreal>(1.0, outputSize.width());
    const qreal scaleY = outputTargetRect.height() / qMax<qreal>(1.0, outputSize.height());
    auto mapRect = [&](const QRectF& rect) {
        return QRectF(outputTargetRect.left() + rect.left() * scaleX,
                      outputTargetRect.top() + rect.top() * scaleY,
                      rect.width() * scaleX,
                      rect.height() * scaleY);
    };

    for (const TranscriptBackground& background : cachedLayout->backgrounds) {
        drawSolidRoundedRect(commandBuffer,
                             swapSize,
                             mapRect(background.rect),
                             background.radius * qMin(scaleX, scaleY),
                             cachedLayout->atlas.solidUv,
                             colorWithMultipliedOpacity(background.color,
                                                        overlayOpacity));
    }
    for (const TranscriptHighlight& highlight : cachedLayout->highlights) {
        drawSolidRoundedRect(commandBuffer,
                             swapSize,
                             mapRect(highlight.rect),
                             0.0,
                             cachedLayout->atlas.solidUv,
                             colorWithMultipliedOpacity(
                                 highlight.color.isValid()
                                     ? highlight.color
                                     : QColor(QStringLiteral("#fff2a8")),
                                 overlayOpacity));
    }
    const auto& textSettings = clip.transcriptOverlay;
    const QVector<qreal> transcriptExtrusion = textExtrusionLayerOffsets(
        textSettings.textExtrudeMode, textSettings.textExtrudeDepth);
    for (int layerIndex = 0; layerIndex < transcriptExtrusion.size(); ++layerIndex) {
        const int layer = transcriptExtrusion.size() - layerIndex;
        for (const LaidOutGlyph& glyph : cachedLayout->glyphs) {
            QColor side = colorWithMultipliedOpacity(glyph.color.darker(175),
                                                     overlayOpacity);
            const QRectF uv = textSettings.textExtrudeMode == TextExtrudeMode::ErodedSolid &&
                    layer <= qRound(1.0 + textSettings.textExtrudeBevelScale * 2.0) &&
                    !glyph.erodedUv.isEmpty()
                ? glyph.erodedUv : glyph.uv;
            const qreal offset = transcriptExtrusion.at(layerIndex);
            drawGlyph(commandBuffer, swapSize,
                      mapRect(glyph.rect.translated(offset, offset * 0.58)), uv, side);
        }
    }

    const ClipEffectPreset subtitleEffect =
        transcriptSubtitleEffectSupported(textSettings.subtitleEffectPreset)
            ? textSettings.subtitleEffectPreset
            : ClipEffectPreset::None;
    const qreal effectScale = qBound<qreal>(0.0, textSettings.subtitleEffectScale, 16.0);
    const qreal effectSpeed = qBound<qreal>(-32.0, textSettings.subtitleEffectSpeed, 32.0);
    const int effectRows = qBound(1, textSettings.subtitleEffectRows, 128);
    if (subtitleEffect == ClipEffectPreset::NeonGlow) {
        const int glowPasses = qBound(4, effectRows, 18);
        const qreal radiusStep = qMax<qreal>(0.8, effectScale * 0.9);
        for (int pass = glowPasses; pass >= 1; --pass) {
            const qreal angle = (pass % 6) * M_PI / 3.0;
            const QPointF offset(std::cos(angle) * radiusStep * pass,
                                 std::sin(angle) * radiusStep * pass);
            const qreal alpha = overlayOpacity * qBound<qreal>(0.04, 0.34 / pass, 0.34);
            const QColor glow = colorWithRgb(0.10, 0.95, 1.00, alpha);
            for (const LaidOutGlyph& glyph : cachedLayout->glyphs) {
                drawGlyph(commandBuffer, swapSize, mapRect(glyph.rect.translated(offset)), glyph.uv, glow);
            }
        }
    } else if (subtitleEffect == ClipEffectPreset::RgbSplit) {
        const qreal offset = qMax<qreal>(0.75, effectScale * 2.2 + std::abs(effectSpeed) * 0.35);
        const QColor red = colorWithRgb(1.0, 0.05, 0.02, overlayOpacity * 0.55);
        const QColor cyan = colorWithRgb(0.0, 0.90, 1.0, overlayOpacity * 0.55);
        for (const LaidOutGlyph& glyph : cachedLayout->glyphs) {
            drawGlyph(commandBuffer, swapSize, mapRect(glyph.rect.translated(-offset, 0.0)), glyph.uv, red);
            drawGlyph(commandBuffer, swapSize, mapRect(glyph.rect.translated(offset, 0.0)), glyph.uv, cyan);
        }
    } else if (subtitleEffect == ClipEffectPreset::SobelEdges) {
        const qreal radius = qMax<qreal>(1.0, effectScale * 1.35);
        const QColor edge = colorWithRgb(0.0, 0.0, 0.0, overlayOpacity * 0.72);
        const QVector<QPointF> offsets{
            {-radius, 0.0}, {radius, 0.0}, {0.0, -radius}, {0.0, radius},
            {-radius, -radius}, {radius, -radius}, {-radius, radius}, {radius, radius}};
        for (const QPointF& offset : offsets) {
            for (const LaidOutGlyph& glyph : cachedLayout->glyphs) {
                drawGlyph(commandBuffer, swapSize, mapRect(glyph.rect.translated(offset)), glyph.uv, edge);
            }
        }
    } else if (subtitleEffect == ClipEffectPreset::HalftoneMosaic) {
        const qreal offset = qMax<qreal>(1.0, 0.45 * effectRows);
        const QColor dotShadow = colorWithRgb(1.0, 1.0, 1.0, overlayOpacity * qBound<qreal>(0.12, effectScale * 0.12, 0.45));
        for (int i = 0; i < cachedLayout->glyphs.size(); ++i) {
            const LaidOutGlyph& glyph = cachedLayout->glyphs.at(i);
            const QPointF step((i % 2 == 0 ? -offset : offset), (i % 3 - 1) * offset * 0.45);
            drawGlyph(commandBuffer, swapSize, mapRect(glyph.rect.translated(step)), glyph.uv, dotShadow);
        }
    } else if (subtitleEffect == ClipEffectPreset::GlassRefraction) {
        const qreal offset = qMax<qreal>(0.75, effectScale * 1.8);
        const QColor refractA = colorWithRgb(0.85, 0.95, 1.0, overlayOpacity * 0.30);
        const QColor refractB = colorWithRgb(1.0, 0.85, 0.95, overlayOpacity * 0.22);
        for (int i = 0; i < cachedLayout->glyphs.size(); ++i) {
            const LaidOutGlyph& glyph = cachedLayout->glyphs.at(i);
            const qreal wobble = std::sin((i + 1) * 0.73 + effectSpeed) * offset;
            drawGlyph(commandBuffer, swapSize, mapRect(glyph.rect.translated(wobble, -offset * 0.45)), glyph.uv, refractA);
            drawGlyph(commandBuffer, swapSize, mapRect(glyph.rect.translated(-wobble * 0.6, offset * 0.35)), glyph.uv, refractB);
        }
    }
    for (const LaidOutGlyph& glyph : cachedLayout->glyphs) {
        drawGlyph(commandBuffer,
                  swapSize,
                  mapRect(glyph.rect),
                  glyph.uv,
                  colorWithMultipliedOpacity(glyph.color, overlayOpacity));
    }
    return true;
}

bool VulkanTextRenderer::prepareTranscriptOverlayAtlas(VkCommandBuffer commandBuffer,
                                                       const QSize& outputSize,
                                                       const TimelineClip& clip,
                                                       const TranscriptOverlayLayout& layout,
                                                       const QRectF& outputRect,
                                                       const QString& speakerTitle)
{
    m_lastFailureReason.clear();
    if (!isReady() || commandBuffer == VK_NULL_HANDLE || !outputSize.isValid() ||
        layout.lines.isEmpty() || outputRect.isEmpty()) {
        return fail(QStringLiteral("transcript_prepare_invalid_state"));
    }
    const TranscriptLayoutCache* cachedLayout =
        transcriptOverlayLayout(outputSize, clip, layout, outputRect, speakerTitle);
    if (!cachedLayout) {
        return fail(m_lastFailureReason.isEmpty()
                        ? QStringLiteral("transcript_layout_failed")
                        : m_lastFailureReason);
    }
    if (!ensureAtlasUploaded(commandBuffer, cachedLayout->atlas)) {
        return fail(m_lastFailureReason.isEmpty()
                        ? QStringLiteral("transcript_atlas_upload_failed")
                        : m_lastFailureReason);
    }
    return true;
}

bool VulkanTextRenderer::transcriptOverlayAtlasNeedsUpload(
    const QSize& outputSize,
    const TimelineClip& clip,
    const TranscriptOverlayLayout& layout,
    const QRectF& outputRect,
    const QString& speakerTitle) const
{
    const TranscriptLayoutCache* cachedLayout =
        transcriptOverlayLayout(outputSize, clip, layout, outputRect, speakerTitle);
    return !cachedLayout || !atlasIsResident(cachedLayout->atlas.key);
}

bool VulkanTextRenderer::prepareTitleOverlayAtlas(VkCommandBuffer commandBuffer,
                                                  const QSize& outputSize,
                                                  const EvaluatedTitle& title)
{
    m_lastFailureReason.clear();
    if (!isReady() || commandBuffer == VK_NULL_HANDLE || !outputSize.isValid() ||
        !title.valid || title.text.trimmed().isEmpty()) {
        return fail(QStringLiteral("title_prepare_invalid_state"));
    }
    const TitleLayoutCache* layout = titleOverlayLayout(outputSize, title);
    if (!layout) {
        return fail(m_lastFailureReason.isEmpty()
                        ? QStringLiteral("title_layout_failed")
                        : m_lastFailureReason);
    }
    if (!ensureAtlasUploaded(commandBuffer, layout->atlas)) {
        return fail(m_lastFailureReason.isEmpty()
                        ? QStringLiteral("title_atlas_upload_failed")
                        : m_lastFailureReason);
    }
    return true;
}

bool VulkanTextRenderer::titleOverlayAtlasNeedsUpload(
    const QSize& outputSize,
    const EvaluatedTitle& title) const
{
    const TitleLayoutCache* layout = titleOverlayLayout(outputSize, title);
    return !layout || !atlasIsResident(layout->atlas.key);
}

bool VulkanTextRenderer::drawTitleOverlay3D(VkCommandBuffer commandBuffer,
                                            const QSize& swapSize,
                                            const QSize& outputSize,
                                            const QRectF& outputTargetRect,
                                            const EvaluatedTitle& title,
                                            TitleDepthPass depthPass)
{
    m_lastFailureReason.clear();
    if (!isReady() || commandBuffer == VK_NULL_HANDLE || !swapSize.isValid() ||
        !outputSize.isValid() || outputTargetRect.isEmpty() || !title.valid ||
        title.text.trimmed().isEmpty() || title.opacity <= 0.001) {
        return fail(QStringLiteral("title_draw_invalid_state"));
    }
    const TitleLayoutCache* layout = titleOverlayLayout(outputSize, title);
    if (!layout || !ensureAtlasUploaded(commandBuffer, layout->atlas)) {
        return fail(m_lastFailureReason.isEmpty()
                        ? QStringLiteral("title_draw_atlas_unavailable")
                        : m_lastFailureReason);
    }

    const QPointF animationOffset(title.x, title.y);
    const qreal titleOpacity = qBound<qreal>(0.0, title.opacity, 1.0);
    auto withTitleOpacity = [&](QColor color) {
        color.setAlphaF(qBound<qreal>(0.0, color.alphaF() * titleOpacity, 1.0));
        return color;
    };
    const QMatrix4x4 previewMap =
        outputNdcToSwapNdc(outputSize, outputTargetRect, swapSize);
    constexpr qreal depthPassOpacityMultiplier = 1.0;
    auto outputTitleMvp = [&](const QRectF& rect, float outMvp[16]) {
        float outputMvp[16];
        mvpForTitle3DRect(rect,
                          layout->center + animationOffset,
                          outputSize,
                          title,
                          outputMvp);
        QMatrix4x4 outputMvpMatrix;
        std::copy(outputMvp, outputMvp + 16, outputMvpMatrix.data());
        const QMatrix4x4 mappedMvp = previewMap * outputMvpMatrix;
        std::copy(mappedMvp.constData(), mappedMvp.constData() + 16, outMvp);
    };

    bool surfaceDrawn = false;
    for (const TranscriptBackground& background : layout->backgrounds) {
        if (drawTitleSurfaceBackground(commandBuffer,
                                       swapSize,
                                       outputSize,
                                       outputTargetRect,
                                       title,
                                       *layout,
                                       background,
                                       animationOffset,
                                       depthPass,
                                       depthPassOpacityMultiplier)) {
            surfaceDrawn = true;
            continue;
        }
        if (depthPass != TitleDepthPass::All) {
            continue;
        }
        float mvp[16];
        outputTitleMvp(background.rect.translated(animationOffset), mvp);
        drawGlyphWithMvp(commandBuffer,
                         swapSize,
                         mvp,
                         background.uv.isEmpty() ? layout->atlas.solidUv : background.uv,
                         withTitleOpacity(background.color),
                         background.materialStyle,
                         background.patternScale,
                         background.patternUv);
    }
    const bool surfaceMeshRequired =
        jcut::warp3d::isActive(surfaceWarpForTitle(title));
    const bool extrusionMeshRequired =
        title.vulkan3DExtrudeEnabled &&
        title.textExtrudeMode != TextExtrudeMode::None;
    const bool contourMeshRequired =
        surfaceMeshRequired || extrusionMeshRequired;
    bool shadowMeshDrawn = false;
    if (contourMeshRequired && title.dropShadowEnabled &&
        title.dropShadowOpacity > 0.0) {
        QColor shadow = title.dropShadowColor.isValid()
            ? title.dropShadowColor
            : QColor(Qt::black);
        shadow.setAlphaF(qBound<qreal>(
            0.0,
            shadow.alphaF() * title.dropShadowOpacity,
            1.0));
        shadowMeshDrawn =
            drawTitleMesh(commandBuffer,
                          swapSize,
                          outputSize,
                          outputTargetRect,
                          title,
                          *layout,
                          depthPass,
                          depthPassOpacityMultiplier,
                          shadow,
                          QPointF(title.dropShadowOffsetX,
                                  title.dropShadowOffsetY));
    }
    const bool meshDrawn = contourMeshRequired &&
        drawTitleMesh(commandBuffer,
                      swapSize,
                      outputSize,
                      outputTargetRect,
                      title,
                      *layout,
                      depthPass,
                      depthPassOpacityMultiplier);
    if (depthPass != TitleDepthPass::All) {
        return surfaceDrawn || meshDrawn;
    }
    if (!meshDrawn && title.vulkan3DExtrudeEnabled && title.vulkan3DExtrudeDepth > 0.001) {
        // Build a continuous sidewall. Large gaps between a small number of
        // translated glyph copies read as repeated text rather than solid
        // geometry, especially at the maximum depth.
        const bool stackedCopies = title.textExtrudeMode == TextExtrudeMode::StackedCopies;
        const QVector<qreal> layerOffsets = textExtrusionLayerOffsets(
            title.textExtrudeMode, title.vulkan3DExtrudeDepth);
        const int layers = layerOffsets.size();
        const int bevelLayers = qBound(1, qRound(1.0 + title.vulkan3DBevelScale * 2.0), qMax(1, layers));
        for (int layerIndex = 0; layerIndex < layers; ++layerIndex) {
            const int layer = layers - layerIndex;
            const qreal faceT = static_cast<qreal>(layer) / qMax<qreal>(1.0, layers);
            const qreal layerOffset = layerOffsets.at(layerIndex);
            for (const LaidOutGlyph& glyph : layout->glyphs) {
                if (!glyph.extrudable) continue;
                QColor side = glyph.color;
                // Keep the side wall opaque enough to read as geometry. The
                // previous translucent near-black copies disappeared into the
                // dark lower-third window and looked like an ordinary shadow.
                const qreal light = qBound<qreal>(0.34,
                    0.62 - faceT * 0.20 + title.vulkan3DBevelScale * 0.08,
                    0.76);
                side.setRedF(qBound<qreal>(0.0, side.redF() * light, 1.0));
                side.setGreenF(qBound<qreal>(0.0, side.greenF() * light, 1.0));
                side.setBlueF(qBound<qreal>(0.0, side.blueF() * qMin<qreal>(0.82, light + 0.08), 1.0));
                side.setAlphaF(qBound<qreal>(0.58,
                                             side.alphaF() * (0.76 + title.vulkan3DBevelScale * 0.10),
                                             0.96));
                const QRectF extrudedRect =
                    glyph.rect.translated(animationOffset)
                        .translated(layerOffset, layerOffset * 0.58);
                const QRectF sideUv = !stackedCopies &&
                        layer <= bevelLayers && !glyph.erodedUv.isEmpty()
                    ? glyph.erodedUv : glyph.uv;
                float mvp[16];
                outputTitleMvp(extrudedRect, mvp);
                drawGlyphWithMvp(commandBuffer,
                                 swapSize,
                                 mvp,
                                 sideUv,
                                 withTitleOpacity(side),
                                 0,
                                 1.0,
                                 layout->atlas.solidUv);
            }
        }
    }
    for (const LaidOutGlyph& glyph : layout->glyphs) {
        if (meshDrawn && glyph.extrudable) continue;
        if (shadowMeshDrawn && !glyph.extrudable) continue;
        float mvp[16];
        outputTitleMvp(glyph.rect.translated(animationOffset), mvp);
        drawGlyphWithMvp(commandBuffer,
                         swapSize,
                         mvp,
                         glyph.uv,
                         withTitleOpacity(glyph.color),
                         glyph.materialStyle,
                         glyph.patternScale,
                         glyph.patternUv);
    }
    return true;
}
QByteArray erodeGlyphAlpha(const FT_Bitmap& bitmap, int radius)
{
    const int width = static_cast<int>(bitmap.width);
    const int height = static_cast<int>(bitmap.rows);
    if (width <= 0 || height <= 0) return {};
    QByteArray current(width * height, char(0));
    for (int y = 0; y < height; ++y) {
        const unsigned char* row = bitmap.buffer + y * bitmap.pitch;
        for (int x = 0; x < width; ++x) current[y * width + x] = static_cast<char>(row[x]);
    }
    QByteArray next(current.size(), char(0));
    for (int pass = 0; pass < qMax(0, radius); ++pass) {
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                unsigned char minimum = 255;
                for (int oy = -1; oy <= 1; ++oy) {
                    for (int ox = -1; ox <= 1; ++ox) {
                        const int sx = x + ox;
                        const int sy = y + oy;
                        const unsigned char sample = (sx < 0 || sy < 0 || sx >= width || sy >= height)
                            ? 0 : static_cast<unsigned char>(current.at(sy * width + sx));
                        minimum = qMin(minimum, sample);
                    }
                }
                next[y * width + x] = static_cast<char>(minimum);
            }
        }
        current.swap(next);
    }
    return current;
}
