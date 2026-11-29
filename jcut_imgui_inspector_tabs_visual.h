// Independent presentation effect; face artifacts must exist before enabling.
void drawPeriodicSpeakerZoomEffect(ShellState* state, const jcut::EditorDocumentCore& snapshot,
                                  const jcut::EditorClip* clip)
{
    if (!ImGui::CollapsingHeader("Periodic Speaker Zoom", ImGuiTreeNodeFlags_DefaultOpen)) return;
    bool ready = false;
    if (clip && clip->mediaKind == "video") {
        ensureTranscriptInspectorCache(state, snapshot, *clip);
        auto& cache = state->transcriptCache;
        const auto identity = clip->persistentId.empty() ? std::to_string(clip->id) : clip->persistentId;
        const auto context = cache.session.activePath + "::" + identity;
        static auto nextCheck = std::chrono::steady_clock::time_point{};
        if (cache.faceArtifactContext != context || std::chrono::steady_clock::now() >= nextCheck) {
            cache.faceArtifactContext = context;
            cache.faceInspection = jcut::inspectFaceArtifacts(cache.session.activePath, identity);
            nextCheck = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        }
        ready = cache.faceInspection.ok();
    }
    auto effect = clip ? clip->periodicSpeakerZoom : jcut::PeriodicSpeakerZoom{};
    ImGui::BeginDisabled(!clip || clip->locked || (!ready && !effect.enabled));
    bool changed = ImGui::Checkbox("Enabled##PeriodicSpeakerZoom", &effect.enabled);
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!clip || clip->locked || !ready);
    auto slider = [&](const char* label, double& value, float lo, float hi, const char* format) {
        float v = static_cast<float>(value);
        if (ImGui::SliderFloat(label, &v, lo, hi, format)) {
            beginRuntimeHistoryTransactionForLastItem(state);
            value = v; changed = true;
        }
    };
    slider("Interval##SpeakerZoom", effect.intervalSeconds, 2, 120, "%.1f s");
    slider("Zoom##SpeakerZoom", effect.zoom, 1, 3, "%.2fx");
    slider("Transition##SpeakerZoom", effect.transitionSeconds, .1f,
           static_cast<float>(effect.intervalSeconds / 4), "%.2f s");
    slider("Hold##SpeakerZoom", effect.holdSeconds, 0,
           static_cast<float>(effect.intervalSeconds - 2 * effect.transitionSeconds), "%.1f s");
    ImGui::EndDisabled();
    if (changed && clip) applyCommand(state, jcut::SetClipPeriodicSpeakerZoomCommand{clip->id, effect});
    if (!ready) ImGui::TextWrapped("Run face detection first: Speakers > Generate Detection + Continuity. Zoom is unavailable until face tracks exist for this clip.");
    else ImGui::TextWrapped("Uses the speaking person's assigned face track. Wide, ease in, hold, ease out. Keeps the same speaker through each zoom; missing tracks stay wide. Requires an unrotated, non-mirrored source transform.");
    if (ImGui::Button("Open Speakers##PeriodicZoom")) state->activeInspectorTab = "Speakers";
    if (clip && clip->sourceTransformLocked) ImGui::TextWrapped("Unlock the source transform to show this effect.");
    ImGui::Separator();
}

#pragma once

