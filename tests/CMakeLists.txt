# Phase 4 — Tier labels:
#   logic     — no GPU, no real decode; runs on ubuntu AND macos runners
#   decode    — FFmpeg software decode; ubuntu runner
#   gpu-soft  — Vulkan via lavapipe offscreen; ubuntu runner
#   gpu-hw    — needs real hardware (NVDEC/CUDA interop, live probes); NOT CI
set(EDITOR_TEST_TARGETS
    test_frame_handle
    test_memory_budget
    test_async_decoder
    test_explorer_pane
    test_media_drag_drop
    test_mask_tab
    test_mask_fuzzy_remove
    test_effects_tab
    test_media_root_contract
    test_timeline_cache
    test_integration
    test_transcript_logic
    test_transcript_tab_follow
    test_playback_policy
    test_temporal_sync_contract
    test_vfr_preview_mapping
    test_realtime_render_contract
    test_realtime_frame_loss_probe
    test_standard_preview_presentation_pipeline
    test_audio_time_stretch
    test_audio_time_stretch_cache
    test_audio_mix_policy
    test_auto_sync_plan
    test_processing_job_manifest
    test_transform_skip_aware_timing
    test_preview_geometry
    test_preview_edit_helpers
    test_waveform_service
    test_shader_grading_logic
    test_media_color_passthrough
    test_control_server_media_diag
    test_grading_keyframes
    test_effect_presets
    test_speaker_title_fly_in_video
    test_editor_runtime
    test_imgui_project_history
    test_facedetections_time_mapping
    test_facedetections_tracking
    test_facedetections_assignment
    test_facedetections_flow
    test_facedetections_artifacts
    test_track_avatar_geometry
    test_facefind_window
    test_vulkan_direct_render_parity
    test_progressive_edge_stretch_render_path
    test_facedetections_preview_smoke
    test_preview_face_track_click_policy
    test_facestream_overlay_snapshot
    test_direct_vulkan_handoff_pipeline_contract
    test_no_proxy_hardware_playback_contract
    test_vulkan_text_generation
    test_editor_runtime_vulkan_export_backend
    test_imgui_qt_render_parity
    test_imgui_gpu_renderer_bridge
)

# Tier classification helper: sets _test_labels for each target.
# logic: all targets get this by default.
# decode: targets that exercise FFmpeg software decode.
# gpu-soft: targets that require Vulkan (runs via lavapipe offscreen).
# gpu-hw: targets that need real GPU hardware (NVDEC/CUDA interop).
function(_jcut_assign_tier_labels target_name)
    set(_labels "logic")
    if(target_name MATCHES "^(test_async_decoder|test_timeline_cache|test_integration|test_media_color_passthrough|test_control_server_media_diag|test_waveform_service|test_audio_time_stretch|test_audio_time_stretch_cache|test_audio_mix_policy|test_transform_skip_aware_timing|test_vfr_preview_mapping|test_realtime_render_contract|test_realtime_frame_loss_probe|test_standard_preview_presentation_pipeline|test_no_proxy_hardware_playback_contract|test_direct_vulkan_handoff_pipeline_contract|test_vulkan_direct_render_parity|test_progressive_edge_stretch_render_path|test_vulkan_text_generation|test_editor_runtime_vulkan_export_backend|test_imgui_qt_render_parity|test_imgui_gpu_renderer_bridge|test_facedetections_flow|test_facedetections_artifacts|test_facedetections_preview_smoke|test_facestream_overlay_snapshot|test_speaker_title_fly_in_video)$")
        list(APPEND _labels "decode")
    endif()
    if(target_name MATCHES "^(test_vulkan_direct_render_parity|test_progressive_edge_stretch_render_path|test_vulkan_text_generation|test_direct_vulkan_handoff_pipeline_contract|test_no_proxy_hardware_playback_contract|test_editor_runtime_vulkan_export_backend|test_imgui_qt_render_parity|test_imgui_gpu_renderer_bridge|test_facedetections_preview_smoke|test_facestream_overlay_snapshot)$")
        list(APPEND _labels "gpu-soft")
    endif()
    if(target_name MATCHES "^(test_no_proxy_hardware_playback_contract)$")
        list(APPEND _labels "gpu-hw")
    endif()
    set(_labels "${_labels}" PARENT_SCOPE)
endfunction()

