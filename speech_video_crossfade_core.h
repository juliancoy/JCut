#pragma once
#include "editor_document_core.h"
#include <algorithm>
#include <cmath>

namespace jcut {
struct SpeechVideoCrossfade {
    bool active = false;
    std::int64_t secondaryFrame = 0;
    float opacity = 0;
};
// Matches playbackFrameCrossfadeAtTimelineFrame: an eased blend on both
// sides of a retained-range boundary, without removing output frames.
inline SpeechVideoCrossfade speechVideoCrossfade(
    double position, const std::vector<EditorExportRange>& ranges, int length)
{
    if (length <= 0) return {};
    const auto frame = std::max<std::int64_t>(0, std::floor(position));
    for (std::size_t i = 0; i + 1 < ranges.size(); ++i) {
        const auto& a = ranges[i]; const auto& b = ranges[i + 1];
        if (b.startFrame <= a.endFrame + 1) continue;
        const auto window = std::max<std::int64_t>(1, std::min<std::int64_t>(
            length, std::min(a.endFrame-a.startFrame+1, b.endFrame-b.startFrame+1)));
        const auto start = a.endFrame-window+1;
        const bool outgoing = frame >= start && frame <= a.endFrame;
        const bool incoming = frame >= b.startFrame && frame < b.startFrame+window;
        if (!outgoing && !incoming) continue;
        const auto ordinal = outgoing ? frame-start : window+frame-b.startFrame;
        const float t = window == 1 ? float(ordinal+1)/float(2*window+1)
                                    : std::clamp(float(ordinal)/float(2*window-1),0.f,1.f);
        const float eased = t*t*t*(t*(t*6.f-15.f)+10.f);
        return {true, outgoing ? b.startFrame : a.endFrame, outgoing ? eased : 1.f-eased};
    }
    return {};
}
}
