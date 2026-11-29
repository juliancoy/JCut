#pragma once

void startWhiteBalanceJob(ShellState* state, const jcut::EditorDocumentCore& snapshot,
                          const jcut::EditorClip& clip, std::int64_t referenceLocalFrame)
{
    if (state->whiteBalanceFuture.valid() || clip.sourcePath.empty()) return;
    const std::string path = pathString(resolvedClipSourcePath(*state, clip));
    const auto policy = state->decoderPolicy;
    const auto generation = state->documentGeneration;
    auto progress = std::make_shared<WhiteBalanceJobProgress>();
    state->whiteBalanceProgress = progress;
    state->whiteBalanceClipId = clip.id;
    state->statusMessage = "Analyzing RGB histogram drift for white balance stabilization";
    state->whiteBalanceFuture = std::async(std::launch::async,
        [snapshot, clip, path, policy, generation, progress, referenceLocalFrame]() {
        WhiteBalanceJobResult result;
        result.clip = clip;
        result.sourcePath = path;
        result.sourceIdentity = jcut::white_balance::sourceIdentity(path);
        result.documentGeneration = generation;
        const int last = std::max(0, clip.durationFrames - 1);
        const int referenceLocal = static_cast<int>(std::clamp<std::int64_t>(referenceLocalFrame, 0, last));
        result.referenceSourceFrame = jcut::editorClipSourceFrame(snapshot, clip, clip.startFrame + referenceLocal);
        // Five samples per timeline second, capped at 3600 for long clips.
        const int step = std::max(6, (last + 3598) / 3599);
        std::vector<std::int64_t> frames;
        for (int local = 0; local <= last; local += step) {
            const auto source = jcut::editorClipSourceFrame(snapshot, clip, clip.startFrame + local);
            frames.push_back(source);
            result.sourceMapping.emplace_back(local, source);
        }
        frames.push_back(result.referenceSourceFrame);
        frames.push_back(jcut::editorClipSourceFrame(snapshot, clip, clip.startFrame + last));
        std::sort(frames.begin(), frames.end());
        frames.erase(std::unique(frames.begin(), frames.end()), frames.end());
        progress->total = static_cast<int>(frames.size());
        jcut::standalone_render::StandaloneMediaFrameDecoder decoder(path, policy);
        jcut::vulkan::GpuColorProcessor gpu;
        int hardwareSamples=0, softwareSamples=0;
        const auto getProbe = [&](std::int64_t frame, jcut::white_balance::Probe* probe) {
            probe->sourceFrame=frame;
            auto retained=decoder.retainFrame(static_cast<int>(std::min<std::int64_t>(frame,INT_MAX)),clip.ignoreHdr10PlusSceneInfo);
            if (retained.success && gpu.probe(*retained.frame,probe,&result.message)) { ++hardwareSamples; return true; }
            const auto decoded=decoder.decodeFrame(static_cast<int>(std::min<std::int64_t>(frame,INT_MAX)),{384,256},clip.ignoreHdr10PlusSceneInfo);
            if (!decoded.success) { result.message=decoded.message;return false; }
            if (!gpu.probe(decoded.image,probe,&result.message)) return false;
            ++softwareSamples;return true;
        };
        std::vector<jcut::white_balance::Probe> probes;
        for (auto frame : frames) {
            if (progress->cancel) { result.message = "White balance analysis canceled"; return result; }
            jcut::white_balance::Probe probe;
            if (!getProbe(frame,&probe)) { result.message="GPU white balance analysis failed: "+result.message;return result; }
            probes.push_back(probe);
            ++progress->done;
        }
        if (probes.size() < 2) { result.message = "White balance stabilization needs at least two video frames"; return result; }
        // Refine detected cuts to a single source frame. Corrections must not
        // ramp across a cut just because analysis uses a sparse sample grid.
        std::vector<jcut::white_balance::Probe> boundaries;
        for (std::size_t i = 1; i < probes.size(); ++i) {
            if (!jcut::white_balance::compare(probes[i - 1], probes[i]).cut) continue;
            auto left = probes[i - 1], right = probes[i];
            while (right.sourceFrame - left.sourceFrame > 1) {
                if (progress->cancel) { result.message = "White balance analysis canceled"; return result; }
                const auto frame = (left.sourceFrame + right.sourceFrame) / 2;
                jcut::white_balance::Probe middle;
                if (!getProbe(frame,&middle)) return result;
                if (jcut::white_balance::compare(left, middle).cut) right = std::move(middle);
                else left = std::move(middle);
            }
            boundaries.push_back(std::move(left)); boundaries.push_back(std::move(right));
        }
        probes.insert(probes.end(), boundaries.begin(), boundaries.end());
        std::sort(probes.begin(), probes.end(), [](const auto& a, const auto& b) { return a.sourceFrame < b.sourceFrame; });
        probes.erase(std::unique(probes.begin(), probes.end(), [](const auto& a, const auto& b) { return a.sourceFrame == b.sourceFrame; }), probes.end());
        const auto reference = std::find_if(probes.begin(), probes.end(), [&](const auto& p) { return p.sourceFrame == result.referenceSourceFrame; });
        if (reference == probes.end() || jcut::white_balance::compare(*reference, *reference).confidence < .33) {
            result.message = "Reference frame is too dark, clipped, or transparent; choose another frame";
            return result;
        }
        result.samples = jcut::white_balance::analyze(probes, result.referenceSourceFrame);
        const auto reliable = std::count_if(result.samples.begin(), result.samples.end(), [](const auto& s) { return s.confidence >= .33; });
        if (reliable < 2) { result.samples.clear(); result.message = "No reliable matching histogram regions; choose a clearer reference frame"; }
        else result.message = "White balance analyzed: " + std::to_string(result.samples.size()) +
            " samples, " + std::to_string(reliable) + " reliable. Low-confidence samples hold the correction.";
        result.analysisBackend = softwareSamples ? "Vulkan histograms; software frame upload fallback" : "CUDA to Vulkan; statistics-only readback";
        result.message += " " + result.analysisBackend + ".";
        return result;
    });
}

