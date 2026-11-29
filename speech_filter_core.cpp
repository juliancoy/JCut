#include "speech_filter_core.h"
#include "editor_timeline_mapping_core.h"
#include "transcript_cut_session_core.h"
#include <algorithm>
#include <filesystem>

namespace jcut {
namespace {
std::vector<EditorExportRange> mergeRanges(std::vector<EditorExportRange> ranges)
{
    std::sort(ranges.begin(), ranges.end(), [](const auto& a, const auto& b) {
        return a.startFrame < b.startFrame;
    });
    std::vector<EditorExportRange> result;
    for (const auto& range : ranges) {
        if (range.endFrame < range.startFrame) continue;
        if (result.empty() || range.startFrame > result.back().endFrame + 1)
            result.push_back(range);
        else result.back().endFrame = std::max(result.back().endFrame, range.endFrame);
    }
    return result;
}
bool contains(const std::vector<EditorExportRange>& ranges, std::int64_t frame)
{
    const auto it = std::lower_bound(ranges.begin(), ranges.end(), frame,
        [](const auto& range, auto value) { return range.endFrame < value; });
    return it != ranges.end() && it->startFrame <= frame;
}
}
std::string speechFilterInputSignature(const EditorDocumentCore& document)
{
    nlohmann::json signature = {document.speechFilterEnabled,
        document.exportRequest.transcriptPrependMs, document.exportRequest.transcriptPostpendMs,
        document.exportRequest.transcriptOffsetMs};
    for (const auto& c : document.clips) signature.push_back({c.id, c.persistentId,
        c.trackId, c.sourcePath, c.audioSourcePath, c.audioSourceMode, c.audioSourceStatus,
        c.audioStreamIndex, c.audioEnabled, c.audioSolo, c.hasAudio, c.audioPresenceKnown,
        c.startFrame, c.durationFrames, c.sourceInFrame, c.sourceDurationFrames,
        c.sourceInSubframeSamples, c.sourceFps, c.playbackRate, c.transcriptActiveCutPath});
    for (const auto& t : document.tracks) signature.push_back({t.id, t.audioEnabled, t.audioMuted, t.audioSolo});
    for (const auto& r : document.exportRanges) signature.push_back({r.startFrame, r.endFrame});
    for (const auto& m : document.renderSyncMarkers) signature.push_back({m.clipId, m.frame, m.skipFrame, m.count});
    for (const auto& h : document.transcriptHistoryDocuments) signature.push_back({h.path, h.jsonPayload});
    return signature.dump();
}
void resolveSpeechFilter(EditorDocumentCore& document, const std::string& rootDirectory)
{
    document.speechFilterRanges.clear();
    document.exportRequest.speechFilterApplied = false;
    document.speechFilterStatus = "Speech filter off";
    if (!document.speechFilterEnabled) return;
    const auto base = mergeRanges(document.exportRanges);
    const bool solo = std::any_of(document.clips.begin(), document.clips.end(),
        [](const auto& c) { return c.hasAudio && c.audioEnabled && c.audioSolo; }) ||
        std::any_of(document.tracks.begin(), document.tracks.end(),
        [](const auto& t) { return t.audioSolo; });
    int usable = 0;
    for (const auto& clip : document.clips) {
        const auto track = std::find_if(document.tracks.begin(), document.tracks.end(),
            [&](const auto& t) { return t.id == clip.trackId; });
        if (!clip.audioEnabled || clip.durationFrames <= 0 ||
            (clip.audioPresenceKnown && !clip.hasAudio) ||
            (track != document.tracks.end() && (!track->audioEnabled || track->audioMuted)) ||
            (solo && !clip.audioSolo && (track == document.tracks.end() || !track->audioSolo))) continue;
        TranscriptSourceSpec source{clip.sourcePath, clip.audioSourcePath,
            clip.audioSourceMode, clip.audioSourceStatus, clip.audioStreamIndex, rootDirectory};
        if (source.audioSourceMode == "sidecar" && !source.audioSourcePath.empty() &&
            source.audioSourceStatus != "ok") {
            auto audioPath = std::filesystem::path(source.audioSourcePath);
            if (audioPath.is_relative()) audioPath = std::filesystem::path(rootDirectory) / audioPath;
            std::error_code error;
            if (std::filesystem::is_regular_file(audioPath, error)) source.audioSourceStatus = "ok";
        }
        TranscriptCutSessionOptions options;
        options.ensureEditable = false;
        options.requestedActivePath = clip.transcriptActiveCutPath;
        options.timing = {30.0, document.exportRequest.transcriptPrependMs,
            document.exportRequest.transcriptPostpendMs, document.exportRequest.transcriptOffsetMs};
        auto session = loadTranscriptCutSession(source, options);
        auto active = session.activeDocument;
        for (const auto& history : document.transcriptHistoryDocuments) {
            if (std::filesystem::path(history.path).lexically_normal() ==
                std::filesystem::path(session.activePath).lexically_normal()) {
                active = TranscriptDocumentCore::fromJsonBytes(history.jsonPayload);
                break;
            }
        }
        if (!active) continue;
        ++usable;
        TranscriptRowBuildOptions rowOptions;
        rowOptions.timing = options.timing;
        rowOptions.adjustOverlaps = false;
        rowOptions.insertGaps = false;
        std::vector<EditorExportRange> words;
        for (const auto& row : active->rows(rowOptions)) {
            if (row.eligibleForFollow()) words.push_back({row.sourceStartFrame, row.sourceEndFrame});
        }
        words = mergeRanges(std::move(words));
        for (std::int64_t frame = std::max(0, clip.startFrame);
             frame < static_cast<std::int64_t>(clip.startFrame) + clip.durationFrames; ++frame) {
            if ((!base.empty() && !contains(base, frame)) ||
                !contains(words, editorClipTranscriptFrame(document, clip, frame))) continue;
            auto& ranges = document.speechFilterRanges;
            if (ranges.empty() || frame != ranges.back().endFrame + 1)
                ranges.push_back({frame, frame});
            else ranges.back().endFrame = frame;
        }
    }
    document.speechFilterRanges = mergeRanges(std::move(document.speechFilterRanges));
    document.exportRequest.speechFilterApplied = !document.speechFilterRanges.empty();
    document.speechFilterStatus = usable == 0
        ? "No usable transcript on audible clips. Transcribe a clip or turn off Speech Filter."
        : document.speechFilterRanges.empty()
            ? "No speech in the selected export ranges. Check skipped words and timing."
            : std::to_string(document.speechFilterRanges.size()) + " speech ranges · playback and export";
}
} // namespace jcut
