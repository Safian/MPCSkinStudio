# SynthyBoy - MPC VST2 shell (headless).
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later

add_library(synthyboy_mpc MODULE
    synthyboy_mpc.cpp)

target_include_directories(synthyboy_mpc
    PRIVATE "${CMAKE_SOURCE_DIR}/core/include"
            "${MPC_SDK_DIR}/framework")

target_link_libraries(synthyboy_mpc PUBLIC synthyboy_core)
target_compile_features(synthyboy_mpc PUBLIC cxx_std_17)
set_target_properties(synthyboy_mpc PROPERTIES
    PREFIX ""
    OUTPUT_NAME "synthyboy_mpc"
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    C_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)

target_compile_options(synthyboy_mpc PRIVATE -Wall -Wextra -Wpedantic)

# Hardware generation visual policy for Q-Link framing:
#   auto: armv7/arm32 -> gen1 (frames enabled for 4-knob setups); aarch64/arm64 -> gen2 (frames compiled out); host -> gen1
#   gen1: force Gen 1 (factory-style bank frame and single unnumbered Q marker on 4-knob setups; zero numbered chips)
#   gen2: force Gen 2 (no bank frame, no Q marker, specific Q-frame drawing code compiled out)
set(SYNTHYBOY_MPC_UI_GEN "auto" CACHE STRING "MPC UI hardware generation policy for Q-Link framing (auto, gen1, gen2)")
set_property(CACHE SYNTHYBOY_MPC_UI_GEN PROPERTY STRINGS auto gen1 gen2)

if(SYNTHYBOY_MPC_UI_GEN STREQUAL "gen1")
    set(SYNTHYBOY_MPC_UI_GEN_N 1)
elseif(SYNTHYBOY_MPC_UI_GEN STREQUAL "gen2")
    set(SYNTHYBOY_MPC_UI_GEN_N 2)
elseif(SYNTHYBOY_MPC_UI_GEN STREQUAL "auto")
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)")
        set(SYNTHYBOY_MPC_UI_GEN_N 2)
    else()
        set(SYNTHYBOY_MPC_UI_GEN_N 1)
    endif()
else()
    message(FATAL_ERROR "SYNTHYBOY_MPC_UI_GEN must be auto, gen1, or gen2, not '${SYNTHYBOY_MPC_UI_GEN}'")
endif()

set(SYNTHYBOY_MPC_QFRAME_ENABLED_N 1)

target_compile_definitions(synthyboy_mpc PRIVATE
    SYNTHYBOY_MPC_UI_GEN=${SYNTHYBOY_MPC_UI_GEN_N}
    SYNTHYBOY_MPC_QFRAME_ENABLED=${SYNTHYBOY_MPC_QFRAME_ENABLED_N})

# Live filter curve on a free display plane: the module shell-mpc/overlay/ draws the response of Filter 1 on an overlay plane above the MPC's
# own UI, from a thread of its own, and shows it while the "Filter 1" tab of the overlay skin (skin/TUI.json) is on screen. It uses
# a display plane the MPC firmware does not offer to plugins. It is always built in (no option).
# No display constant of any model is compiled in: the CRTC, the planes, the panel, the refresh and the rotation are found at run time (shell-mpc/overlay/discovery.h).
# The plugin has ONE more display-only parameter after the pad pressure parameters, "Overlay Instance" (which plugin instance's page is on screen: several instances); the display thread
# reports it to the host.
# The developer log (shell-mpc/kit/log.h, macro MPCKIT_DEV_LOG) and the files the plugin and its GPU helper write into /tmp for the developer (shell-mpc/write_files.h, macro SYNTHYBOY_MPC_WRITE_FILES).
# ON (default, today's behaviour: the device measurements need the status file): the log exists (every category off until /tmp/synthyboy-log.conf switches it on) and the files are written as before.
# OFF (the public release: scripts/build-mpc.sh --release): no log code, no log strings, no log thread; no report / probe / error files; the helper's output goes to /dev/null; the status file only while
# /tmp/synthyboy-overlay-status-on exists. docs/MPC.md "Logging in the plugin".
option(SYNTHYBOY_MPC_DEV_LOG "MPC shell: developer log and diagnostic files in /tmp (OFF for the public release)" OFF)
if(SYNTHYBOY_MPC_DEV_LOG)
    target_compile_definitions(synthyboy_mpc PRIVATE MPCKIT_DEV_LOG=1 SYNTHYBOY_MPC_WRITE_FILES=1)
