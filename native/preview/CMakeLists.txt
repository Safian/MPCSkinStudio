# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
# Link the renderer's model and filter-response code. Audio playback and its
# device-specific file and threading code are outside the desktop preview.
set(core "${PROJECT_SOURCE_DIR}/core")
add_executable(synthyboy_skin_preview
    gpu_preview.cpp
    "${core}/src/number.cpp"
    "${core}/src/params.cpp"
    "${core}/src/param_table.cpp"
    "${core}/src/modulation.cpp"
    "${core}/src/state.cpp"
    "${core}/src/content_state.cpp"
    "${core}/src/filter_response.cpp"
    "${core}/src/lfo_display.cpp"
    "${core}/shapes/src/shape.cpp"
    "${core}/engine/voice/param_index.cpp"
    "${core}/filters-extra/src/filter.cpp"
    "${core}/filters-extra/src/filter_types.cpp"
    "${core}/wavetable-edit/src/fft.cpp")
target_include_directories(synthyboy_skin_preview PRIVATE
    "${core}/include" "${core}/engine" "${core}/filters-extra/include"
    "${core}/shapes/include" "${core}/spectral/include" "${core}/fx-extra-a/include"
    "${core}/granular/include" "${core}/multisample/include" "${core}/sample-osc/include")
target_compile_features(synthyboy_skin_preview PRIVATE cxx_std_17)
