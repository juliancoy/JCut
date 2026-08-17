#pragma once

#include <QJsonArray>
#include <QString>

namespace jcut::beat {

QJsonArray rhythmCatalog(QString* errorOut = nullptr);

bool renderPresetToWav(const QString& presetId,
                       double bpm,
                       int bars,
                       double swing,
                       double timelineFps,
                       double startTimelineFrame,
                       double musicalOriginFrame,
                       const QString& outputPath,
                       QString* errorOut = nullptr);

} // namespace jcut::beat