foreach(test_target IN LISTS EDITOR_TEST_TARGETS)
    add_executable(${test_target} ${CMAKE_CURRENT_SOURCE_DIR}/${test_target}.cpp)
    target_link_libraries(${test_target}
        PRIVATE
            editor_test_support
            jcut_editor_runtime
            Qt6::Test
    )
    target_compile_definitions(${test_target}
        PRIVATE
            JCUT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/.."
            JCUT_BINARY_DIR="${CMAKE_CURRENT_BINARY_DIR}/.."
            EDITOR_FFMPEG_PREFIX="${EDITOR_FFMPEG_PREFIX}"
    )
    jcut_force_bundled_ffmpeg_runtime(${test_target})
    _jcut_assign_tier_labels(${test_target})
    add_test(NAME ${test_target} COMMAND ${test_target})
    set_tests_properties(${test_target} PROPERTIES
        LABELS "${_labels}"
        ENVIRONMENT "LD_LIBRARY_PATH=${EDITOR_FFMPEG_PREFIX}/lib:$ENV{LD_LIBRARY_PATH}"
    )
    if(test_target STREQUAL "test_transcript_tab_follow")
        # This Qt context-menu test opens a native popup and can block unattended
        # runs. Keep the executable available for explicit/manual investigation.
        set_tests_properties(${test_target} PROPERTIES DISABLED TRUE)
    endif()
endforeach()

target_link_libraries(test_media_color_passthrough PRIVATE jcut_imgui_standalone_runtime)

target_link_libraries(test_imgui_qt_render_parity
    PRIVATE
        jcut_imgui_standalone_runtime
)

target_link_libraries(test_processing_job_manifest
    PRIVATE
        jcut_qt_process_tree_core
)

target_link_libraries(test_imgui_gpu_renderer_bridge
    PRIVATE
        jcut_imgui_runtime
)
add_dependencies(
    test_imgui_gpu_renderer_bridge
    jcut_imgui_gpu_renderer)

target_sources(test_preview_edit_helpers PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../editor_preview_edit_helpers.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../editor_transform_keyframe_ops.cpp
)

set_tests_properties(test_explorer_pane PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;JCUT_DIRECTORY_DIALOG_BACKEND=qt;LD_LIBRARY_PATH=${EDITOR_FFMPEG_PREFIX}/lib:$ENV{LD_LIBRARY_PATH}"
)
set_tests_properties(test_media_drag_drop PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;LD_LIBRARY_PATH=${EDITOR_FFMPEG_PREFIX}/lib:$ENV{LD_LIBRARY_PATH}"
)
set_tests_properties(test_mask_tab PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;LD_LIBRARY_PATH=${EDITOR_FFMPEG_PREFIX}/lib:$ENV{LD_LIBRARY_PATH}"
)
set_tests_properties(test_effects_tab PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;LD_LIBRARY_PATH=${EDITOR_FFMPEG_PREFIX}/lib:$ENV{LD_LIBRARY_PATH}"
)
target_sources(test_explorer_pane PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../explorer_pane.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../media_drag_payload.cpp
)
target_sources(test_media_drag_drop PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../media_drag_payload.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../timeline_layout.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../timeline_renderer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../timeline_widget.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../timeline_widget_context_menu.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../timeline_widget_clipboard.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../timeline_widget_core.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../timeline_widget_input.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../timeline_widget_layout.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../timeline_widget_model.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../timeline_widget_paint.cpp
)
target_sources(test_mask_tab PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../mask_tab.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../mask_tab.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../mask_fuzzy_remove.cpp
)
target_link_libraries(test_mask_tab PRIVATE Qt6::Concurrent)
target_sources(test_mask_fuzzy_remove PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../mask_fuzzy_remove.cpp
)
target_sources(test_effects_tab PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../effects_tab.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../effects_tab.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../keyframe_table_shared.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../keyframe_table_shared.h
)

target_sources(test_direct_vulkan_handoff_pipeline_contract PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../direct_vulkan_preview_interaction.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../direct_vulkan_preview_config.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../audio_preview_support.cpp
)

# These two tests exercise ImGui-owned project storage explicitly.
target_link_libraries(test_editor_runtime PRIVATE jcut_imgui_session)
target_link_libraries(test_imgui_project_history PRIVATE jcut_imgui_session)

target_sources(test_editor_runtime
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../editor_runtime_qt_bridge.cpp
)

target_sources(test_control_server_media_diag
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../control_server_media_diag.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../decoder_benchmark_utils.cpp
)

target_sources(test_no_proxy_hardware_playback_contract
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../playback_frame_pipeline.cpp
)

target_sources(test_audio_mix_policy
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../audio_engine.cpp
)

target_sources(test_standard_preview_presentation_pipeline
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../playback_frame_pipeline.cpp
)

target_sources(test_vulkan_text_generation
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../vulkan_clear_helpers.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../transcript_overlay_cache_key.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../titles.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../title_mesh_extrusion.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../vulkan_text_renderer.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../vulkan_resources.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../vulkan_mask_preprocessor.cpp
)
target_link_libraries(test_vulkan_text_generation
    PRIVATE
        Vulkan::Vulkan
)
target_compile_definitions(test_vulkan_text_generation
    PRIVATE
        JCUT_VULKAN_SHADER_DIR="${JCUT_VULKAN_SHADER_OUTPUT_DIR}"
)
if(TARGET jcut_vulkan_shaders)
    add_dependencies(test_vulkan_text_generation jcut_vulkan_shaders)
endif()

