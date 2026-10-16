#include "title_mesh_extrusion.h"

#include <QFile>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QPointF>
#include <QRectF>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include <fontconfig/fontconfig.h>

#include <mapbox/earcut.hpp>

namespace {

using Ring = QVector<QVector2D>;
using Point = std::array<double, 2>;

struct Contour {
    Ring points;
    double area = 0.0;
    int sourceOrder = 0;
};

struct Shape {
    int outerIndex = -1;
    QVector<int> holeIndices;
};

struct OutlineState {
    QVector<Contour> contours;
    Ring current;
    QVector2D pen;
    QVector2D minimum{std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
    QVector2D maximum{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()};
    qreal flatness = 0.5;
};

double signedArea(const Ring& ring)
{
    double result = 0.0;
    for (int i = 0; i < ring.size(); ++i) {
        const QVector2D& a = ring.at(i);
        const QVector2D& b = ring.at((i + 1) % ring.size());
        result += static_cast<double>(a.x()) * b.y() - static_cast<double>(b.x()) * a.y();
    }
    return result * 0.5;
}

void addPoint(OutlineState* state, const QVector2D& point);

qreal distanceToLine(const QVector2D& point, const QVector2D& a, const QVector2D& b)
{
    const QVector2D ab = b - a;
    const float length = ab.length();
    if (length < 1e-6f) {
        return (point - a).length();
    }
    return std::abs((ab.x() * (a.y() - point.y())) - ((a.x() - point.x()) * ab.y())) / length;
}

void appendQuadratic(OutlineState* state,
                     const QVector2D& p0,
                     const QVector2D& p1,
                     const QVector2D& p2,
                     int depth = 0)
{
    const qreal error = distanceToLine(p1, p0, p2);
    if (error <= state->flatness || depth >= 12) {
        addPoint(state, p2);
        return;
    }

    const QVector2D p01 = (p0 + p1) * 0.5f;
    const QVector2D p12 = (p1 + p2) * 0.5f;
    const QVector2D p012 = (p01 + p12) * 0.5f;
    appendQuadratic(state, p0, p01, p012, depth + 1);
    appendQuadratic(state, p012, p12, p2, depth + 1);
}

void appendCubic(OutlineState* state,
                 const QVector2D& p0,
                 const QVector2D& p1,
                 const QVector2D& p2,
                 const QVector2D& p3,
                 int depth = 0)
{
    const qreal error = qMax(distanceToLine(p1, p0, p3),
                             distanceToLine(p2, p0, p3));
    if (error <= state->flatness || depth >= 14) {
        addPoint(state, p3);
        return;
    }

    const QVector2D p01 = (p0 + p1) * 0.5f;
    const QVector2D p12 = (p1 + p2) * 0.5f;
    const QVector2D p23 = (p2 + p3) * 0.5f;
    const QVector2D p012 = (p01 + p12) * 0.5f;
    const QVector2D p123 = (p12 + p23) * 0.5f;
    const QVector2D p0123 = (p012 + p123) * 0.5f;
    appendCubic(state, p0, p01, p012, p0123, depth + 1);
    appendCubic(state, p0123, p123, p23, p3, depth + 1);
}

void addPoint(OutlineState* state, const QVector2D& point)
{
    if (!state->current.isEmpty() &&
        (state->current.constLast() - point).lengthSquared() < 1e-8f) {
        return;
    }
    state->current.push_back(point);
    state->minimum.setX(qMin(state->minimum.x(), point.x()));
    state->minimum.setY(qMin(state->minimum.y(), point.y()));
    state->maximum.setX(qMax(state->maximum.x(), point.x()));
    state->maximum.setY(qMax(state->maximum.y(), point.y()));
}

QVector2D pointFromFt(const FT_Vector* point, const QVector2D& pen)
{
    return {static_cast<float>(point->x) / 64.0f + pen.x(),
            static_cast<float>(point->y) / 64.0f + pen.y()};
}

void finishContour(OutlineState* state)
{
    if (state->current.size() > 2 &&
        (state->current.constFirst() - state->current.constLast()).lengthSquared() < 1e-6f) {
        state->current.removeLast();
    }
    if (state->current.size() >= 3) {
        const double area = signedArea(state->current);
        if (std::abs(area) > 1e-6) {
            const int sourceOrder = state->contours.size();
            state->contours.push_back({std::move(state->current), area, sourceOrder});
        }
    }
    state->current.clear();
}

int moveTo(const FT_Vector* to, void* user)
{
    auto* state = static_cast<OutlineState*>(user);
    finishContour(state);
    addPoint(state, pointFromFt(to, state->pen));
    return 0;
}

int lineTo(const FT_Vector* to, void* user)
{
    auto* state = static_cast<OutlineState*>(user);
    addPoint(state, pointFromFt(to, state->pen));
    return 0;
}

int conicTo(const FT_Vector* control, const FT_Vector* to, void* user)
{
    auto* state = static_cast<OutlineState*>(user);
    if (state->current.isEmpty()) return 0;
    const QVector2D p0 = state->current.constLast();
    const QVector2D p1 = pointFromFt(control, state->pen);
    const QVector2D p2 = pointFromFt(to, state->pen);
    appendQuadratic(state, p0, p1, p2);
    return 0;
}

int cubicTo(const FT_Vector* c1, const FT_Vector* c2, const FT_Vector* to, void* user)
{
    auto* state = static_cast<OutlineState*>(user);
    if (state->current.isEmpty()) return 0;
    const QVector2D p0 = state->current.constLast();
    const QVector2D p1 = pointFromFt(c1, state->pen);
    const QVector2D p2 = pointFromFt(c2, state->pen);
    const QVector2D p3 = pointFromFt(to, state->pen);
    appendCubic(state, p0, p1, p2, p3);
    return 0;
}

bool containsPoint(const QVector2D& point, const Ring& ring)
{
    bool inside = false;
    for (int i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
        const QVector2D& a = ring.at(i);
        const QVector2D& b = ring.at(j);
        if ((a.y() > point.y()) != (b.y() > point.y()) &&
            point.x() < (b.x() - a.x()) * (point.y() - a.y()) / (b.y() - a.y() + 1e-12f) + a.x()) {
            inside = !inside;
        }
    }
    return inside;
}

QVector2D centroid(const Ring& ring)
{
    QVector2D c;
    for (const QVector2D& point : ring) c += point;
    return ring.isEmpty() ? c : c / ring.size();
}

QRectF boundsForRing(const Ring& ring)
{
    if (ring.isEmpty()) {
        return {};
    }
    float minX = ring.constFirst().x();
    float maxX = minX;
    float minY = ring.constFirst().y();
    float maxY = minY;
    for (const QVector2D& point : ring) {
        minX = qMin(minX, point.x());
        maxX = qMax(maxX, point.x());
        minY = qMin(minY, point.y());
        maxY = qMax(maxY, point.y());
    }
    return QRectF(QPointF(minX, minY), QPointF(maxX, maxY)).normalized();
}

QVector<Shape> groupContoursIntoShapes(const QVector<Contour>& contours,
                                       bool outerCcw)
{
    QVector<int> outers;
    QVector<int> holes;
    for (int i = 0; i < contours.size(); ++i) {
        ((contours.at(i).area > 0.0) == outerCcw ? outers : holes).push_back(i);
    }

    std::sort(outers.begin(), outers.end(), [&](int left, int right) {
        return std::abs(contours.at(left).area) > std::abs(contours.at(right).area);
    });

    QVector<Shape> shapes;
    shapes.reserve(outers.size());
    for (int outer : outers) {
        shapes.push_back({outer, {}});
    }

    for (int hole : holes) {
        const QVector2D probe = centroid(contours.at(hole).points);
        int bestShape = -1;
        double bestArea = std::numeric_limits<double>::max();
        for (int i = 0; i < shapes.size(); ++i) {
            const int outer = shapes.at(i).outerIndex;
            const double area = std::abs(contours.at(outer).area);
            if (area < bestArea &&
                boundsForRing(contours.at(outer).points).contains(QPointF(probe.x(), probe.y())) &&
                containsPoint(probe, contours.at(outer).points)) {
                bestArea = area;
                bestShape = i;
            }
        }
        if (bestShape >= 0) {
            shapes[bestShape].holeIndices.push_back(hole);
        }
    }

    std::sort(shapes.begin(), shapes.end(), [&](const Shape& left, const Shape& right) {
        return contours.at(left.outerIndex).sourceOrder < contours.at(right.outerIndex).sourceOrder;
    });
    return shapes;
}

bool finiteVertex(const QVector3D& point)
{
    return std::isfinite(point.x()) && std::isfinite(point.y()) && std::isfinite(point.z());
}

TitleMeshVertex makeVertex(const QVector3D& position,
                           const QVector3D& normal,
                           const QVector2D& uv = QVector2D(),
                           float faceRole = 0.0f)
{
    return {position, normal, uv, QVector3D(), QVector3D(), faceRole};
}

quint64 edgeKey(uint32_t first, uint32_t second)
{
    const uint32_t low = qMin(first, second);
    const uint32_t high = qMax(first, second);
    return (static_cast<quint64>(low) << 32) | static_cast<quint64>(high);
}

void appendTriangle(QVector<TitleMeshVertex>* vertices,
                    TitleMeshVertex a,
                    TitleMeshVertex b,
                    TitleMeshVertex c,
                    const QVector3D& expectedNormal,
                    const QVector3D& edgeMask = QVector3D(1.0f, 1.0f, 1.0f))
{
    if (!finiteVertex(a.position) || !finiteVertex(b.position) || !finiteVertex(c.position)) {
        return;
    }
    const QVector3D cross = QVector3D::crossProduct(b.position - a.position,
                                                    c.position - a.position);
    if (cross.lengthSquared() < 1e-10f) {
        return;
    }
    QVector3D orderedEdgeMask = edgeMask;
    if (QVector3D::dotProduct(cross, expectedNormal) < 0.0f) {
        std::swap(b, c);
        orderedEdgeMask = QVector3D(edgeMask.x(), edgeMask.z(), edgeMask.y());
    }
    a.barycentric = {1.0f, 0.0f, 0.0f};
    b.barycentric = {0.0f, 1.0f, 0.0f};
    c.barycentric = {0.0f, 0.0f, 1.0f};
    a.edgeMask = orderedEdgeMask;
    b.edgeMask = orderedEdgeMask;
    c.edgeMask = orderedEdgeMask;
    vertices->append(a);
    vertices->append(b);
    vertices->append(c);
}

void addQuad(QVector<TitleMeshVertex>* vertices,
             const QVector3D& a, const QVector3D& b, const QVector3D& c, const QVector3D& d,
             const QVector3D& normal)
{
    appendTriangle(vertices, makeVertex(a, normal, {0.0f, 0.0f}),
                   makeVertex(b, normal, {1.0f, 0.0f}),
                   makeVertex(c, normal, {1.0f, 1.0f}),
                   normal,
                   {0.0f, 0.0f, 1.0f});
    appendTriangle(vertices, makeVertex(a, normal, {0.0f, 0.0f}),
                   makeVertex(c, normal, {1.0f, 1.0f}),
                   makeVertex(d, normal, {0.0f, 1.0f}),
                   normal,
                   {1.0f, 0.0f, 0.0f});
}

QString resolveFont(const QString& family, bool bold)
{
    static QMutex mutex;
    static QHash<QString, QString> cache;
    const QString normalizedFamily =
        family.trimmed().isEmpty() ? QStringLiteral("DejaVu Sans") : family.trimmed();
    const QString key = normalizedFamily + QLatin1Char('|') +
        (bold ? QLatin1String("bold") : QLatin1String("regular"));
    {
        QMutexLocker locker(&mutex);
        const auto it = cache.constFind(key);
        if (it != cache.constEnd()) {
            return it.value();
        }
    }
    FcPattern* pattern = FcPatternCreate();
    if (!pattern) return {};
    const QByteArray name = normalizedFamily.toUtf8();
    FcPatternAddString(pattern, FC_FAMILY, reinterpret_cast<const FcChar8*>(name.constData()));
    FcPatternAddInteger(pattern, FC_WEIGHT, bold ? FC_WEIGHT_BOLD : FC_WEIGHT_REGULAR);
    FcConfigSubstitute(nullptr, pattern, FcMatchPattern);
    FcDefaultSubstitute(pattern);
    FcResult result = FcResultNoMatch;
    FcPattern* match = FcFontMatch(nullptr, pattern, &result);
    FcPatternDestroy(pattern);
    if (!match) return {};
    FcChar8* file = nullptr;
    const QString path = FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch
        ? QString::fromUtf8(reinterpret_cast<const char*>(file)) : QString();
    FcPatternDestroy(match);
    {
        QMutexLocker locker(&mutex);
        cache.insert(key, path);
    }
    return path;
}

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
    const QByteArray loaded =
        file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
    {
        QMutexLocker locker(&mutex);
        const auto existing = cache.constFind(path);
        if (existing != cache.constEnd()) {
            return existing.value();
        }
        cache.insert(path, loaded);
    }
    return loaded;
}

} // namespace