else()
    target_compile_definitions(synthyboy_mpc PRIVATE MPCKIT_DEV_LOG=0 SYNTHYBOY_MPC_WRITE_FILES=0)
endif()

# The display thread reports the parameter 'Overlay Instance' to the host, so the plugin always links the thread library.
find_package(Threads REQUIRED)
target_link_libraries(synthyboy_mpc PRIVATE Threads::Threads)

# GPU drawing of the overlay in a helper process: the plugin starts the executable synthyboy-overlay-gpu (shell-mpc/overlay/gpu-helper/)
# when a view first needs to be shown, hands it the display descriptor and the scenes, and falls back to the CPU drawing whenever the helper is missing, fails or is switched off
# (/tmp/synthyboy-overlay-nogpu). AUTO (default) = ON for a cross build for ARM, else OFF; ON / OFF force it.
# The helper is linked against libc and libdl only (it opens the firmware's EGL / GBM / GLES libraries at run time), so the build needs nothing but the cross compiler.
set(SYNTHYBOY_MPC_OVERLAY_GPU "AUTO" CACHE STRING "MPC shell overlay: GPU drawing in a helper process (AUTO, ON, OFF)")
set_property(CACHE SYNTHYBOY_MPC_OVERLAY_GPU PROPERTY STRINGS AUTO ON OFF)
set(SYNTHYBOY_MPC_OVERLAY_GPU_ACTIVE OFF)
if(SYNTHYBOY_MPC_OVERLAY_GPU STREQUAL "AUTO")
    if(CMAKE_CROSSCOMPILING AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm|aarch64)")
        set(SYNTHYBOY_MPC_OVERLAY_GPU_ACTIVE ON)
    endif()
elseif(SYNTHYBOY_MPC_OVERLAY_GPU)
    set(SYNTHYBOY_MPC_OVERLAY_GPU_ACTIVE ON)
endif()
if(SYNTHYBOY_MPC_OVERLAY_GPU_ACTIVE)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        message(FATAL_ERROR "SYNTHYBOY_MPC_OVERLAY_GPU needs a Linux target (DRM, dlopen)")
    endif()
    set(SYNTHYBOY_MPC_OVERLAY_GPU_FRAME_MS 33.3 CACHE STRING "MPC shell overlay GPU path: milliseconds between two scenes handed to the helper (33.3 = 30 a second, 16.7 = 60)")
    if(NOT SYNTHYBOY_MPC_OVERLAY_GPU_FRAME_MS MATCHES "^[0-9]+(\\.[0-9]+)?$" OR SYNTHYBOY_MPC_OVERLAY_GPU_FRAME_MS LESS 8 OR SYNTHYBOY_MPC_OVERLAY_GPU_FRAME_MS GREATER 200)
        message(FATAL_ERROR "SYNTHYBOY_MPC_OVERLAY_GPU_FRAME_MS must be a number from 8 to 200, not '${SYNTHYBOY_MPC_OVERLAY_GPU_FRAME_MS}'")
    endif()
    target_compile_definitions(synthyboy_mpc PRIVATE SYNTHYBOY_MPC_OVERLAY_GPU=1 SYNTHYBOY_MPC_OVERLAY_GPU_FRAME_MS=${SYNTHYBOY_MPC_OVERLAY_GPU_FRAME_MS})
    target_link_libraries(synthyboy_mpc PRIVATE ${CMAKE_DL_LIBS})
    add_subdirectory(overlay/gpu-helper)
endif()

# macOS: use export list + dead_strip to remove unreferenced symbols
# Mach-O symbols have a leading underscore
if(APPLE)
    set(EXPORT_LIST "${CMAKE_CURRENT_BINARY_DIR}/mpc_exports.txt")
    file(WRITE ${EXPORT_LIST} "_VSTPluginMain\n")
    target_link_options(synthyboy_mpc PRIVATE
        "-Wl,-exported_symbols_list,${EXPORT_LIST}"
        "-Wl,-dead_strip")
endif()

