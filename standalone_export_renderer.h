#pragma once

#include "decoder_policy_core.h"
#include "editor_document_core.h"
#include "render_contract_types.h"

#include <functional>
#include <cstdint>
#include <string>

namespace jcut::standalone_render {

struct ExportRenderRequest {
    EditorDocumentCore document;
    std::string rootDirectory;
    std::int64_t imageSequenceFrameNumberOffset = 0;
    std::int64_t outputFrameLimit = 0;
    DecoderPolicySettingsCore decoderPolicy;
    // Strict mode rejects unsupported scenes/devices instead of silently
    // preparing full-resolution video on the CPU. forceCpu is for parity QA.
    bool requireGpu = false;
    bool forceCpu = false;
};

using ExportProgressCallback = std::function<bool(const render::RenderProgressCore&)>;

render::RenderResultCore exportTimelineToFile(const ExportRenderRequest& request,
                                              const ExportProgressCallback& progressCallback = {});

} // namespace jcut::standalone_render