void drawInspectorTab00(
    ShellState* shellState,
    const jcut::EditorDocumentCore& snapshot,
    const jcut::EditorClip* currentClip,
    const jcut::EditorTrack* currentTrack,
    std::int64_t currentClipLocalFrame,
    std::int64_t currentClipLastFrame,
    std::int64_t fadeEndFrame,
    const std::string& requestedInspectorTab,
    bool focusOutput,
    bool focusProjects)
{
        if (shellState->activeInspectorTab == "Grade") {
            ImGui::PushID("Grade");
            drawInspectorHeading("Grade", snapshot, currentClip);
            if (ImGui::CollapsingHeader("Source color", ImGuiTreeNodeFlags_DefaultOpen)) {
                static std::future<std::string> colorProbe;
                static std::string probingPath;
                static std::string displayedPath;
                static std::string description;
                const std::string sourcePath = currentClip && currentClip->mediaKind == "video"
                    ? pathString(resolvedClipMediaPathForProbe(*shellState, *currentClip)) : std::string();
                if (colorProbe.valid() && colorProbe.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                    description = colorProbe.get();
                    displayedPath = probingPath;
                }
                if (!sourcePath.empty() && sourcePath != displayedPath && !colorProbe.valid()) {
                    probingPath = sourcePath;
                    colorProbe = std::async(std::launch::async, [sourcePath] {
                        return jcut::color::probeSourceColor(sourcePath);
                    });
                }
                bool ignoreSceneInfo = currentClip && currentClip->ignoreHdr10PlusSceneInfo;
                ImGui::BeginDisabled(sourcePath.empty());
                if (ImGui::Checkbox("Ignore HDR10+ scene info", &ignoreSceneInfo) && currentClip) {
                    applyCommand(shellState, jcut::SetClipGradingCommand{
                        currentClip->id, currentClip->brightness, currentClip->contrast,
                        currentClip->saturation, currentClip->gradingPreviewEnabled, ignoreSceneInfo});
                }
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    ImGui::SetTooltip("Use static HDR metadata for tone mapping in preview and export. "
                                      "HDR-to-SDR conversion remains enabled.");
                }
                std::string colorDescription = description;
                if (ignoreSceneInfo) {
                    const auto sceneStatus = colorDescription.find("HDR10+: checked per frame");
                    if (sceneStatus != std::string::npos) {
                        colorDescription.replace(sceneStatus, std::strlen("HDR10+: checked per frame"),
                                                 "HDR10+: ignored (static tone mapping)");
                    }
                    const auto sampleStatus = colorDescription.find("HDR10+ sample:");
                    if (sampleStatus != std::string::npos) {
                        const auto lineEnd = colorDescription.find('\n', sampleStatus);
                        colorDescription.erase(sampleStatus, lineEnd == std::string::npos
                            ? std::string::npos : lineEnd - sampleStatus + 1);
                    }
                }
                ImGui::TextWrapped("%s", sourcePath.empty()
                    ? "Select a video clip to inspect its color metadata."
                    : sourcePath != displayedPath ? "Reading source color metadata..." : colorDescription.c_str());
            }

            float saturation = currentClip ? static_cast<float>(currentClip->saturation) : 1.0f;
            float brightness = currentClip ? static_cast<float>(currentClip->brightness) : 0.0f;
            float contrast = currentClip ? static_cast<float>(currentClip->contrast) : 1.0f;
            bool gradePreview = currentClip ? currentClip->gradingPreviewEnabled : false;
            ImGui::BeginDisabled(!currentClip);
            bool gradingChanged = false;
            gradingChanged |= ImGui::SliderFloat("Saturation", &saturation, -10.0f, 10.0f, "%.2f");
            beginRuntimeHistoryTransactionForLastItem(shellState);
            gradingChanged |= ImGui::SliderFloat("Brightness", &brightness, -10.0f, 10.0f, "%.2f");
            beginRuntimeHistoryTransactionForLastItem(shellState);
            gradingChanged |= ImGui::SliderFloat("Contrast", &contrast, -10.0f, 10.0f, "%.2f");
            beginRuntimeHistoryTransactionForLastItem(shellState);
            gradingChanged |= ImGui::Checkbox("Preview", &gradePreview);
            if (gradingChanged && currentClip) {
                applyCommand(shellState, jcut::SetClipGradingCommand{
                    currentClip->id, brightness, contrast, saturation, gradePreview});
            }
            const PreviewHistogram histogram = currentPreviewHistogram(shellState);
            const jcut::EditorGradingKeyframe gradingInitial = currentClip
                ? jcut::evaluateEditorClipGradingAtLocalFrame(
                      *currentClip, currentClipLocalFrame)
                : jcut::EditorGradingKeyframe{};
            // Share the draft with the numeric/keyframe editor below, so either
            // view edits exactly the same curve and applies it immediately.
            jcut::EditorGradingKeyframe emptyGrade;
            jcut::EditorGradingKeyframe& histogramGrade = currentClip
                ? ensureKeyframeDraft(shellState, currentClip->id,
                      jcut::EditorKeyframeChannel::Grading, gradingInitial)
                : emptyGrade;
            bool gradingKeyframeChanged = false;
            ImGui::PushID(currentClip ? currentClip->id : -1);
            if (ImGui::BeginTabBar("GradeChannels")) {
                for (const char* channel : {"Red", "Green", "Blue", "Brightness"}) {
                    if (ImGui::BeginTabItem(channel)) {
                        const std::array<float, PreviewHistogram::kBinCount>* values = &histogram.luma;
                        std::vector<jcut::EditorPoint>* points = &histogramGrade.curvePointsLuma;
                        double* shadows = nullptr;
                        double* midtones = nullptr;
                        double* highlights = nullptr;
                        if (std::strcmp(channel, "Red") == 0) {
                            values = &histogram.red;
                            points = &histogramGrade.curvePointsR;
                            shadows = &histogramGrade.shadowsR;
                            midtones = &histogramGrade.midtonesR;
                            highlights = &histogramGrade.highlightsR;
                        } else if (std::strcmp(channel, "Green") == 0) {
                            values = &histogram.green;
                            points = &histogramGrade.curvePointsG;
                            shadows = &histogramGrade.shadowsG;
                            midtones = &histogramGrade.midtonesG;
                            highlights = &histogramGrade.highlightsG;
                        } else if (std::strcmp(channel, "Blue") == 0) {
                            values = &histogram.blue;
                            points = &histogramGrade.curvePointsB;
                            shadows = &histogramGrade.shadowsB;
                            midtones = &histogramGrade.midtonesB;
                            highlights = &histogramGrade.highlightsB;
                        }
                        const bool locked = shadows && histogramGrade.curveThreePointLock;
                        const bool curveChanged = drawGradingCurveCanvas(
                            channel, points, locked, histogramGrade.curveSmoothingEnabled,
                            histogram.valid ? values : nullptr);
                        gradingKeyframeChanged |= curveChanged;
                        if (curveChanged && locked) {
                            const auto tones = jcut::editorToneValuesFromThreePointCurve(*points);
                            *shadows = tones.shadows;
                            *midtones = tones.midtones;
                            *highlights = tones.highlights;
                        }
                        if (!histogram.valid) {
                            ImGui::TextDisabled("Histogram unavailable");
                            if (ImGui::IsItemHovered() && !shellState->previewHistogramError.empty()) {
                                ImGui::SetTooltip("%s", shellState->previewHistogramError.c_str());
                            }
                        }
                        ImGui::EndTabItem();
                    }
                }
                ImGui::EndTabBar();
            }
            ImGui::TextDisabled("Grading updates live");
            ImGui::PopID();
            drawKeyframeDraftEditor<
                jcut::EditorGradingKeyframe,
                jcut::UpsertGradingKeyframeCommand>(
                    shellState,
                    currentClip,
                    jcut::EditorKeyframeChannel::Grading,
                    currentClipLastFrame,
                    "GradeKeyframeEditor",
                    gradingInitial,
                    [&gradingKeyframeChanged](jcut::EditorGradingKeyframe* draft) {
                        gradingKeyframeChanged |= ImGui::InputDouble(
                            "Brightness", &draft->brightness, 0.01, 0.1, "%.3f");
                        gradingKeyframeChanged |= ImGui::InputDouble(
                            "Contrast", &draft->contrast, 0.01, 0.1, "%.3f");
                        gradingKeyframeChanged |= ImGui::InputDouble(
                            "Saturation", &draft->saturation, 0.01, 0.1, "%.3f");
                        gradingKeyframeChanged |= ImGui::InputDouble(
                            "Grade Opacity", &draft->opacity, 0.01, 0.1, "%.3f");
                        if (ImGui::TreeNode("Lift / Gamma / Gain")) {
                            const auto editToneRgb = [](
                                const char* label,
                                double* red,
                                double* green,
                                double* blue) -> bool {
                                std::array<double, 3> values{
                                    *red, *green, *blue};
                                constexpr double minimum = -2.0;
                                constexpr double maximum = 2.0;
                                if (ImGui::SliderScalarN(
                                        label,
                                        ImGuiDataType_Double,
                                        values.data(),
                                        static_cast<int>(values.size()),
                                        &minimum,
                                        &maximum,
                                        "%.3f")) {
                                    *red = values[0];
                                    *green = values[1];
                                    *blue = values[2];
                                    return true;
                                }
                                return false;
                            };
                            bool toneValuesChanged = false;
                            toneValuesChanged |= editToneRgb(
                                "Lift RGB",
                                &draft->shadowsR,
                                &draft->shadowsG,
                                &draft->shadowsB);
                            toneValuesChanged |= editToneRgb(
                                "Gamma RGB",
                                &draft->midtonesR,
                                &draft->midtonesG,
                                &draft->midtonesB);
                            toneValuesChanged |= editToneRgb(
                                "Gain RGB",
                                &draft->highlightsR,
                                &draft->highlightsG,
                                &draft->highlightsB);
                            gradingKeyframeChanged |= toneValuesChanged;
                            if (toneValuesChanged && draft->curveThreePointLock) {
                                jcut::synchronizeEditorThreePointGradingCurves(draft);
                            }
                            ImGui::TreePop();
                        }
                        if (ImGui::Button("Normalize curves")) {
                            jcut::normalizeEditorGradingCurves(*draft);
                            gradingKeyframeChanged = true;
                        }
                        if (ImGui::IsItemHovered()) {
                            ImGui::SetTooltip(
                                "Fold Luma into RGB and simplify each channel to at most 12 points");
                        }
                        if (ImGui::Checkbox(
                                "Three-point lock", &draft->curveThreePointLock)) {
                            gradingKeyframeChanged = true;
                            if (draft->curveThreePointLock) {
                                jcut::synchronizeEditorThreePointGradingCurves(draft);
                            }
                        }
                        gradingKeyframeChanged |= ImGui::Checkbox(
                            "Curve smoothing", &draft->curveSmoothingEnabled);
                        if (ImGui::TreeNode("Curves")) {
                            const auto applyLockedTone = [](
                                const std::vector<jcut::EditorPoint>& curve,
                                double* shadows,
                                double* midtones,
                                double* highlights) {
                                const jcut::EditorToneValues tones =
                                    jcut::editorToneValuesFromThreePointCurve(curve);
                                *shadows = tones.shadows;
                                *midtones = tones.midtones;
                                *highlights = tones.highlights;
                            };
                            const bool redCurveChanged =
                                drawGradingCurvePointEditor(
                                    "Red",
                                    &draft->curvePointsR,
                                    draft->curveThreePointLock,
                                    draft->curveSmoothingEnabled);
                            const bool greenCurveChanged =
                                drawGradingCurvePointEditor(
                                    "Green",
                                    &draft->curvePointsG,
                                    draft->curveThreePointLock,
                                    draft->curveSmoothingEnabled);
                            const bool blueCurveChanged =
                                drawGradingCurvePointEditor(
                                    "Blue",
                                    &draft->curvePointsB,
                                    draft->curveThreePointLock,
                                    draft->curveSmoothingEnabled);
                            gradingKeyframeChanged |=
                                redCurveChanged || greenCurveChanged || blueCurveChanged;
                            if (draft->curveThreePointLock) {
                                if (redCurveChanged) {
                                    applyLockedTone(
                                        draft->curvePointsR,
                                        &draft->shadowsR,
                                        &draft->midtonesR,
                                        &draft->highlightsR);
                                }
                                if (greenCurveChanged) {
                                    applyLockedTone(
                                        draft->curvePointsG,
                                        &draft->shadowsG,
                                        &draft->midtonesG,
                                        &draft->highlightsG);
                                }
                                if (blueCurveChanged) {
                                    applyLockedTone(
                                        draft->curvePointsB,
                                        &draft->shadowsB,
                                        &draft->midtonesB,
                                        &draft->highlightsB);
                                }
                            }
                            gradingKeyframeChanged |= drawGradingCurvePointEditor(
                                "Luma",
                                &draft->curvePointsLuma,
                                false,
                                draft->curveSmoothingEnabled);
                            ImGui::TreePop();
                        }
                    }, &gradingKeyframeChanged);
            if (ImGui::TreeNode("Auto Oppose Settings")) {
                jcut::EditorAutoOpposeSettingsCore& settings =
                    shellState->autoOpposeSettings;
                ImGui::SliderInt(
                    "Analysis Density", &settings.sampleTarget, 30, 2000);
                ImGui::SliderInt(
                    "Min Event Gap", &settings.minEventGapFrames, 1, 300);
                ImGui::SliderInt(
                    "Max Events", &settings.maxEvents, 1, 200);
                constexpr double kJumpThresholdMinimum = 0.01;
                constexpr double kJumpThresholdMaximum = 0.5;
                ImGui::SliderScalar(
                    "Luma Jump Threshold",
                    ImGuiDataType_Double,
                    &settings.jumpLumaThreshold,
                    &kJumpThresholdMinimum,
                    &kJumpThresholdMaximum,
                    "%.3f");
                settings.jumpLumaThreshold =
                    std::clamp(settings.jumpLumaThreshold, 0.01, 0.5);
                ImGui::SliderScalar(
                    "Saturation Jump Threshold",
                    ImGuiDataType_Double,
                    &settings.jumpSaturationThreshold,
                    &kJumpThresholdMinimum,
                    &kJumpThresholdMaximum,
                    "%.3f");
                settings.jumpSaturationThreshold =
                    std::clamp(settings.jumpSaturationThreshold, 0.01, 0.5);
                ImGui::SliderScalar(
                    "Contrast Jump Threshold",
                    ImGuiDataType_Double,
                    &settings.jumpContrastThreshold,
                    &kJumpThresholdMinimum,
                    &kJumpThresholdMaximum,
                    "%.3f");
                settings.jumpContrastThreshold =
                    std::clamp(settings.jumpContrastThreshold, 0.01, 0.5);
                constexpr double kOpposeStrengthMinimum = 0.5;
                constexpr double kOpposeStrengthMaximum = 6.0;
                ImGui::SliderScalar(
                    "Brightness Oppose Strength",
                    ImGuiDataType_Double,
                    &settings.brightnessStrength,
                    &kOpposeStrengthMinimum,
                    &kOpposeStrengthMaximum,
                    "%.2f");
                ImGui::TreePop();
            }
            ImGui::BeginDisabled(
                !currentClip || shellState->autoOpposeRunning);
            if (ImGui::Button(
                    shellState->autoOpposeRunning
                        ? "Auto Oppose: Analyzing..."
                        : "Auto Oppose")) {
                startAutoOpposeJob(shellState, snapshot, *currentClip);
            }
            ImGui::EndDisabled();
            if (ImGui::BeginTable(
                    "GradeKeys",
                    7,
                    ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                        ImGuiTableFlags_ScrollX)) {
                ImGui::TableSetupColumn("Frame");
                ImGui::TableSetupColumn("Bright");
                ImGui::TableSetupColumn("Contrast");
                ImGui::TableSetupColumn("Sat");
                ImGui::TableSetupColumn("Opacity");
                ImGui::TableSetupColumn("Interp");
                ImGui::TableSetupColumn("Actions");
                ImGui::TableHeadersRow();
                if (currentClip) {
                    for (const jcut::EditorGradingKeyframe& keyframe : currentClip->gradingKeyframes) {
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        drawFrameSeekCell(
                            shellState,
                            keyframe.frame,
                            static_cast<std::int64_t>(currentClip->startFrame) + keyframe.frame,
                            "grading-frame-" + std::to_string(keyframe.frame));
                        markInspectorDeleteTargetForLastItem(
                            shellState,
                            InspectorDeleteTargetKind::ClipKeyframe,
                            currentClip->id,
                            jcut::EditorKeyframeChannel::Grading,
                            keyframe.frame);
                        ImGui::TableNextColumn();
                        ImGui::Text("%.2f", keyframe.brightness);
                        ImGui::TableNextColumn();
                        ImGui::Text("%.2f", keyframe.contrast);
                        ImGui::TableNextColumn();
                        ImGui::Text("%.2f", keyframe.saturation);
                        ImGui::TableNextColumn();
                        ImGui::Text("%.2f", keyframe.opacity);
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(keyframe.linearInterpolation ? "Linear" : "Hold");
                        ImGui::TableNextColumn();
                        const std::string keyId = "grading-" +
                            std::to_string(keyframe.frame);
                        ImGui::PushID(keyId.c_str());
                        if (ImGui::SmallButton("Load/Edit")) {
                            loadKeyframeDraft(
                                shellState,
                                currentClip->id,
                                jcut::EditorKeyframeChannel::Grading,
                                keyframe);
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton(
                                keyframe.linearInterpolation
                                    ? "Set Hold"
                                    : "Set Linear")) {
                            jcut::EditorGradingKeyframe updated = keyframe;
                            updated.linearInterpolation =
                                !updated.linearInterpolation;
                            applyCommand(shellState,
                                         jcut::UpsertGradingKeyframeCommand{
                                             currentClip->id,
                                             std::move(updated)});
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Remove")) {
                            removeInspectorKeyframe(
                                shellState,
                                currentClip->id,
                                jcut::EditorKeyframeChannel::Grading,
                                keyframe.frame);
                        }
                        ImGui::PopID();
                    }
                }
                ImGui::EndTable();
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
}

void drawInspectorTab01(
    ShellState* shellState,
    const jcut::EditorDocumentCore& snapshot,
    const jcut::EditorClip* currentClip,
    const jcut::EditorTrack* currentTrack,
    std::int64_t currentClipLocalFrame,
    std::int64_t currentClipLastFrame,
    std::int64_t fadeEndFrame,
    const std::string& requestedInspectorTab,
    bool focusOutput,
    bool focusProjects)
{
        if (shellState->activeInspectorTab == "Opacity") {
            ImGui::PushID("Opacity");
            drawInspectorHeading("Opacity", snapshot, currentClip);
            float opacity = currentClip ? static_cast<float>(currentClip->opacity) : 1.0f;
            ImGui::BeginDisabled(!currentClip);
            const bool opacityChanged = ImGui::SliderFloat("Opacity", &opacity, 0.0f, 1.0f, "%.2f");
            beginRuntimeHistoryTransactionForLastItem(shellState);
            if (opacityChanged && currentClip) {
                applyCommand(shellState, jcut::SetClipOpacityCommand{currentClip->id, opacity});
            }
            const jcut::EditorOpacityKeyframe opacityInitial{
                currentClipLocalFrame, opacity, true};
            drawKeyframeDraftEditor<
                jcut::EditorOpacityKeyframe,
                jcut::UpsertOpacityKeyframeCommand>(
                    shellState,
                    currentClip,
                    jcut::EditorKeyframeChannel::Opacity,
                    currentClipLastFrame,
                    "OpacityKeyframeEditor",
                    opacityInitial,
                    [](jcut::EditorOpacityKeyframe* draft) {
                        ImGui::InputDouble(
                            "Key Opacity", &draft->opacity, 0.01, 0.1, "%.3f");
                    });
            if (ImGui::Button("Fade In From Playhead") && currentClip) {
                beginRuntimeHistoryTransaction(shellState);
                applyCommand(shellState, jcut::UpsertOpacityKeyframeCommand{
                    currentClip->id, {currentClipLocalFrame, 0.0, true}});
                applyCommand(shellState, jcut::UpsertOpacityKeyframeCommand{
                    currentClip->id, {fadeEndFrame, opacity, true}});
                endRuntimeHistoryTransaction(shellState);
            }
            ImGui::SameLine();
            if (ImGui::Button("Fade Out From Playhead") && currentClip) {
                beginRuntimeHistoryTransaction(shellState);
                applyCommand(shellState, jcut::UpsertOpacityKeyframeCommand{
                    currentClip->id, {currentClipLocalFrame, opacity, true}});
                applyCommand(shellState, jcut::UpsertOpacityKeyframeCommand{
                    currentClip->id, {fadeEndFrame, 0.0, true}});
                endRuntimeHistoryTransaction(shellState);
            }
            if (ImGui::BeginTable(
                    "OpacityKeys",
                    4,
                    ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                        ImGuiTableFlags_ScrollX)) {
                ImGui::TableSetupColumn("Frame");
                ImGui::TableSetupColumn("Opacity");
                ImGui::TableSetupColumn("Interp");
                ImGui::TableSetupColumn("Actions");
                ImGui::TableHeadersRow();
                if (currentClip) {
                    for (const jcut::EditorOpacityKeyframe& keyframe : currentClip->opacityKeyframes) {
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        drawFrameSeekCell(
                            shellState,
                            keyframe.frame,
                            static_cast<std::int64_t>(currentClip->startFrame) + keyframe.frame,
                            "opacity-frame-" + std::to_string(keyframe.frame));
                        markInspectorDeleteTargetForLastItem(
                            shellState,
                            InspectorDeleteTargetKind::ClipKeyframe,
                            currentClip->id,
                            jcut::EditorKeyframeChannel::Opacity,
                            keyframe.frame);
                        ImGui::TableNextColumn();
                        ImGui::Text("%.2f", keyframe.opacity);
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(keyframe.linearInterpolation ? "Linear" : "Hold");
                        ImGui::TableNextColumn();
                        const std::string keyId = "opacity-" +
                            std::to_string(keyframe.frame);
                        ImGui::PushID(keyId.c_str());
                        if (ImGui::SmallButton("Load/Edit")) {
                            loadKeyframeDraft(
                                shellState,
                                currentClip->id,
                                jcut::EditorKeyframeChannel::Opacity,
                                keyframe);
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton(
                                keyframe.linearInterpolation
                                    ? "Set Hold"
                                    : "Set Linear")) {
                            jcut::EditorOpacityKeyframe updated = keyframe;
                            updated.linearInterpolation =
                                !updated.linearInterpolation;
                            applyCommand(shellState,
                                         jcut::UpsertOpacityKeyframeCommand{
                                             currentClip->id,
                                             std::move(updated)});
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Remove")) {
                            removeInspectorKeyframe(
                                shellState,
                                currentClip->id,
                                jcut::EditorKeyframeChannel::Opacity,
                                keyframe.frame);
                        }
                        ImGui::PopID();
                    }
                }
                ImGui::EndTable();
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
}

void drawInspectorTab02(
    ShellState* shellState,
    const jcut::EditorDocumentCore& snapshot,
    const jcut::EditorClip* currentClip,
    const jcut::EditorTrack* currentTrack,
    std::int64_t currentClipLocalFrame,
    std::int64_t currentClipLastFrame,
    std::int64_t fadeEndFrame,
    const std::string& requestedInspectorTab,
    bool focusOutput,
    bool focusProjects)
{
        if (shellState->activeInspectorTab == "Effects") {
            ImGui::PushID("Effects");
            drawInspectorHeading("Effects", snapshot, currentClip);
            drawWhiteBalanceEffect(shellState, snapshot, currentClip, currentClipLocalFrame);
            drawPeriodicSpeakerZoomEffect(shellState, snapshot, currentClip);
            std::string presetId = currentClip ? currentClip->effectPreset : "none";
            const std::string presetLabel = effectPresetDisplayName(presetId);
            bool alternate = currentClip ? currentClip->effectAlternateDirection : true;
            const std::string effectMediaKind = currentClip
                ? lowerAscii(currentClip->mediaKind)
                : std::string();
            const bool imagePresetCapable = currentClip &&
                (effectMediaKind == "image" || effectMediaKind == "video");
            ImGui::BeginDisabled(!imagePresetCapable);
            bool effectChanged = false;
            std::string edgeFillEffect =
                currentClip ? currentClip->edgeFillEffect : "none";
            int edgeFillPixels = currentClip ? currentClip->edgeFillPixels : 1;
            float edgeFillPower = currentClip
                ? static_cast<float>(currentClip->edgeFillPower) : 2.0f;
            float edgeFillOpacity = currentClip
                ? static_cast<float>(currentClip->edgeFillOpacity) : 1.0f;
            float edgeFillBrightness = currentClip
                ? static_cast<float>(currentClip->edgeFillBrightness) : 0.0f;
            float edgeFillSaturation = currentClip
                ? static_cast<float>(currentClip->edgeFillSaturation) : 1.0f;
            if (ImGui::CollapsingHeader(
                    "Edge Fill", ImGuiTreeNodeFlags_DefaultOpen)) {
                static constexpr std::array<std::pair<std::string_view, std::string_view>, 7>
                    edgeFillOptions{{
                        {"none", "None"},
                        {"edge_stretch", "Edge Stretch"},
                        {"progressive_edge_stretch", "Progressive Edge Stretch"},
                        {"progressive_bidirectional_edge_stretch",
                         "Progressive Bidirectional Edge Stretch"},
                        {"tile", "Tile"},
                        {"mirror", "Mirror"},
                        {"blur_cover", "Blur Cover"},
                    }};
                std::string_view edgeFillLabel = "None";
                for (const auto& [id, label] : edgeFillOptions) {
                    if (edgeFillEffect == id) {
                        edgeFillLabel = label;
                        break;
                    }
                }
                if (ImGui::BeginCombo("Effect", edgeFillLabel.data())) {
                    for (const auto& [id, label] : edgeFillOptions) {
                        const bool selected = edgeFillEffect == id;
                        if (ImGui::Selectable(label.data(), selected)) {
                            edgeFillEffect = id;
                            effectChanged = true;
                        }
                        if (selected) {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }
                const bool edgeFillEnabled = edgeFillEffect != "none";
                const bool progressiveEdgeFill =
                    edgeFillEffect == "progressive_edge_stretch" ||
                    edgeFillEffect == "progressive_bidirectional_edge_stretch";
                ImGui::BeginDisabled(!edgeFillEnabled);
                ImGui::BeginDisabled(
                    !progressiveEdgeFill);
                effectChanged |= ImGui::SliderInt(
                    "Edge Width", &edgeFillPixels, 1, 512);
                effectChanged |= ImGui::SliderFloat(
                    "Curve Power", &edgeFillPower, 0.25f, 8.0f, "%.2f");
                ImGui::EndDisabled();
                effectChanged |= ImGui::SliderFloat(
                    "Edge Opacity", &edgeFillOpacity, 0.0f, 1.0f, "%.2f");
                effectChanged |= ImGui::SliderFloat(
                    "Edge Brightness", &edgeFillBrightness, -1.0f, 1.0f, "%.2f");
                effectChanged |= ImGui::SliderFloat(
                    "Edge Saturation", &edgeFillSaturation, 0.0f, 3.0f, "%.2f");
                ImGui::EndDisabled();
            }
            if (ImGui::BeginCombo("Preset", presetLabel.c_str())) {
                for (const std::string_view optionId : jcut::kEditorEffectPresetIds) {
                    const bool selected = presetId == optionId;
                    const std::string optionLabel = effectPresetDisplayName(optionId);
                    if (ImGui::Selectable(optionLabel.c_str(), selected)) {
                        presetId = optionId;
                        effectChanged = true;
                    }
                    if (selected) {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }

            const bool edge = presetId == "sobel_edges";
            const bool neon = presetId == "neon_glow";
            const bool speakerMask = effectPresetIsSpeakerMask(presetId);
            const bool mirrorGeometry = effectPresetIsMirrorGeometry(presetId);
            const bool sectorEffect =
                presetId == "mirror_ring" || presetId == "kaleidoscope";
            const bool recursionEffect =
                presetId == "droste" ||
                presetId == "recursive_zoom_tile" ||
                presetId == "infinite_mirror";
            const bool commonParameters =
                effectPresetUsesCommonNeutralParameters(presetId);
            const int contextualMaxRows = edge || neon
                ? 4
                : (speakerMask
                       ? 8
                       : jcut::editorEffectMaxRowsForPreset(presetId));
            int rows = std::clamp(
                currentClip ? currentClip->effectRows : 32,
                jcut::kEditorEffectMinRows,
                contextualMaxRows);
            float speed = std::clamp(
                currentClip ? static_cast<float>(currentClip->effectSpeed) : 1.0f,
                static_cast<float>(jcut::kEditorEffectMinSpeed),
                static_cast<float>(jcut::kEditorEffectMaxSpeed));
            const float contextualMaxScale = speakerMask
                ? 1.0f
                : static_cast<float>(jcut::kEditorEffectMaxScale);
            float scale = std::clamp(
                currentClip ? static_cast<float>(currentClip->effectScale) : 1.0f,
                static_cast<float>(jcut::kEditorEffectMinScale),
                contextualMaxScale);
            bool speechSync = currentClip ? currentClip->effectSkipAwareTiming : true;
            int differenceReference = currentClip ? currentClip->differenceReferenceFrames : 1;
            float differenceThreshold = currentClip
                ? static_cast<float>(currentClip->differenceThreshold) : 0.10f;
            float differenceSoftness = currentClip
                ? static_cast<float>(currentClip->differenceSoftness) : 0.05f;
            int echoCount = currentClip ? currentClip->temporalEchoCount : 4;
            int echoSpacing = currentClip ? currentClip->temporalEchoSpacingFrames : 2;
            float echoDecay = currentClip
                ? static_cast<float>(currentClip->temporalEchoDecay) : 0.65f;
            std::string tilingPattern = currentClip ? currentClip->tilingPattern : "grid";
            float tilingSpacing = currentClip
                ? static_cast<float>(currentClip->tilingSpacing) : 1.0f;
            bool tilingWrap = currentClip ? currentClip->tilingWrap : true;
            bool effectEnabled =
                currentClip ? currentClip->effectEnabled : true;
            std::string effectModulationMode = currentClip
                ? currentClip->effectModulationMode : "none";
            std::string effectModulationTarget = currentClip
                ? currentClip->effectModulationTarget : "scale";
            float effectModulationAmount = currentClip
                ? static_cast<float>(currentClip->effectModulationAmount) : 0.0f;
            float effectModulationRate = currentClip
                ? static_cast<float>(currentClip->effectModulationRate) : 1.0f;
            float effectModulationPhase = currentClip
                ? static_cast<float>(
                      currentClip->effectModulationPhaseDegrees) : 0.0f;

            if (commonParameters) {
                const char* rowsLabel = edge
                    ? "Sample Radius"
                    : (neon
                           ? "Glow Radius"
                           : (speakerMask
                                  ? "Dilation Radius"
                                  : (sectorEffect
                                         ? "Mirror Sectors"
                                         : (recursionEffect
                                                ? "Recursion Density"
                                                : (mirrorGeometry
                                                       ? "Cells Across"
                                                       : "Copies")))));
                effectChanged |= ImGui::SliderInt(
                    rowsLabel,
                    &rows,
                    jcut::kEditorEffectMinRows,
                    contextualMaxRows);
                beginRuntimeHistoryTransactionForLastItem(shellState);

                if (!edge) {
                    const char* speedLabel = neon
                        ? "Hue Speed"
                        : (speakerMask
                               ? "Color Cycle Speed"
                               : (mirrorGeometry ? "Rotation Speed" : "Speed"));
                    effectChanged |= ImGui::SliderFloat(
                        speedLabel,
                        &speed,
                        static_cast<float>(jcut::kEditorEffectMinSpeed),
                        static_cast<float>(jcut::kEditorEffectMaxSpeed),
                        "%.2f");
                    beginRuntimeHistoryTransactionForLastItem(shellState);
                }

                const char* scaleLabel = edge
                    ? "Edge Strength"
                    : (neon
                           ? "Glow Intensity"
                           : (speakerMask
                                  ? "Opacity"
                                  : (mirrorGeometry
                                         ? "Output Grain Size"
                                         : "Scale")));
                effectChanged |= ImGui::SliderFloat(
                    scaleLabel,
                    &scale,
                    static_cast<float>(jcut::kEditorEffectMinScale),
                    contextualMaxScale,
                    "%.2f");
                beginRuntimeHistoryTransactionForLastItem(shellState);

                if (!edge && !neon && !speakerMask && !mirrorGeometry) {
                    effectChanged |= ImGui::Checkbox(
                        "Alternate Direction", &alternate);
                }
            }
            if (presetId == "difference_matte") {
                effectChanged |= ImGui::SliderInt(
                    "Difference Reference Frames", &differenceReference, 1, 300);
                beginRuntimeHistoryTransactionForLastItem(shellState);
                effectChanged |= ImGui::SliderFloat(
                    "Difference Threshold", &differenceThreshold, 0.0f, 1.0f, "%.2f");
                beginRuntimeHistoryTransactionForLastItem(shellState);
                effectChanged |= ImGui::SliderFloat(
                    "Difference Softness", &differenceSoftness, 0.0f, 1.0f, "%.2f");
                beginRuntimeHistoryTransactionForLastItem(shellState);
            } else if (presetId == "temporal_echo") {
                effectChanged |= ImGui::SliderInt("Echo Count", &echoCount, 1, 12);
                beginRuntimeHistoryTransactionForLastItem(shellState);
                effectChanged |= ImGui::SliderInt("Echo Spacing", &echoSpacing, 1, 120);
                beginRuntimeHistoryTransactionForLastItem(shellState);
                effectChanged |= ImGui::SliderFloat(
                    "Echo Decay", &echoDecay, 0.0f, 1.0f, "%.2f");
                beginRuntimeHistoryTransactionForLastItem(shellState);
            }
            if (effectPresetUsesTilingParameters(presetId)) {
                static constexpr std::array<std::pair<std::string_view, const char*>, 6>
                    kTilingPatterns = {{
                        {"grid", "Grid"},
                        {"encircle", "Encircle"},
                        {"spiral_xy", "Spiral XY"},
                        {"spiral_xz", "Spiral XZ"},
                        {"spiral_yz", "Spiral YZ"},
                        {"diamond", "Diamond"},
                    }};
                const char* patternLabel = "Grid";
                for (const auto& [id, label] : kTilingPatterns) {
                    if (tilingPattern == id) {
                        patternLabel = label;
                    }
                }
                if (ImGui::BeginCombo("Tiling Pattern", patternLabel)) {
                    for (const auto& [id, label] : kTilingPatterns) {
                        const bool selected = tilingPattern == id;
                        if (ImGui::Selectable(label, selected)) {
                            tilingPattern = id;
                            effectChanged = true;
                        }
                        if (selected) {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }
                effectChanged |= ImGui::SliderFloat(
                    "Tiling Spacing", &tilingSpacing, 0.1f, 8.0f, "%.2f");
                beginRuntimeHistoryTransactionForLastItem(shellState);
                effectChanged |= ImGui::Checkbox("Wrap Across Bounds", &tilingWrap);
            }
            if (effectPresetUsesSpacingParameter(presetId) &&
                !effectPresetUsesTilingParameters(presetId)) {
                effectChanged |= ImGui::SliderFloat(
                    recursionEffect
                        ? "Recursion Spacing"
                        : (mirrorGeometry ? "Geometry Amount" : "Color Spacing"),
                    &tilingSpacing,
                    0.1f,
                    8.0f,
                    "%.2f");
                beginRuntimeHistoryTransactionForLastItem(shellState);
            }
            ImGui::SeparatorText("Effect Animation");
            effectChanged |= ImGui::Checkbox(
                "Enabled before first key", &effectEnabled);
            bool enabledAtPlayhead = effectEnabled;
            bool keyAtPlayhead = false;
            if (currentClip) {
                for (const jcut::EditorBoolKeyframe& keyframe :
                     currentClip->effectEnabledKeyframes) {
                    if (keyframe.frame <= currentClipLocalFrame) {
                        enabledAtPlayhead = keyframe.enabled;
                    }
                    keyAtPlayhead |=
                        keyframe.frame == currentClipLocalFrame;
                }
            }
            ImGui::TextDisabled(
                "At frame %lld: %s",
                static_cast<long long>(currentClipLocalFrame),
                enabledAtPlayhead ? "On" : "Off");
            if (ImGui::Button("Key On") && currentClip) {
                applyCommand(
                    shellState,
                    jcut::UpsertEffectEnabledKeyframeCommand{
                        currentClip->id,
                        {currentClipLocalFrame, true}});
            }
            ImGui::SameLine();
            if (ImGui::Button("Key Off") && currentClip) {
                applyCommand(
                    shellState,
                    jcut::UpsertEffectEnabledKeyframeCommand{
                        currentClip->id,
                        {currentClipLocalFrame, false}});
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(!keyAtPlayhead);
            if (ImGui::Button("Remove Enable Key") && currentClip) {
                applyCommand(
                    shellState,
                    jcut::RemoveClipKeyframeCommand{
                        currentClip->id,
                        jcut::EditorKeyframeChannel::EffectEnabled,
                        currentClipLocalFrame});
            }
            ImGui::EndDisabled();
            static constexpr std::array<
                std::pair<std::string_view, const char*>, 3>
                kModulationModes{{
                    {"none", "None"},
                    {"lfo", "LFO"},
                    {"steady_increase", "Steady Increase"},
                }};
            const char* modulationModeLabel = "None";
            for (const auto& [id, label] : kModulationModes) {
                if (effectModulationMode == id) modulationModeLabel = label;
            }
            if (ImGui::BeginCombo(
                    "Dynamic Control", modulationModeLabel)) {
                for (const auto& [id, label] : kModulationModes) {
                    const bool selected = effectModulationMode == id;
                    if (ImGui::Selectable(label, selected)) {
                        effectModulationMode = id;
                        effectChanged = true;
                    }
                    if (selected) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            const bool movingPresetTranscriptTiming =
                commonParameters && !edge && !neon && !speakerMask &&
                true;
            if (effectModulationMode == "steady_increase" ||
                movingPresetTranscriptTiming) {
                effectChanged |= ImGui::Checkbox(
                    effectModulationMode == "steady_increase"
                        ? "Transcript-aware steady increase"
                        : "Synchronize motion with Speech Filter",
                    &speechSync);
                if (effectModulationMode == "steady_increase" &&
                    ImGui::IsItemHovered()) {
                    ImGui::SetTooltip(
                        "Pause the steady-increase clock across transcript "
                        "ranges removed by the Speech Filter.");
                }
            }
            static constexpr std::array<
                std::pair<std::string_view, const char*>, 4>
                kModulationTargets{{
                    {"rows", "Copies / Radius"},
                    {"speed", "Speed"},
                    {"scale", "Amount / Strength"},
                    {"spacing", "Spacing"},
                }};
            const char* modulationTargetLabel = "Amount / Strength";
            for (const auto& [id, label] : kModulationTargets) {
                if (effectModulationTarget == id) {
                    modulationTargetLabel = label;
                }
            }
            const bool modulationEnabled =
                effectModulationMode != "none";
            ImGui::BeginDisabled(!modulationEnabled);
            if (ImGui::BeginCombo(
                    "Dynamic Target", modulationTargetLabel)) {
                for (const auto& [id, label] : kModulationTargets) {
                    const bool selected = effectModulationTarget == id;
                    if (ImGui::Selectable(label, selected)) {
                        effectModulationTarget = id;
                        effectChanged = true;
                    }
                    if (selected) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            effectChanged |= ImGui::SliderFloat(
                effectModulationMode == "lfo"
                    ? "Amplitude"
                    : "Increase Per Second",
                &effectModulationAmount,
                -512.0f,
                512.0f,
                "%.3f");
            ImGui::BeginDisabled(effectModulationMode != "lfo");
            effectChanged |= ImGui::SliderFloat(
                "LFO Frequency (Hz)",
                &effectModulationRate,
                0.0f,
                20.0f,
                "%.3f");
            effectChanged |= ImGui::SliderFloat(
                "LFO Phase",
                &effectModulationPhase,
                -360.0f,
                360.0f,
                "%.1f deg");
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            if (effectChanged && currentClip) {
                jcut::SetClipMaskEffectCommand command;
                command.clipId = currentClip->id;
                command.maskEnabled = currentClip->maskEnabled;
                command.feather = currentClip->maskFeather;
                command.featherGamma = currentClip->maskFeatherGamma;
                command.featherFalloff = currentClip->maskFeatherFalloff;
                command.edgeGrayAmount = currentClip->maskEdgeGrayAmount;
                command.edgeGrayWidth = currentClip->maskEdgeGrayWidth;
                command.edgeGrayGamma = currentClip->maskEdgeGrayGamma;
                command.foregroundLayerEnabled = currentClip->maskForegroundLayerEnabled;
                command.repeatEnabled = currentClip->maskRepeatEnabled;
                command.repeatDeltaX = currentClip->maskRepeatDeltaX;
                command.repeatDeltaY = currentClip->maskRepeatDeltaY;
                command.edgeFillEffect = edgeFillEffect;
                command.edgeFillPixels = edgeFillPixels;
                command.edgeFillPower = edgeFillPower;
                command.edgeFillOpacity = edgeFillOpacity;
                command.edgeFillBrightness = edgeFillBrightness;
                command.edgeFillSaturation = edgeFillSaturation;
                command.effectEnabled = effectEnabled;
                command.effectModulationMode = effectModulationMode;
                command.effectModulationTarget = effectModulationTarget;
                command.effectModulationAmount = effectModulationAmount;
                command.effectModulationRate = effectModulationRate;
                command.effectModulationPhaseDegrees =
                    effectModulationPhase;
                command.effectPreset = presetId;
                command.effectRows = rows;
                command.effectSpeed = speed;
                command.effectScale = scale;
                command.alternateDirection = alternate;
                command.skipAwareTiming = speechSync;
                command.differenceReferenceFrames = differenceReference;
                command.differenceThreshold = differenceThreshold;
                command.differenceSoftness = differenceSoftness;
                command.temporalEchoCount = echoCount;
                command.temporalEchoSpacingFrames = echoSpacing;
                command.temporalEchoDecay = echoDecay;
                command.tilingPattern = tilingPattern;
                command.tilingSpacing = tilingSpacing;
                command.tilingWrap = tilingWrap;
                applyCommand(shellState, std::move(command));
            }
            ImGui::EndDisabled();
            if (currentClip && !imagePresetCapable) {
                ImGui::TextWrapped(
                    "Effect presets require an image or video clip.");
            }
            ImGui::PopID();
        }
}
