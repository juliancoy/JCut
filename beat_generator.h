#pragma once

#include <QJsonArray>
#include <QString>

#include <cstdint>

namespace jcut::beat {

QJsonArray rhythmCatalog(QString* errorOut = nullptr);

bool renderPresetToWav(const QString& presetId,
                       double bpm,
                       int bars,
                       double swing,
                       double timelineFps,
                       double startTimelineFrame,
                       double musicalOriginFrame,
                       int64_t durationTimelineFrames,
                       const QString& outputPath,
                       QString* errorOut = nullptr);

} // namespace jcut::beat