void pollWhiteBalanceJob(ShellState* state)
{
    if (!state->whiteBalanceFuture.valid() ||
        state->whiteBalanceFuture.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) return;
    WhiteBalanceJobResult result;
    try { result = state->whiteBalanceFuture.get(); }
    catch (const std::exception& error) { state->statusMessage = std::string("White balance analysis failed: ") + error.what(); return; }
    if (state->whiteBalanceProgress->cancel) { state->statusMessage = "White balance analysis canceled"; return; }
    if (result.documentGeneration != state->documentGeneration) return;
    if (result.samples.empty()) { state->statusMessage = result.message; return; }
    const auto snapshot = runtimeSnapshot(state);
    const auto clip = std::find_if(snapshot.clips.begin(), snapshot.clips.end(), [&](const auto& c) { return c.id == result.clip.id; });
    if (clip == snapshot.clips.end() || clip->sourcePath != result.clip.sourcePath ||
        clip->persistentId != result.clip.persistentId || clip->sourceInFrame != result.clip.sourceInFrame ||
        clip->durationFrames != result.clip.durationFrames || clip->playbackRate != result.clip.playbackRate ||
        clip->ignoreHdr10PlusSceneInfo != result.clip.ignoreHdr10PlusSceneInfo) {
        state->statusMessage = "White balance analysis discarded because the clip changed"; return;
    }
    for (const auto& [local, source] : result.sourceMapping) {
        if (jcut::editorClipSourceFrame(snapshot, *clip, clip->startFrame + local) != source) {
            state->statusMessage = "White balance analysis discarded because source timing changed";
            return;
        }
    }
    auto effect = clip->whiteBalanceStabilization;
    effect.referenceSourceFrame = result.referenceSourceFrame;
    effect.analyzedSourcePath = clip->sourcePath;
    effect.analyzedIgnoreHdr10Plus = clip->ignoreHdr10PlusSceneInfo;
    effect.samples = std::move(result.samples);
    std::string sidecarError;
    if (!jcut::white_balance::saveSidecar(result.sourcePath,result.sourceIdentity,effect,result.analysisBackend,&sidecarError)) {
        state->statusMessage="White balance analysis not applied: could not save sidecar: "+sidecarError;return;
    }
    result.message += " Saved " + jcut::white_balance::sidecarPath(result.sourcePath);
    if (applyCommand(state, jcut::SetClipWhiteBalanceStabilizationCommand{clip->id, std::move(effect)}).applied)
        state->statusMessage = result.message;
}