QVector<TitleMeshVertex> buildExtrudedTitleMesh(const QString& text,
                                                const TitleMeshExtrusionOptions& options,
                                                QString* errorMessage)
{
    QVector<TitleMeshVertex> vertices;
    FT_Library library = nullptr;
    FT_Face face = nullptr;
    const QString fontPath = resolveFont(options.fontFamily, options.bold);
    const QByteArray fontData = cachedFontData(fontPath);
    if (text.trimmed().isEmpty() || fontPath.isEmpty() || fontData.isEmpty() ||
        FT_Init_FreeType(&library) != 0 ||
        FT_New_Memory_Face(library,
                           reinterpret_cast<const FT_Byte*>(fontData.constData()),
                           static_cast<FT_Long>(fontData.size()),
                           0,
                           &face) != 0) {
        if (errorMessage) *errorMessage = QStringLiteral("title_mesh_font_load_failed");
        if (library) FT_Done_FreeType(library);
        return vertices;
    }
    FT_Set_Pixel_Sizes(face, 0, qMax(8, options.pixelHeight));
    OutlineState state;
    state.flatness = qBound<qreal>(0.20, 96.0 / qMax(8, options.pixelHeight), 0.60);
    FT_Outline_Funcs callbacks{moveTo, lineTo, conicTo, cubicTo, 0, 0};
    FT_UInt previous = 0;
    for (uint codepoint : text.toUcs4()) {
        if (codepoint == '\n') {
            state.pen.setX(0.0f);
            state.pen.setY(state.pen.y() - static_cast<float>(face->size->metrics.height) / 64.0f);
            previous = 0;
            continue;
        }
        const FT_UInt glyph = FT_Get_Char_Index(face, codepoint);
        if (FT_HAS_KERNING(face) && previous && glyph) {
            FT_Vector kerning{};
            if (FT_Get_Kerning(face, previous, glyph, FT_KERNING_DEFAULT, &kerning) == 0)
                state.pen.setX(state.pen.x() + kerning.x / 64.0f);
        }
        if (FT_Load_Glyph(face, glyph, FT_LOAD_NO_BITMAP) == 0 && face->glyph->format == FT_GLYPH_FORMAT_OUTLINE) {
            FT_Outline_Decompose(&face->glyph->outline, &callbacks, &state);
            finishContour(&state);
        }
        state.pen.setX(state.pen.x() + face->glyph->advance.x / 64.0f);
        previous = glyph;
    }
    FT_Done_Face(face);
    FT_Done_FreeType(library);
    if (state.contours.isEmpty()) {
        if (errorMessage) *errorMessage = QStringLiteral("title_mesh_empty_outline");
        return vertices;
    }
    const qreal width = qMax<qreal>(1e-3, state.maximum.x() - state.minimum.x());
    const qreal height = qMax<qreal>(1e-3, state.maximum.y() - state.minimum.y());
    const qreal scale = 1.0 / height;
    for (Contour& contour : state.contours) {
        for (QVector2D& point : contour.points) {
            point = QVector2D(static_cast<float>((point.x() - state.minimum.x()) * scale - width * scale * 0.5),
                              static_cast<float>(0.5 - (point.y() - state.minimum.y()) * scale));
        }
        contour.area = signedArea(contour.points);
    }
    int seed = 0;
    for (int i = 1; i < state.contours.size(); ++i)
        if (std::abs(state.contours.at(i).area) > std::abs(state.contours.at(seed).area)) seed = i;
    const bool outerCcw = state.contours.at(seed).area > 0.0;
    const QVector<Shape> shapes = groupContoursIntoShapes(state.contours, outerCcw);
    const qreal halfDepth = qMax<qreal>(0.0, options.depth) * 0.5;
    const qreal bevelInset = qMin<qreal>(0.03, qMax<qreal>(0.0, options.depth * 0.22 * qBound<qreal>(0.0, options.bevelScale, 2.0)));
    const qreal bevelZ = qMin<qreal>(halfDepth * .85, qMax<qreal>(0.001, bevelInset * .75));
    const float frontZ = static_cast<float>(halfDepth);
    const float backZ = -frontZ;
    const float frontBevelZ = static_cast<float>(halfDepth - bevelZ);
    const float backBevelZ = static_cast<float>(-halfDepth + bevelZ);
    for (const Shape& shape : shapes) {
        std::vector<std::vector<Point>> polygon;
        QVector<QVector2D> flat;
        auto addRing = [&](Ring ring, bool ccw) {
            if ((signedArea(ring) > 0.0) != ccw) std::reverse(ring.begin(), ring.end());
            std::vector<Point> points; points.reserve(ring.size());
            for (const QVector2D& point : ring) { points.push_back({point.x(), point.y()}); flat.push_back(point); }
            polygon.push_back(std::move(points));
        };
        addRing(state.contours.at(shape.outerIndex).points, true);
        for (int holeIndex : shape.holeIndices) {
            addRing(state.contours.at(holeIndex).points, false);
        }
        const std::vector<uint32_t> indices = mapbox::earcut<uint32_t>(polygon);
        QHash<quint64, int> edgeUseCounts;
        for (size_t i = 0; i + 2 < indices.size(); i += 3) {
            ++edgeUseCounts[edgeKey(indices[i], indices[i + 1])];
            ++edgeUseCounts[edgeKey(indices[i + 1], indices[i + 2])];
            ++edgeUseCounts[edgeKey(indices[i + 2], indices[i])];
        }
        for (size_t i = 0; i + 2 < indices.size(); i += 3) {
            const uint32_t ia = indices[i];
            const uint32_t ib = indices[i + 1];
            const uint32_t ic = indices[i + 2];
            const QVector3D edgeMask(
                edgeUseCounts.value(edgeKey(ib, ic)) == 1 ? 1.0f : 0.0f,
                edgeUseCounts.value(edgeKey(ic, ia)) == 1 ? 1.0f : 0.0f,
                edgeUseCounts.value(edgeKey(ia, ib)) == 1 ? 1.0f : 0.0f);
            const QVector2D a = flat.at(indices[i]), b = flat.at(indices[i + 1]), c = flat.at(indices[i + 2]);
            appendTriangle(&vertices,
                           makeVertex({a.x(), a.y(), frontZ}, {0, 0, 1}, {0, 0}, 1.0f),
                           makeVertex({b.x(), b.y(), frontZ}, {0, 0, 1}, {1, 0}, 1.0f),
                           makeVertex({c.x(), c.y(), frontZ}, {0, 0, 1}, {0, 1}, 1.0f),
                           {0, 0, 1},
                           edgeMask);
            appendTriangle(&vertices,
                           makeVertex({c.x(), c.y(), backZ}, {0, 0, -1}, {0, 0}, -1.0f),
                           makeVertex({b.x(), b.y(), backZ}, {0, 0, -1}, {1, 0}, -1.0f),
                           makeVertex({a.x(), a.y(), backZ}, {0, 0, -1}, {0, 1}, -1.0f),
                           {0, 0, -1},
                           {edgeMask.z(), edgeMask.y(), edgeMask.x()});
        }
    }
    for (const Contour& contour : state.contours) {
        const bool ccw = contour.area > 0.0;
        Ring inset; inset.reserve(contour.points.size());
        for (int i = 0; i < contour.points.size(); ++i) {
            const QVector2D before = contour.points.at((i + contour.points.size() - 1) % contour.points.size());
            const QVector2D current = contour.points.at(i);
            const QVector2D after = contour.points.at((i + 1) % contour.points.size());
            QVector2D e0 = current - before, e1 = after - current;
            if (e0.lengthSquared() < 1e-8f || e1.lengthSquared() < 1e-8f) { inset.push_back(current); continue; }
            e0.normalize(); e1.normalize();
            QVector2D n0(e0.y(), -e0.x()), n1(e1.y(), -e1.x());
            if (!ccw) { n0 = -n0; n1 = -n1; }
            QVector2D normal = n0 + n1;
            if (normal.lengthSquared() < 1e-8f) normal = n1;
            normal.normalize();
            const qreal miter = 1.0 / qBound<qreal>(.35, QVector2D::dotProduct(normal, n1), 1.0);
            inset.push_back(current + normal * qMin(bevelInset * miter, qMin(e0.length(), e1.length()) * .45f));
        }
        for (int i = 0; i < contour.points.size(); ++i) {
            const QVector2D a = contour.points.at(i), b = contour.points.at((i + 1) % contour.points.size());
            const QVector2D ai = inset.at(i), bi = inset.at((i + 1) % inset.size());
            QVector3D normal(b.y() - a.y(), -(b.x() - a.x()), 0); normal.normalize(); if (!ccw) normal = -normal;
            const QVector3D frontBevel(normal.x(), normal.y(), .70f);
            const QVector3D backBevel(normal.x(), normal.y(), -.70f);
            addQuad(&vertices, {a.x(),a.y(),frontZ}, {b.x(),b.y(),frontZ}, {bi.x(),bi.y(),frontBevelZ}, {ai.x(),ai.y(),frontBevelZ}, frontBevel.normalized());
            addQuad(&vertices, {ai.x(),ai.y(),backBevelZ}, {bi.x(),bi.y(),backBevelZ}, {bi.x(),bi.y(),frontBevelZ}, {ai.x(),ai.y(),frontBevelZ}, normal);
            addQuad(&vertices, {a.x(),a.y(),backZ}, {b.x(),b.y(),backZ}, {bi.x(),bi.y(),backBevelZ}, {ai.x(),ai.y(),backBevelZ}, backBevel.normalized());
        }
    }
    return vertices;
}
