#pragma once

#include <QVector3D>
#include <QString>

#include <cmath>

namespace jcut::warp3d {

inline QString normalizedSurfaceMode(const QString& mode)
{
    const QString value = mode.trimmed().toLower();
    if (value == QStringLiteral("cylinder_x") ||
        value == QStringLiteral("cylinder_y") ||
        value == QStringLiteral("twist") ||
        value == QStringLiteral("bend")) {
        return value;
    }
    return QStringLiteral("flat");
}

struct SurfaceWarp {
    QString mode = QStringLiteral("flat");
    qreal amount = 0.0;
    qreal radius = 1.0;
    qreal phaseDegrees = 0.0;
    int segments = 32;
};

inline bool isActive(const SurfaceWarp& warp)
{
    return normalizedSurfaceMode(warp.mode) != QStringLiteral("flat") &&
           std::abs(warp.amount) > 0.0001;
}

inline QVector3D applySurfaceWarp(const QVector3D& point, const SurfaceWarp& warp)
{
    const QString mode = normalizedSurfaceMode(warp.mode);
    if (mode == QStringLiteral("flat") || std::abs(warp.amount) <= 0.0001) {
        return point;
    }

    const qreal radius = std::max<qreal>(0.05, std::abs(warp.radius));
    const qreal phase = warp.phaseDegrees * M_PI / 180.0;
    const qreal amount = warp.amount;

    if (mode == QStringLiteral("cylinder_y")) {
        const qreal theta = (point.x() / radius) * amount + phase;
        const qreal localRadius = radius + point.z();
        return QVector3D(static_cast<float>(std::sin(theta) * localRadius),
                         point.y(),
                         static_cast<float>(std::cos(theta) * localRadius - radius));
    }
    if (mode == QStringLiteral("cylinder_x")) {
        const qreal theta = (point.y() / radius) * amount + phase;
        const qreal localRadius = radius + point.z();
        return QVector3D(point.x(),
                         static_cast<float>(std::sin(theta) * localRadius),
                         static_cast<float>(std::cos(theta) * localRadius - radius));
    }
    if (mode == QStringLiteral("twist")) {
        const qreal theta = (point.x() / radius) * amount + phase;
        const qreal c = std::cos(theta);
        const qreal s = std::sin(theta);
        return QVector3D(point.x(),
                         static_cast<float>((point.y() * c) - (point.z() * s)),
                         static_cast<float>((point.y() * s) + (point.z() * c)));
    }
    if (mode == QStringLiteral("bend")) {
        const qreal normalizedX = point.x() / radius;
        return QVector3D(point.x(),
                         point.y(),
                         static_cast<float>(point.z() + amount * normalizedX * normalizedX * radius));
    }
    return point;
}

} // namespace jcut::warp3d
