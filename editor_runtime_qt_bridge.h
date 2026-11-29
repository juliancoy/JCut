#pragma once

#include <QString>
#include <QVector>

struct TimelineClip;
struct TimelineTrack;

namespace jcut {

struct EditorDocumentCore;

EditorDocumentCore buildEditorDocumentCore(const QString& projectName,
                                           const QVector<TimelineClip>& clips,
                                           const QVector<TimelineTrack>& tracks);

} // namespace jcut
