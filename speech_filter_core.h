#pragma once
#include "editor_document_core.h"
namespace jcut {
std::string speechFilterInputSignature(const EditorDocumentCore& document);
void resolveSpeechFilter(EditorDocumentCore& document, const std::string& rootDirectory);
inline const std::vector<EditorExportRange>& effectivePlaybackRanges(const EditorDocumentCore& document)
{
    return document.speechFilterEnabled ? document.speechFilterRanges : document.exportRanges;
}
} // namespace jcut