# Temporal regression tests — these assert timing/sync behavior and are
# sensitive to wall-clock conditions. Run as a separate ctest label.
set_tests_properties(
    test_playback_policy
    test_temporal_sync_contract
    test_vfr_preview_mapping
    test_realtime_render_contract
    test_realtime_frame_loss_probe
    test_standard_preview_presentation_pipeline
    test_timeline_cache
    test_audio_time_stretch_cache
    test_audio_mix_policy
    test_transcript_logic
    test_transform_skip_aware_timing
    test_direct_vulkan_handoff_pipeline_contract
    test_no_proxy_hardware_playback_contract
    PROPERTIES LABELS "temporal;logic;decode"
)

add_executable(test_vulkan_subtitle_render
    ${CMAKE_CURRENT_SOURCE_DIR}/test_vulkan_subtitle_render.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../offscreen_vulkan_renderer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../offscreen_vulkan_renderer_backend.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../offscreen_vulkan_renderer_helpers.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../render_decode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../cpu_overlay_render_backend.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../render_stats.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../render_vulkan_shared.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../vulkan_effect_synth.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../titles.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../vulkan_detector_frame_handoff.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../vulkan_clear_helpers.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../vulkan_resources.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../vulkan_mask_preprocessor.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../transcript_overlay_cache_key.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../title_mesh_extrusion.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../vulkan_text_renderer.cpp
)
target_link_libraries(test_vulkan_subtitle_render
    PRIVATE
        editor_test_support
        jcut_vulkan_frame_import_core
        Qt6::Test
        Vulkan::Vulkan
)
if(JCUT_HAS_CUDA_DRIVER)
    target_link_libraries(test_vulkan_subtitle_render PRIVATE ${CUDA_DRIVER_LIBRARY})
    target_include_directories(test_vulkan_subtitle_render PRIVATE ${CUDA_DRIVER_INCLUDE_DIR})
endif()
target_compile_definitions(test_vulkan_subtitle_render
    PRIVATE
        JCUT_VULKAN_SHADER_DIR="${JCUT_VULKAN_SHADER_OUTPUT_DIR}"
        JCUT_HAS_CUDA_DRIVER=$<IF:$<BOOL:${JCUT_HAS_CUDA_DRIVER}>,1,0>
)
if(TARGET jcut_vulkan_shaders)
    add_dependencies(test_vulkan_subtitle_render jcut_vulkan_shaders)
endif()
jcut_force_bundled_ffmpeg_runtime(test_vulkan_subtitle_render)
add_test(NAME test_vulkan_subtitle_render COMMAND test_vulkan_subtitle_render)
set_tests_properties(test_vulkan_subtitle_render PROPERTIES
    LABELS "decode;gpu-soft"
    ENVIRONMENT "LD_LIBRARY_PATH=${EDITOR_FFMPEG_PREFIX}/lib:$ENV{LD_LIBRARY_PATH}"
)

add_executable(test_incremental_render
    ${CMAKE_CURRENT_SOURCE_DIR}/test_incremental_render.cpp
)
target_link_libraries(test_incremental_render
    PRIVATE
        jcut_editor_runtime
        Qt6::Test
)
jcut_force_bundled_ffmpeg_runtime(test_incremental_render)
add_test(NAME test_incremental_render COMMAND test_incremental_render)
set_tests_properties(test_incremental_render PROPERTIES
    LABELS "render;gpu-soft"
    ENVIRONMENT "LD_LIBRARY_PATH=${EDITOR_FFMPEG_PREFIX}/lib:$ENV{LD_LIBRARY_PATH}"
)

add_executable(test_vulkan_preview_offline_export
    ${CMAKE_CURRENT_SOURCE_DIR}/test_vulkan_preview_offline_export.cpp
)
target_link_libraries(test_vulkan_preview_offline_export
    PRIVATE
        jcut_editor_runtime
        Qt6::Test
)
jcut_force_bundled_ffmpeg_runtime(test_vulkan_preview_offline_export)
add_test(NAME test_vulkan_preview_offline_export
    COMMAND test_vulkan_preview_offline_export)
set_tests_properties(test_vulkan_preview_offline_export PROPERTIES
    LABELS "render;gpu-soft;headless"
    TIMEOUT 120
    ENVIRONMENT "LD_LIBRARY_PATH=${EDITOR_FFMPEG_PREFIX}/lib:$ENV{LD_LIBRARY_PATH}"
)