# Linux: use version script + exclude-libs (no leading underscore).
# The ARM build for the MPC is made with GCC (scripts/build-mpc.sh, both architectures);
# --exclude-libs,ALL is not understood by zig's linker, and a zig-built module crashed at host exit on the device.
if(UNIX AND NOT APPLE)
    set(VERSION_SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/mpc_exports.map")
    file(WRITE ${VERSION_SCRIPT} "{
        global: VSTPluginMain;
        local: *;
    };")
    target_link_options(synthyboy_mpc PRIVATE
        "-Wl,--version-script,${VERSION_SCRIPT}"
        "-Wl,--exclude-libs,ALL"
        "-Wl,--gc-sections"
        "-Wl,--as-needed"
        "-static-libstdc++"
        "-static-libgcc")
endif()

# Stage plugin.json and Content/{colors,sizes}.json where pluginFolderFor / contentDirFor look for them.
function(synthyboy_stage_theme_package PKG_DIR TARGET_NAME)
    set(_manifest "${PKG_DIR}/plugin.json")
    set(_colors "${PKG_DIR}/Content/colors.json")
    set(_sizes "${PKG_DIR}/Content/sizes.json")
    add_custom_command(
        OUTPUT "${_manifest}" "${_colors}" "${_sizes}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${PKG_DIR}/Content"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/mpc-package/plugin.json" "${_manifest}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/components/colors.json" "${_colors}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/components/sizes.json" "${_sizes}"
        DEPENDS
            "${CMAKE_SOURCE_DIR}/mpc-package/plugin.json"
            "${CMAKE_SOURCE_DIR}/components/colors.json"
            "${CMAKE_SOURCE_DIR}/components/sizes.json"
        COMMENT "Staging plugin.json and Content/{colors,sizes}.json into ${PKG_DIR}"
        VERBATIM)
    add_custom_target(${TARGET_NAME} DEPENDS "${_manifest}" "${_colors}" "${_sizes}")
endfunction()

# Stage the native test package and register host utilities.
if(NOT CMAKE_CROSSCOMPILING)
    synthyboy_stage_theme_package("${CMAKE_CURRENT_BINARY_DIR}" synthyboy_mpc_theme_stage)
    add_dependencies(synthyboy_mpc synthyboy_mpc_theme_stage)

    # loads a program or a chunk into the built plugin and prints every parameter (the check of the Sounds-browser files); run by hand
    add_executable(chunk_load_host EXCLUDE_FROM_ALL tests/chunk_load_host.cpp)
    target_include_directories(chunk_load_host PRIVATE
        "${CMAKE_SOURCE_DIR}/core/include"
        "${MPC_SDK_DIR}/framework"
        "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(chunk_load_host PRIVATE synthyboy_core ${CMAKE_DL_LIBS})   # host_param_map.h reads the parameter table
    target_compile_features(chunk_load_host PRIVATE cxx_std_17)
    target_compile_options(chunk_load_host PRIVATE -Wall -Wextra)

    add_executable(mixer_stereo_host tests/mixer_stereo_host.cpp)
    target_include_directories(mixer_stereo_host PRIVATE "${MPC_SDK_DIR}/framework")
    target_link_libraries(mixer_stereo_host PRIVATE synthyboy_core Threads::Threads ${CMAKE_DL_LIBS})
    target_compile_features(mixer_stereo_host PRIVATE cxx_std_17)
    add_test(NAME mixer_stereo_host COMMAND mixer_stereo_host)

    add_executable(filter_style_display_host tests/filter_style_display_host.cpp)
    target_include_directories(filter_style_display_host PRIVATE "${MPC_SDK_DIR}/framework")
    target_link_libraries(filter_style_display_host PRIVATE synthyboy_core Threads::Threads ${CMAKE_DL_LIBS})
    target_compile_features(filter_style_display_host PRIVATE cxx_std_17)
    add_test(NAME filter_style_display_host COMMAND filter_style_display_host)

    add_executable(mixer_binding_host overlay/tests/mixer_binding_host.cpp)
    target_include_directories(mixer_binding_host PRIVATE
        "${CMAKE_SOURCE_DIR}/core/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/overlay"
        "${CMAKE_CURRENT_SOURCE_DIR}/ui")
    target_link_libraries(mixer_binding_host PRIVATE synthyboy_core Threads::Threads)
    target_compile_features(mixer_binding_host PRIVATE cxx_std_17)
    target_compile_options(mixer_binding_host PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_definitions(mixer_binding_host PRIVATE SYNTHYBOY_REPO_ROOT="${CMAKE_SOURCE_DIR}")

    add_executable(q_router_review_host tests/q_router_review_host.cpp)
    target_include_directories(q_router_review_host PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(q_router_review_host PRIVATE Threads::Threads)
    target_compile_features(q_router_review_host PRIVATE cxx_std_17)
    target_compile_options(q_router_review_host PRIVATE -Wall -Wextra)
    add_test(NAME q_router_review_host COMMAND q_router_review_host)

    add_executable(q_step_rule_host tests/q_step_rule_host.cpp)
    target_include_directories(q_step_rule_host PRIVATE "${CMAKE_SOURCE_DIR}/core/include" "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(q_step_rule_host PRIVATE synthyboy_core Threads::Threads)
    target_compile_features(q_step_rule_host PRIVATE cxx_std_17)
    add_test(NAME q_step_rule_host COMMAND q_step_rule_host)

    add_executable(ui_time_ruler_host ui/tests/ui_time_ruler_host.cpp)
    target_include_directories(ui_time_ruler_host PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/ui")
    target_compile_features(ui_time_ruler_host PRIVATE cxx_std_17)
    target_compile_options(ui_time_ruler_host PRIVATE -Wall -Wextra -Wpedantic)

    # The NOTE / VELO curve editor (ui/scalar_curve_editor.h, overlay/scalar_curve_ui.h): component, page logic, content round trip against the engine's own evaluation

    add_test(NAME ui_time_ruler_host COMMAND ui_time_ruler_host)

    add_test(NAME mixer_binding_host COMMAND mixer_binding_host)

    # Robustness review: the host tests that reproduced the findings; they pass now and are registered.
    add_executable(safe_file_host tests/safe_file_host.cpp)
    target_include_directories(safe_file_host PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(safe_file_host PRIVATE Threads::Threads)
    target_compile_features(safe_file_host PRIVATE cxx_std_17)
    target_compile_options(safe_file_host PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME safe_file_host COMMAND safe_file_host)

    add_executable(host_popup_close_host tests/host_popup_close_host.cpp)
    target_include_directories(host_popup_close_host PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(host_popup_close_host PRIVATE Threads::Threads)
    target_compile_features(host_popup_close_host PRIVATE cxx_std_17)
    target_compile_options(host_popup_close_host PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME host_popup_close_host COMMAND host_popup_close_host)

    add_executable(host_strings_host tests/host_strings_host.cpp)
    target_include_directories(host_strings_host PRIVATE "${CMAKE_SOURCE_DIR}/core/include" "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(host_strings_host PRIVATE synthyboy_core Threads::Threads)
    target_compile_features(host_strings_host PRIVATE cxx_std_17)
    target_compile_options(host_strings_host PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME host_strings_host COMMAND host_strings_host)

    add_executable(preset_index_host tests/preset_index_host.cpp)
    target_include_directories(preset_index_host PRIVATE "${CMAKE_SOURCE_DIR}/core/include" "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(preset_index_host PRIVATE synthyboy_core Threads::Threads)
    target_compile_features(preset_index_host PRIVATE cxx_std_17)
    target_compile_options(preset_index_host PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME preset_index_host COMMAND preset_index_host "${CMAKE_SOURCE_DIR}/content/presets")

    add_executable(poll_guard_host tests/poll_guard_host.cpp)
    target_include_directories(poll_guard_host PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(poll_guard_host PRIVATE Threads::Threads)
    target_compile_features(poll_guard_host PRIVATE cxx_std_17)
    target_compile_options(poll_guard_host PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME poll_guard_host COMMAND poll_guard_host)

    # The kit's display thread (kit/display_thread.h): the features in order, guarded, ready gating, stop. Logic only, no plugin needed.
    add_executable(display_thread_host tests/display_thread_host.cpp)
    target_include_directories(display_thread_host PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(display_thread_host PRIVATE Threads::Threads)
    target_compile_features(display_thread_host PRIVATE cxx_std_17)
    target_compile_options(display_thread_host PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME display_thread_host COMMAND display_thread_host)

    add_executable(external_matrix_host tests/external_matrix_host.cpp)
    target_include_directories(external_matrix_host PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(external_matrix_host PRIVATE synthyboy_core Threads::Threads)
    target_compile_features(external_matrix_host PRIVATE cxx_std_17)
    target_compile_options(external_matrix_host PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME external_matrix_host COMMAND external_matrix_host)

    add_executable(performance_debug_host tests/performance_debug_host.cpp)
    target_include_directories(performance_debug_host PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(performance_debug_host PRIVATE Threads::Threads)
    target_compile_features(performance_debug_host PRIVATE cxx_std_17)
    target_compile_options(performance_debug_host PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME performance_debug_host COMMAND performance_debug_host)

    # Native choice lists (native_choice_list.h and PluginInstance choiceListPoll / applyChoiceSelection): opener debounce, paged session, two-level WARP list apply.
    add_executable(choice_list_host tests/choice_list_host.cpp)
    target_include_directories(choice_list_host PRIVATE
        "${MPC_SDK_DIR}/framework"
        "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(choice_list_host PRIVATE synthyboy_core Threads::Threads ${CMAKE_DL_LIBS})
    target_compile_features(choice_list_host PRIVATE cxx_std_17)
    target_compile_options(choice_list_host PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME choice_list_host COMMAND choice_list_host)

    # Start-up work once per process or off the host's thread: readout targets, Play presentation poll, default writes, preset index parse.
    add_executable(startup_once_host tests/startup_once_host.cpp)
    target_include_directories(startup_once_host PRIVATE
        "${MPC_SDK_DIR}/framework"
        "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(startup_once_host PRIVATE synthyboy_core Threads::Threads ${CMAKE_DL_LIBS})
    target_compile_features(startup_once_host PRIVATE cxx_std_17)
    target_compile_options(startup_once_host PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME startup_once_host COMMAND startup_once_host "${CMAKE_SOURCE_DIR}/content/presets")

    # The LFO page's header dropdowns (WAVEFORM, MODE, DIRECTION): the opener write through the plugin opens the list.
    add_executable(lfo_choice_list_host tests/lfo_choice_list_host.cpp)
    target_include_directories(lfo_choice_list_host PRIVATE
        "${MPC_SDK_DIR}/framework"
        "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(lfo_choice_list_host PRIVATE synthyboy_core Threads::Threads ${CMAKE_DL_LIBS})
    target_compile_features(lfo_choice_list_host PRIVATE cxx_std_17)
    target_compile_options(lfo_choice_list_host PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME lfo_choice_list_host COMMAND lfo_choice_list_host)

    # The ONE retargeted native FX header (fxheader::): VST properties, values, display strings, panel choice lists, read-only cache, cold pre-population.
    add_executable(fx_panel_props_host tests/fx_panel_props_host.cpp)
    target_include_directories(fx_panel_props_host PRIVATE
        "${MPC_SDK_DIR}/framework"
        "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(fx_panel_props_host PRIVATE synthyboy_core Threads::Threads ${CMAKE_DL_LIBS})
    target_compile_features(fx_panel_props_host PRIVATE cxx_std_17)
    target_compile_options(fx_panel_props_host PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME fx_panel_props_host COMMAND fx_panel_props_host)

    # Internal id layout and host list of the shell (host_param_map.h): engine parameter id == table index, then the shell blocks; the host list is host_list.inc.
    add_executable(host_index_map_host tests/host_index_map_host.cpp)
    target_include_directories(host_index_map_host PRIVATE
        "${MPC_SDK_DIR}/framework"
        "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(host_index_map_host PRIVATE synthyboy_core Threads::Threads ${CMAKE_DL_LIBS})
    target_compile_features(host_index_map_host PRIVATE cxx_std_17)
    target_compile_options(host_index_map_host PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME host_index_map_host COMMAND host_index_map_host)

    # The start-up record and the developer log (kit/log.h): logic only, no plugin needed.
    foreach(t startup_timing_host log_host log_off_host log_rt_host)
        add_executable(${t} tests/${t}.cpp)
        target_include_directories(${t} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
        target_link_libraries(${t} PRIVATE Threads::Threads)
        target_compile_features(${t} PRIVATE cxx_std_17)
        target_compile_options(${t} PRIVATE -Wall -Wextra -Wpedantic)
        add_test(NAME ${t} COMMAND ${t})
    endforeach()

    add_executable(stroke_strip_host tests/stroke_strip_host.cpp)
    target_include_directories(stroke_strip_host PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/overlay")
    target_link_libraries(stroke_strip_host PRIVATE Threads::Threads)
    target_compile_features(stroke_strip_host PRIVATE cxx_std_17)
    target_compile_options(stroke_strip_host PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME stroke_strip_host COMMAND stroke_strip_host)

    add_executable(close_hang_host tests/close_hang_host.cpp)
    target_include_directories(close_hang_host PRIVATE "${MPC_SDK_DIR}/framework" "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(close_hang_host PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
    target_compile_features(close_hang_host PRIVATE cxx_std_17)
    target_compile_options(close_hang_host PRIVATE -Wall -Wextra)
    add_test(NAME close_hang_host COMMAND close_hang_host $<TARGET_FILE:synthyboy_mpc>)

    add_executable(controller_review_host overlay/tests/controller_review_host.cpp)
    target_include_directories(controller_review_host PRIVATE
        "${CMAKE_SOURCE_DIR}/core/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/overlay"
        "${CMAKE_CURRENT_SOURCE_DIR}/ui")
    target_link_libraries(controller_review_host PRIVATE synthyboy_core Threads::Threads)
    target_compile_features(controller_review_host PRIVATE cxx_std_17)
    target_compile_options(controller_review_host PRIVATE -Wall -Wextra)
    target_compile_definitions(controller_review_host PRIVATE SYNTHYBOY_REPO_ROOT="${CMAKE_SOURCE_DIR}")

    add_executable(chunk_review_host tests/chunk_review_host.cpp)
    target_include_directories(chunk_review_host PRIVATE
        "${CMAKE_SOURCE_DIR}/core/include"
        "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(chunk_review_host PRIVATE synthyboy_core Threads::Threads)
    target_compile_features(chunk_review_host PRIVATE cxx_std_17)
    target_compile_options(chunk_review_host PRIVATE -Wall -Wextra)

    add_test(NAME chunk_review_host COMMAND chunk_review_host)
    add_test(NAME controller_review_host COMMAND controller_review_host)

    # The quality profile per device (device_profile.h): the profile texts, the device table, the overrides
    add_executable(device_profile_host tests/device_profile_host.cpp)
    target_include_directories(device_profile_host PRIVATE "${CMAKE_SOURCE_DIR}/core/include")
    target_compile_features(device_profile_host PRIVATE cxx_std_17)
    target_compile_options(device_profile_host PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME device_profile_host COMMAND device_profile_host)

    # Every ctest entry that loads the dev-log plugin writes its own log file (MPCKIT_LOG_FILE, kit/log.h) and its own profile report instead of the fixed /tmp paths,
    # so the entries (and a second ctest run on the machine) do not share a file.
    foreach(plugin_test close_hang_host)
        set_tests_properties(${plugin_test} PROPERTIES ENVIRONMENT
            "MPCKIT_LOG_FILE=${CMAKE_CURRENT_BINARY_DIR}/${plugin_test}.dev.log;SYNTHYBOY_MPC_PROFILE_REPORT=${CMAKE_CURRENT_BINARY_DIR}/${plugin_test}.profile.txt")
    endforeach()

    # The overlay host tests (shell-mpc/overlay/tests/*_host.cpp): header-level logic with fakes, no plugin, per-process temp paths (mkdtemp) and a fake clock where time matters.
    # accept.py runs the same sources under the sanitizers (its asan / tsan trees); these entries are the plain build, parallel safe, built by the default target.
    # (mixer_binding_host and controller_review_host are registered above with their own options.)
    foreach(t cell_cache_host cell_plan_host curve_host display_host geometry_render_host gpu_backend_host gpu_clock_host guard_state_host layer_block_host
              lfo_layout_host osc_layout_host osc_wave_handoff_host page_detector_host panel_key_host qlink_panel_host qlink_setting_host rest_bake_host rest_keeper_host
              sdf_faces_host stacking_host standby_host touch_host views_host)
        add_executable(${t} overlay/tests/${t}.cpp)
        target_include_directories(${t} PRIVATE
            "${CMAKE_SOURCE_DIR}/core/include"
            "${CMAKE_SOURCE_DIR}/core/filters-extra/include"
            "${CMAKE_SOURCE_DIR}/core/shapes/include"
            "${CMAKE_CURRENT_SOURCE_DIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/overlay"
            "${CMAKE_CURRENT_SOURCE_DIR}/ui")
        target_link_libraries(${t} PRIVATE synthyboy_core Threads::Threads)
        target_compile_features(${t} PRIVATE cxx_std_17)
        target_compile_options(${t} PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_definitions(${t} PRIVATE SYNTHYBOY_REPO_ROOT="${CMAKE_SOURCE_DIR}")
        add_test(NAME ${t} COMMAND ${t})
    endforeach()
    target_compile_definitions(page_detector_host PRIVATE QLINK_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/overlay/tests/fixtures/qlink_panel_fixtures.bin")
    # more than about 5 s alone (21 s measured): label slow, not serial (it measures no performance)
    set_property(TEST qlink_panel_host APPEND PROPERTY LABELS slow)
    target_compile_definitions(touch_host PRIVATE TOUCH_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/overlay/tests/fixtures/key61-touch-capture-arm32.bin")
    target_compile_definitions(standby_host PRIVATE STANDBY_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/overlay/tests/fixtures/standby_fixtures.bin")

    # Runtime theme token loader and minimal JSON parser (ui/theme_json.h, ui/theme_loader.h)
    add_executable(theme_loader_host tests/theme_loader_host.cpp)
    target_include_directories(theme_loader_host PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/ui")
    target_compile_features(theme_loader_host PRIVATE cxx_std_17)
    target_compile_options(theme_loader_host PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_definitions(theme_loader_host PRIVATE SYNTHYBOY_REPO_ROOT="${CMAKE_SOURCE_DIR}")
    add_test(NAME theme_loader_host COMMAND theme_loader_host)

    # a program change (effSetProgram) makes no audioMasterUpdateDisplay; a page switch and a chunk restore keep theirs (real-time settle waits: about 45 s)
    add_executable(program_change_refresh_host tests/program_change_refresh_host.cpp)
    target_include_directories(program_change_refresh_host PRIVATE
        "${MPC_SDK_DIR}/framework"
        "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(program_change_refresh_host PRIVATE synthyboy_core Threads::Threads ${CMAKE_DL_LIBS})
    target_compile_features(program_change_refresh_host PRIVATE cxx_std_17)
    target_compile_options(program_change_refresh_host PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_definitions(program_change_refresh_host PRIVATE SYNTHYBOY_REPO_ROOT="${CMAKE_SOURCE_DIR}")
    add_test(NAME program_change_refresh_host COMMAND program_change_refresh_host)

    # The Osc A..D header name follows the table on every path (Q-Link, touch list, host automation, type, preset): the plugin asks the host to re-read the display text and writes the osc_source_label_* status lines.
    add_executable(osc_source_label_host tests/osc_source_label_host.cpp)
    target_include_directories(osc_source_label_host PRIVATE
        "${MPC_SDK_DIR}/framework"
        "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(osc_source_label_host PRIVATE synthyboy_core Threads::Threads ${CMAKE_DL_LIBS})
    target_compile_features(osc_source_label_host PRIVATE cxx_std_17)
    target_compile_options(osc_source_label_host PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_definitions(osc_source_label_host PRIVATE SYNTHYBOY_REPO_ROOT="${CMAKE_SOURCE_DIR}")
    add_test(NAME osc_source_label_host COMMAND osc_source_label_host)

    # The slot detail page of the Mod tab shows the names of its Source, Target and Aux Source fields.
    add_executable(mod_detail_display_host tests/mod_detail_display_host.cpp)
    target_include_directories(mod_detail_display_host PRIVATE
        "${MPC_SDK_DIR}/framework"
        "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(mod_detail_display_host PRIVATE synthyboy_core Threads::Threads ${CMAKE_DL_LIBS})
    target_compile_features(mod_detail_display_host PRIVATE cxx_std_17)
    target_compile_options(mod_detail_display_host PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_definitions(mod_detail_display_host PRIVATE SYNTHYBOY_REPO_ROOT="${CMAKE_SOURCE_DIR}")
    add_test(NAME mod_detail_display_host COMMAND mod_detail_display_host)

    # The host write of a native UI handle: every offset of the native UI bank belongs to exactly one writer range, each writer has its handler.
    add_executable(native_param_dispatch_host tests/native_param_dispatch_host.cpp)
    target_include_directories(native_param_dispatch_host PRIVATE
        "${MPC_SDK_DIR}/framework"
        "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(native_param_dispatch_host PRIVATE synthyboy_core Threads::Threads ${CMAKE_DL_LIBS})
    target_compile_features(native_param_dispatch_host PRIVATE cxx_std_17)
    target_compile_options(native_param_dispatch_host PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_definitions(native_param_dispatch_host PRIVATE SYNTHYBOY_REPO_ROOT="${CMAKE_SOURCE_DIR}")
    add_test(NAME native_param_dispatch_host COMMAND native_param_dispatch_host)

    # programs_host (factory presets as VST programs): the plugin inside staged plugin folders (stage_programs_packages.cmake), built by the default target like the other *_host tests.
    # a program change makes no audioMasterUpdateDisplay.
    add_executable(programs_host tests/programs_host.cpp)
    target_include_directories(programs_host PRIVATE
        "${CMAKE_SOURCE_DIR}/core/include"
        "${MPC_SDK_DIR}/framework"
        "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(programs_host PRIVATE synthyboy_core Threads::Threads ${CMAKE_DL_LIBS})
    target_compile_features(programs_host PRIVATE cxx_std_17)
    target_compile_options(programs_host PRIVATE -Wall -Wextra)
    set(PROGRAMS_PKG_DIR "${CMAKE_CURRENT_BINARY_DIR}/programs_packages")
    add_custom_target(programs_host_packages ALL
        COMMAND ${CMAKE_COMMAND} -DLIB=$<TARGET_FILE:synthyboy_mpc> -DSRC=${CMAKE_SOURCE_DIR} -DDIR=${PROGRAMS_PKG_DIR} -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/stage_programs_packages.cmake"
        DEPENDS synthyboy_mpc "${CMAKE_SOURCE_DIR}/components/colors.json" "${CMAKE_SOURCE_DIR}/components/sizes.json"
        COMMENT "Staging the plugin packages of programs_host"
        VERBATIM)
    add_dependencies(programs_host programs_host_packages)
    set(_pk "Safian - VST - SynthyBoy")
    add_test(NAME programs_host COMMAND programs_host
        "${PROGRAMS_PKG_DIR}/with-presets/${_pk}/VST/$<TARGET_FILE_NAME:synthyboy_mpc>" "${CMAKE_SOURCE_DIR}/content/presets"
        "${PROGRAMS_PKG_DIR}/fewer-presets/${_pk}/VST/$<TARGET_FILE_NAME:synthyboy_mpc>" "${PROGRAMS_PKG_DIR}/fewer-presets/${_pk}/Content/presets")
    add_test(NAME programs_host_no_presets COMMAND programs_host
        "${PROGRAMS_PKG_DIR}/no-presets/${_pk}/VST/$<TARGET_FILE_NAME:synthyboy_mpc>" none)
    foreach(plugin_test programs_host programs_host_no_presets)
        set_tests_properties(${plugin_test} PROPERTIES ENVIRONMENT
            "MPCKIT_LOG_FILE=${CMAKE_CURRENT_BINARY_DIR}/${plugin_test}.dev.log;SYNTHYBOY_MPC_PROFILE_REPORT=${CMAKE_CURRENT_BINARY_DIR}/${plugin_test}.profile.txt")
    endforeach()

    # docs/dsp-knowledge/host-parameters.md (one row per host parameter: index, name, block, users) is current, and no parameter on the host list lacks a user
    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_EXECUTABLE)
        add_test(NAME host_parameters_doc COMMAND ${Python3_EXECUTABLE} "${CMAKE_SOURCE_DIR}/tools/host-param-map/host_param_map.py" doc --check
            --plugin "${PROGRAMS_PKG_DIR}/with-presets/${_pk}/VST/$<TARGET_FILE_NAME:synthyboy_mpc>")
        set_tests_properties(host_parameters_doc PROPERTIES ENVIRONMENT "MPC_SDK_DIR=${MPC_SDK_DIR};MPCKIT_LOG_FILE=${CMAKE_CURRENT_BINARY_DIR}/host_parameters_doc.dev.log")
    endif()

    # a program change never builds content on the host's thread: the audible state follows when a job has built it (a gate in the job holds the swap)
    add_executable(program_change_content_host tests/program_change_content_host.cpp)
    target_include_directories(program_change_content_host PRIVATE
        "${MPC_SDK_DIR}/framework"
        "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(program_change_content_host PRIVATE synthyboy_core Threads::Threads ${CMAKE_DL_LIBS})
    target_compile_features(program_change_content_host PRIVATE cxx_std_17)
    target_compile_options(program_change_content_host PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_definitions(program_change_content_host PRIVATE SYNTHYBOY_REPO_ROOT="${CMAKE_SOURCE_DIR}")
    add_test(NAME program_change_content_host COMMAND program_change_content_host)

endif()