void drawWhiteBalanceEffect(ShellState* state, const jcut::EditorDocumentCore& snapshot,
                            const jcut::EditorClip* clip, std::int64_t localFrame)
{
    if (!ImGui::CollapsingHeader("White Balance Stabilization", ImGuiTreeNodeFlags_DefaultOpen)) return;
    const bool capable = clip && clip->mediaKind == "video" && !clip->locked;
    ImGui::BeginDisabled(!capable);
    auto effect = clip ? clip->whiteBalanceStabilization : jcut::WhiteBalanceStabilization{};
    const bool running = state->whiteBalanceFuture.valid();
    if (ImGui::Checkbox("Enabled##WhiteBalance", &effect.enabled) && clip) {
        bool cached = false;
        if (effect.enabled) {
            const auto first=jcut::editorClipSourceFrame(snapshot,*clip,clip->startFrame);
            const auto last=jcut::editorClipSourceFrame(snapshot,*clip,clip->startFrame+std::max(0,clip->durationFrames-1));
            cached=jcut::white_balance::loadSidecar(pathString(resolvedClipSourcePath(*state,*clip)),clip->ignoreHdr10PlusSceneInfo,
                std::min(first,last),std::max(first,last),&effect,nullptr);
            if (cached) effect.analyzedSourcePath=clip->sourcePath;
            else effect.samples.clear();
        }
        if (applyCommand(state, jcut::SetClipWhiteBalanceStabilizationCommand{clip->id, effect}).applied) {
            if(cached)state->statusMessage="Loaded white balance analysis from video sidecar";
            else if(effect.enabled && effect.samples.empty() && !running)startWhiteBalanceJob(state,snapshot,*clip,localFrame);
        }
    }
    float strength = static_cast<float>(effect.strength);
    if (ImGui::SliderFloat("Strength##WhiteBalance", &strength, 0.0f, 1.0f, "%.2f") && clip) {
        beginRuntimeHistoryTransactionForLastItem(state);
        effect.strength = strength;
        applyCommand(state, jcut::SetClipWhiteBalanceStabilizationCommand{clip->id, effect});
    }
    ImGui::TextDisabled("GPU histogram analysis | Results cached beside the source video");
    ImGui::TextWrapped("Matches regional RGB histograms to a reference frame. Applies before grading; other shots use their own reference.");
    ImGui::BeginDisabled(running);
    if (ImGui::Button("Analyze using playhead") && clip) startWhiteBalanceJob(state, snapshot, *clip, localFrame);
    ImGui::EndDisabled();
    if (running && state->whiteBalanceClipId == (clip ? clip->id : 0)) {
        const int total = state->whiteBalanceProgress->total.load();
        const int done = state->whiteBalanceProgress->done.load();
        ImGui::ProgressBar(total ? static_cast<float>(done) / total : 0.0f);
        if (ImGui::Button("Cancel analysis")) state->whiteBalanceProgress->cancel = true;
    } else if (!effect.samples.empty()) {
        ImGui::Text("%zu samples | Reference source frame %lld", effect.samples.size(),
                    static_cast<long long>(effect.referenceSourceFrame));
        if (clip && (effect.analyzedSourcePath != clip->sourcePath ||
            effect.analyzedIgnoreHdr10Plus != clip->ignoreHdr10PlusSceneInfo))
            ImGui::TextWrapped("Source color settings changed. Analyze again to resume stabilization.");
    } else ImGui::TextDisabled("Choose a good frame, then enable or analyze.");
    ImGui::EndDisabled();
    ImGui::Separator();
}