add_test(NAME test_editor_core_excludes_vulkan_export_stub
    COMMAND ${CMAKE_COMMAND}
        -DARCHIVE=$<TARGET_FILE:jcut_editor_runtime>
        -DAR=${CMAKE_AR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/assert_archive_excludes_vulkan_export_stub.cmake
)
set_tests_properties(test_editor_core_excludes_vulkan_export_stub PROPERTIES
    LABELS "logic"
)

add_test(NAME test_contiguous_transcript_sections_state_persistence
    COMMAND ${CMAKE_COMMAND}
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/..
        -P ${CMAKE_CURRENT_SOURCE_DIR}/assert_contiguous_transcript_sections_state_persistence.cmake
)
set_tests_properties(test_contiguous_transcript_sections_state_persistence PROPERTIES
    LABELS "logic"
)

add_test(NAME test_speaker_sections_tab_mode_sync
    COMMAND ${CMAKE_COMMAND}
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/..
        -P ${CMAKE_CURRENT_SOURCE_DIR}/assert_speaker_sections_tab_mode_sync.cmake
)
set_tests_properties(test_speaker_sections_tab_mode_sync PROPERTIES
    LABELS "logic"
)

add_test(NAME test_contiguous_sections_avatar_column
    COMMAND ${CMAKE_COMMAND}
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/..
        -P ${CMAKE_CURRENT_SOURCE_DIR}/assert_contiguous_sections_avatar_column.cmake
)
set_tests_properties(test_contiguous_sections_avatar_column PROPERTIES
    LABELS "logic"
)

add_test(NAME test_render_status_reports_live_progress
    COMMAND ${CMAKE_COMMAND}
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/..
        -P ${CMAKE_CURRENT_SOURCE_DIR}/assert_render_status_reports_live_progress.cmake
)
set_tests_properties(test_render_status_reports_live_progress PROPERTIES
    LABELS "logic"
)

add_test(NAME test_export_audio_uses_rubberband
    COMMAND ${CMAKE_COMMAND}
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/..
        -P ${CMAKE_CURRENT_SOURCE_DIR}/assert_export_audio_uses_rubberband.cmake
)
set_tests_properties(test_export_audio_uses_rubberband PROPERTIES
    LABELS "logic"
)

add_test(NAME test_export_speaker_labels_in_vulkan_path
    COMMAND ${CMAKE_COMMAND}
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/..
        -P ${CMAKE_CURRENT_SOURCE_DIR}/assert_export_speaker_labels_in_vulkan_path.cmake
)
set_tests_properties(test_export_speaker_labels_in_vulkan_path PROPERTIES
    LABELS "logic"
)

add_executable(test_facedetections_processed_artifact
    ${CMAKE_CURRENT_SOURCE_DIR}/test_facedetections_processed_artifact.cpp
)
target_link_libraries(test_facedetections_processed_artifact
    PRIVATE
        editor_test_support
        Qt6::Test
)
target_compile_definitions(test_facedetections_processed_artifact
    PRIVATE
        JCUT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/.."
        JCUT_BINARY_DIR="${CMAKE_CURRENT_BINARY_DIR}/.."
        EDITOR_FFMPEG_PREFIX="${EDITOR_FFMPEG_PREFIX}"
)
jcut_force_bundled_ffmpeg_runtime(test_facedetections_processed_artifact)
add_test(NAME test_facedetections_processed_artifact COMMAND test_facedetections_processed_artifact)
set_tests_properties(test_facedetections_processed_artifact PROPERTIES
    LABELS "logic;decode"
    ENVIRONMENT "LD_LIBRARY_PATH=${EDITOR_FFMPEG_PREFIX}/lib:$ENV{LD_LIBRARY_PATH}"
)

target_sources(test_facedetections_flow
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../speaker_flow_debug.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../vulkan_facedetections_offscreen_benchmark.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../vulkan_facedetections_offscreen_artifact_io.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../vulkan_facedetections_offscreen_resume_state.cpp
)

find_program(JCUT_PYTHON3_EXECUTABLE NAMES python3 python REQUIRED)

add_test(
    NAME test_birefnet_pipeline
    COMMAND ${CMAKE_COMMAND} -E env
            PYTHONPATH=${CMAKE_CURRENT_SOURCE_DIR}/..
            ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/test_birefnet_pipeline.py
)
set_tests_properties(test_birefnet_pipeline PROPERTIES
    LABELS "logic"
)

add_test(
    NAME test_rhythm_catalog
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/test_rhythm_catalog.py
)
set_tests_properties(test_rhythm_catalog PROPERTIES
    LABELS "audio;logic"
)

add_test(
    NAME test_apply_media_alignment
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/test_apply_media_alignment.py
)
set_tests_properties(test_apply_media_alignment PROPERTIES
    LABELS "temporal;logic"
)

set(JCUT_IMGUI_RUNTIME_BOUNDARY_TARGETS
    jcut_imgui_widgets
    jcut_imgui_layout
    jcut_imgui_session
    jcut_ai_gateway_core
    jcut_frame_payload_core
    jcut_transcript_document_core
    jcut_media_path_core
    jcut_editor_core
    jcut_vulkan_frame_import_core
    jcut_imgui_vulkan_import
    jcut_imgui_runtime
    jcut_imgui_standalone_runtime
    jcut_imgui_audio_runtime
    jcut_editor_runtime
    jcut_runtime_support
    jcut_preview_decode_runtime
)
set(JCUT_IMGUI_RUNTIME_LINK_INTERFACE_MANIFEST "")
foreach(boundary_target IN LISTS JCUT_IMGUI_RUNTIME_BOUNDARY_TARGETS)
    string(APPEND JCUT_IMGUI_RUNTIME_LINK_INTERFACE_MANIFEST
        "[${boundary_target}]\n"
        "LINK_LIBRARIES=$<JOIN:$<TARGET_PROPERTY:${boundary_target},LINK_LIBRARIES>,;>\n"
        "INTERFACE_LINK_LIBRARIES=$<JOIN:$<TARGET_PROPERTY:${boundary_target},INTERFACE_LINK_LIBRARIES>,;>\n")
endforeach()
set(JCUT_IMGUI_RUNTIME_LINK_INTERFACE_MANIFEST_PATH
    "${CMAKE_CURRENT_BINARY_DIR}/imgui_runtime_link_interfaces.txt")
file(GENERATE
    OUTPUT "${JCUT_IMGUI_RUNTIME_LINK_INTERFACE_MANIFEST_PATH}"
    CONTENT "${JCUT_IMGUI_RUNTIME_LINK_INTERFACE_MANIFEST}")
add_test(
    NAME test_imgui_cmake_qt_boundary
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/check_imgui_cmake_qt_boundary.py
            ${JCUT_IMGUI_RUNTIME_LINK_INTERFACE_MANIFEST_PATH}
)
set_tests_properties(test_imgui_cmake_qt_boundary PROPERTIES
    LABELS "imgui;linkage;logic"
)

add_executable(test_frame_payload_core
    ${CMAKE_CURRENT_SOURCE_DIR}/test_frame_payload_core.cpp
)
set_target_properties(test_frame_payload_core PROPERTIES
    AUTOMOC OFF
    AUTORCC OFF
    AUTOUIC OFF
)
target_link_libraries(test_frame_payload_core
    PRIVATE
        jcut_frame_payload_core
        PkgConfig::FFMPEG
)
jcut_force_bundled_ffmpeg_runtime(test_frame_payload_core)
add_test(
    NAME test_frame_payload_core
    COMMAND test_frame_payload_core
)
set_tests_properties(test_frame_payload_core PROPERTIES
    LABELS "imgui;decode;linkage;logic"
    ENVIRONMENT "LD_LIBRARY_PATH=${EDITOR_FFMPEG_PREFIX}/lib:$ENV{LD_LIBRARY_PATH}"
)

add_test(
    NAME test_frame_payload_core_no_qt
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/check_imgui_binary_no_qt.py
            $<TARGET_FILE:test_frame_payload_core>
)
set_tests_properties(test_frame_payload_core_no_qt PROPERTIES
    LABELS "imgui;decode;linkage;logic"
    SKIP_RETURN_CODE 77
)

add_executable(test_transcript_document_core
    ${CMAKE_CURRENT_SOURCE_DIR}/test_transcript_document_core.cpp
)
set_target_properties(test_transcript_document_core PROPERTIES
    AUTOMOC OFF
    AUTORCC OFF
    AUTOUIC OFF
)
target_link_libraries(test_transcript_document_core
    PRIVATE
        jcut_transcript_document_core
)
add_test(
    NAME test_transcript_document_core
    COMMAND test_transcript_document_core
)
set_tests_properties(test_transcript_document_core PROPERTIES
    LABELS "imgui;transcript;logic"
)

add_test(
    NAME test_transcript_document_core_no_qt
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/check_imgui_binary_no_qt.py
            $<TARGET_FILE:test_transcript_document_core>
)
set_tests_properties(test_transcript_document_core_no_qt PROPERTIES
    LABELS "imgui;transcript;linkage;logic"
    SKIP_RETURN_CODE 77
)

add_executable(test_ai_gateway_core
    ${CMAKE_CURRENT_SOURCE_DIR}/test_ai_gateway_core.cpp
)
set_target_properties(test_ai_gateway_core PROPERTIES
    AUTOMOC OFF
    AUTORCC OFF
    AUTOUIC OFF
)
target_link_libraries(test_ai_gateway_core
    PRIVATE
        jcut_ai_gateway_core
)
add_test(NAME test_ai_gateway_core COMMAND test_ai_gateway_core)
set_tests_properties(test_ai_gateway_core PROPERTIES
    LABELS "imgui;ai;logic"
)
add_test(
    NAME test_ai_gateway_core_no_qt
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/check_imgui_binary_no_qt.py
            $<TARGET_FILE:test_ai_gateway_core>
)
set_tests_properties(test_ai_gateway_core_no_qt PROPERTIES
    LABELS "imgui;ai;linkage;logic"
    SKIP_RETURN_CODE 77
)

add_executable(test_transcript_cut_session_core
    ${CMAKE_CURRENT_SOURCE_DIR}/test_transcript_cut_session_core.cpp
)
set_target_properties(test_transcript_cut_session_core PROPERTIES
    AUTOMOC OFF
    AUTORCC OFF
    AUTOUIC OFF
)
target_link_libraries(test_transcript_cut_session_core
    PRIVATE
        jcut_editor_core
)
target_compile_definitions(test_transcript_cut_session_core
    PRIVATE
        JCUT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/.."
)
add_test(
    NAME test_transcript_cut_session_core
    COMMAND test_transcript_cut_session_core
)
set_tests_properties(test_transcript_cut_session_core PROPERTIES
    LABELS "imgui;transcript;logic"
)
add_test(
    NAME test_transcript_cut_session_core_no_qt
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/check_imgui_binary_no_qt.py
            $<TARGET_FILE:test_transcript_cut_session_core>
)
set_tests_properties(test_transcript_cut_session_core_no_qt PROPERTIES
    LABELS "imgui;transcript;linkage;logic"
    SKIP_RETURN_CODE 77
)

add_executable(test_imgui_panel_layout test_imgui_panel_layout.cpp)
set_target_properties(test_imgui_panel_layout PROPERTIES
    AUTOMOC OFF AUTORCC OFF AUTOUIC OFF)
target_link_libraries(test_imgui_panel_layout PRIVATE jcut_imgui_layout)
add_test(NAME test_imgui_panel_layout COMMAND test_imgui_panel_layout)
set_tests_properties(test_imgui_panel_layout PROPERTIES LABELS "imgui;logic")

add_executable(test_imgui_neutral_boundary
    ${CMAKE_CURRENT_SOURCE_DIR}/test_imgui_neutral_boundary.cpp
)
set_target_properties(test_imgui_neutral_boundary PROPERTIES
    AUTOMOC OFF
    AUTORCC OFF
    AUTOUIC OFF
)
target_link_libraries(test_imgui_neutral_boundary
    PRIVATE
        jcut_editor_core
        jcut_ffmpeg_hardware_device_core
        jcut_media_path_core
        jcut_vulkan_hardware_frame_import_core
        Vulkan::Vulkan
)
add_test(
    NAME test_imgui_neutral_boundary
    COMMAND test_imgui_neutral_boundary
)
set_tests_properties(test_imgui_neutral_boundary PROPERTIES
    LABELS "imgui;linkage;logic"
)

add_test(
    NAME test_imgui_neutral_boundary_no_qt
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/check_imgui_binary_no_qt.py
            $<TARGET_FILE:test_imgui_neutral_boundary>
)
set_tests_properties(test_imgui_neutral_boundary_no_qt PROPERTIES
    LABELS "imgui;linkage;logic"
    SKIP_RETURN_CODE 77
)

add_executable(test_imgui_vulkan_import_boundary
    ${CMAKE_CURRENT_SOURCE_DIR}/test_imgui_vulkan_import_boundary.cpp
)
set_target_properties(test_imgui_vulkan_import_boundary PROPERTIES
    AUTOMOC OFF
    AUTORCC OFF
    AUTOUIC OFF
)
target_link_libraries(test_imgui_vulkan_import_boundary
    PRIVATE
        jcut_imgui_vulkan_import
)
add_test(
    NAME test_imgui_vulkan_import_boundary
    COMMAND test_imgui_vulkan_import_boundary
)
set_tests_properties(test_imgui_vulkan_import_boundary PROPERTIES
    LABELS "imgui;linkage;logic;vulkan"
)

add_test(
    NAME test_imgui_vulkan_import_boundary_no_qt
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/check_imgui_binary_no_qt.py
            $<TARGET_FILE:test_imgui_vulkan_import_boundary>
)
set_tests_properties(test_imgui_vulkan_import_boundary_no_qt PROPERTIES
    LABELS "imgui;linkage;logic;vulkan"
    SKIP_RETURN_CODE 77
)

add_test(
    NAME test_live_playback_lag_probe
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/live_playback_lag_probe.py
            --seconds 2
            --allow-not-playing
)
set_tests_properties(test_live_playback_lag_probe PROPERTIES
    LABELS "temporal;live;gpu-hw"
    SKIP_RETURN_CODE 77
)

add_test(
    NAME test_live_playback_lag_probe_logic
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/test_live_playback_lag_probe.py
)
set_tests_properties(test_live_playback_lag_probe_logic PROPERTIES
    LABELS "temporal;logic"
)

add_test(
    NAME test_imgui_binary_no_qt
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/check_imgui_binary_no_qt.py
            ${CMAKE_CURRENT_BINARY_DIR}/../jcut_imgui
)
set_tests_properties(test_imgui_binary_no_qt PROPERTIES
    LABELS "imgui;linkage;logic"
    SKIP_RETURN_CODE 77
)

add_test(
    NAME test_imgui_renderer_plugin_no_qt
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/check_imgui_binary_no_qt.py
            $<TARGET_FILE:jcut_imgui_gpu_renderer>
)
set_tests_properties(test_imgui_renderer_plugin_no_qt PROPERTIES
    LABELS "imgui;linkage;logic;vulkan"
    SKIP_RETURN_CODE 77
)

add_test(
    NAME test_imgui_binary_no_qt_widgets
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/check_imgui_binary_no_qt.py
            --component Widgets
            $<TARGET_FILE:jcut_imgui>
)
set_tests_properties(test_imgui_binary_no_qt_widgets PROPERTIES
    LABELS "imgui;linkage;logic"
    SKIP_RETURN_CODE 77
)

add_test(
    NAME test_imgui_binary_no_qt_network
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/check_imgui_binary_no_qt.py
            --component Network
            $<TARGET_FILE:jcut_imgui>
)
set_tests_properties(test_imgui_binary_no_qt_network PROPERTIES
    LABELS "imgui;linkage;logic"
    SKIP_RETURN_CODE 77
)

add_test(
    NAME test_imgui_binary_no_qt_concurrent
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/check_imgui_binary_no_qt.py
            --component Concurrent
            $<TARGET_FILE:jcut_imgui>
)
set_tests_properties(test_imgui_binary_no_qt_concurrent PROPERTIES
    LABELS "imgui;linkage;logic"
    SKIP_RETURN_CODE 77
)

add_test(
    NAME test_sam3_resume
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/test_sam3_resume.py
)

add_test(
    NAME test_jcut_frame_index_map
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/test_jcut_frame_index_map.py
)
set_tests_properties(test_jcut_frame_index_map PROPERTIES
    LABELS "logic;sam3;temporal"
    ENVIRONMENT "PYTHONPATH=${CMAKE_CURRENT_SOURCE_DIR}/..:$ENV{PYTHONPATH}"
)
set_tests_properties(test_sam3_resume PROPERTIES
    LABELS "logic;sam3"
    ENVIRONMENT "PYTHONPATH=${CMAKE_CURRENT_SOURCE_DIR}/..:$ENV{PYTHONPATH}"
)

add_test(
    NAME test_progressive_edge_stretch_checkerboard
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/progressive_edge_stretch_checkerboard.py
            --out-dir
            ${CMAKE_CURRENT_BINARY_DIR}/progressive_edge_stretch_checkerboard
)
set_tests_properties(test_progressive_edge_stretch_checkerboard PROPERTIES
    LABELS "rendering;visual-oracle"
)

add_executable(test_imgui_standalone_render
    ${CMAKE_CURRENT_SOURCE_DIR}/test_imgui_standalone_render.cpp
)
target_link_libraries(test_imgui_standalone_render
    PRIVATE
        jcut_imgui_runtime
        Qt6::Test
)
target_compile_definitions(test_imgui_standalone_render
    PRIVATE
        JCUT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/.."
        JCUT_BINARY_DIR="${CMAKE_CURRENT_BINARY_DIR}/.."
        EDITOR_FFMPEG_PREFIX="${EDITOR_FFMPEG_PREFIX}"
)
jcut_force_bundled_ffmpeg_runtime(test_imgui_standalone_render)
add_test(NAME test_imgui_standalone_render COMMAND test_imgui_standalone_render)
set_tests_properties(test_imgui_standalone_render PROPERTIES
    LABELS "imgui;render;decode;gpu-soft"
    ENVIRONMENT "LD_LIBRARY_PATH=${EDITOR_FFMPEG_PREFIX}/lib:$ENV{LD_LIBRARY_PATH}"
)

add_executable(test_imgui_standalone_export
    ${CMAKE_CURRENT_SOURCE_DIR}/test_imgui_standalone_export.cpp
)
target_link_libraries(test_imgui_standalone_export
    PRIVATE
        jcut_imgui_standalone_runtime
        jcut_vulkan_hardware_frame_import_core
        Vulkan::Vulkan
        Qt6::Test
)
target_compile_definitions(test_imgui_standalone_export
    PRIVATE
        JCUT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/.."
        JCUT_BINARY_DIR="${CMAKE_CURRENT_BINARY_DIR}/.."
        EDITOR_FFMPEG_PREFIX="${EDITOR_FFMPEG_PREFIX}"
        JCUT_VULKAN_SHADER_DIR="${JCUT_VULKAN_SHADER_OUTPUT_DIR}"
)
jcut_force_bundled_ffmpeg_runtime(test_imgui_standalone_export)
add_test(NAME test_imgui_standalone_export COMMAND test_imgui_standalone_export)
set_tests_properties(test_imgui_standalone_export PROPERTIES
    LABELS "imgui;render;export;decode;gpu-soft"
    ENVIRONMENT "LD_LIBRARY_PATH=${EDITOR_FFMPEG_PREFIX}/lib:$ENV{LD_LIBRARY_PATH}"
)

add_test(
    NAME test_ui_smoke_harness_offscreen
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/ui_smoke_harness.py
            --offscreen
            --software-rendering
            --skip-build
)
set_tests_properties(test_ui_smoke_harness_offscreen PROPERTIES
    TIMEOUT 60
    LABELS "logic;decode"
    ENVIRONMENT "LD_LIBRARY_PATH=${EDITOR_FFMPEG_PREFIX}/lib:$ENV{LD_LIBRARY_PATH}"
    RESOURCE_LOCK jcut_offscreen_control_server
)

add_test(
    NAME test_ui_z_level_rest_harness_offscreen
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/ui_smoke_harness.py
            --offscreen
            --software-rendering
            --skip-build
            --exercise-ui-z-level
)
set_tests_properties(test_ui_z_level_rest_harness_offscreen PROPERTIES
    TIMEOUT 90
    LABELS "logic;ui"
    ENVIRONMENT "LD_LIBRARY_PATH=${EDITOR_FFMPEG_PREFIX}/lib:$ENV{LD_LIBRARY_PATH}"
    RESOURCE_LOCK jcut_offscreen_control_server
)

add_test(
    NAME test_speaker_flow_e2e_offscreen
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/ui_smoke_harness.py
            --offscreen
            --software-rendering
            --skip-build
            --exercise-generated-track-assignment
)
set_tests_properties(test_speaker_flow_e2e_offscreen PROPERTIES
    TIMEOUT 300
    LABELS "logic;decode"
    ENVIRONMENT "LD_LIBRARY_PATH=${EDITOR_FFMPEG_PREFIX}/lib:$ENV{LD_LIBRARY_PATH}"
    RESOURCE_LOCK jcut_offscreen_control_server
)

add_test(
    NAME test_rest_smoke_offscreen
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/rest_smoke_test.py
            --offscreen
            --software-rendering
            --skip-build
            --skip-restart
            --startup-timeout 30
            --play-timeout 25
            --advance-timeout 25
            --pause-timeout 10
            --monitor-seconds 2
)
set_tests_properties(test_rest_smoke_offscreen PROPERTIES
    TIMEOUT 90
    LABELS "logic;decode"
    ENVIRONMENT "LD_LIBRARY_PATH=${EDITOR_FFMPEG_PREFIX}/lib:$ENV{LD_LIBRARY_PATH}"
    RESOURCE_LOCK jcut_offscreen_control_server
)

add_test(
    NAME test_ui_responsiveness_budget_offscreen
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/rest_smoke_test.py
            --offscreen
            --software-rendering
            --skip-build
            --skip-restart
            --startup-timeout 30
            --play-timeout 25
            --advance-timeout 25
            --pause-timeout 10
            --monitor-seconds 6
            --poll-interval 0.2
            --profile-interval 1.0
            --stall-timeout 2.0
            --max-playhead-latency-ms 750
            --max-profile-latency-ms 1500
            --max-heartbeat-age-ms 1500
)
set_tests_properties(test_ui_responsiveness_budget_offscreen PROPERTIES
    TIMEOUT 120
    LABELS "logic;decode"
    ENVIRONMENT "LD_LIBRARY_PATH=${EDITOR_FFMPEG_PREFIX}/lib:$ENV{LD_LIBRARY_PATH}"
    RESOURCE_LOCK jcut_offscreen_control_server
)

add_test(
    NAME test_jtranslate_realtime_protocol
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/test_jtranslate_realtime_protocol.py
)
set_tests_properties(test_jtranslate_realtime_protocol PROPERTIES
    LABELS "jtranslate;logic"
    TIMEOUT 20
)

add_test(
    NAME test_jtranslate_realtime_backend
    COMMAND ${JCUT_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/test_jtranslate_realtime_backend.py
)
set_tests_properties(test_jtranslate_realtime_backend PROPERTIES
    LABELS "jtranslate;live;network;paid-api"
    SKIP_RETURN_CODE 77
    TIMEOUT 180
)

add_executable(facedetections_midpoint_detection_harness
    ${CMAKE_CURRENT_SOURCE_DIR}/facedetections_midpoint_detection_harness.cpp
)
target_link_libraries(facedetections_midpoint_detection_harness
    PRIVATE
        editor_test_support
)
target_compile_definitions(facedetections_midpoint_detection_harness
    PRIVATE
        JCUT_BINARY_DIR="${CMAKE_CURRENT_BINARY_DIR}/.."
        EDITOR_FFMPEG_PREFIX="${EDITOR_FFMPEG_PREFIX}"
)
jcut_force_bundled_ffmpeg_runtime(facedetections_midpoint_detection_harness)

add_executable(facedetections_track_coverage_harness
    ${CMAKE_CURRENT_SOURCE_DIR}/facedetections_track_coverage_harness.cpp
)
target_link_libraries(facedetections_track_coverage_harness
    PRIVATE
        editor_test_support
)
target_compile_definitions(facedetections_track_coverage_harness
    PRIVATE
        JCUT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/.."
        JCUT_BINARY_DIR="${CMAKE_CURRENT_BINARY_DIR}/.."
        EDITOR_FFMPEG_PREFIX="${EDITOR_FFMPEG_PREFIX}"
)
jcut_force_bundled_ffmpeg_runtime(facedetections_track_coverage_harness)
