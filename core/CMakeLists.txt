# SynthyBoy - core library (engine interface, parameters, state, engine) and its tests.
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later

add_library(synthyboy_core STATIC
    src/number.cpp
    src/params.cpp
    src/param_table.cpp
    src/modulation.cpp
    src/fx_types.cpp
    src/fx_rack.cpp
    src/state.cpp
    src/content_state.cpp
    src/sha256.cpp
    src/preset.cpp
    src/content_pack.cpp
    src/content_store.cpp
    src/flac_decode.cpp
    src/user_content.cpp
    src/wavetable_file.cpp
    src/wavetable_catalogue.cpp
    src/filter_response.cpp
    src/lfo_display.cpp
    src/env_display.cpp
    src/osc_cycle.cpp
    src/content_decode.cpp
    src/wave_convert.cpp
    engine/synth_engine.cpp
    engine/synth_engine_content.cpp
    engine/synth_engine_params.cpp
    engine/synth_engine_readout.cpp
    engine/synth_engine_sequencers.cpp
    engine/synth_engine_voice_resources.cpp
    engine/synth_engine_voices.cpp
    engine/engine_support.cpp
    engine/fx/fx_budget.cpp
    engine/fx/fx_chain.cpp
    engine/fx/fx_modules.cpp
    engine/fx/fx_makeup.cpp
    engine/osc/wavetable_bank.cpp
    engine/osc/cache_file.cpp
    engine/osc/wavetable_registry.cpp
    engine/osc/morph.cpp
    engine/osc/content_set.cpp
    engine/osc/lib_osc.cpp
    engine/matrix/mod_matrix.cpp
    engine/voice/param_index.cpp
    engine/voice/voice.cpp
    engine/dsp/section_timing.cpp)

target_include_directories(synthyboy_core
    PUBLIC  "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src"
            "${CMAKE_CURRENT_SOURCE_DIR}/engine")

option(SYNTHYBOY_SECTION_TIMING "Development only: time engine sections (benchmark or MPC diagnostics)" OFF)
if(SYNTHYBOY_SECTION_TIMING)
    target_compile_definitions(synthyboy_core PUBLIC SB_SECTION_TIMING=1) # public: the engine headers that the tests include must be the same code
endif()

target_compile_features(synthyboy_core PUBLIC cxx_std_17)
set_target_properties(synthyboy_core PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_EXTENSIONS OFF)

target_compile_options(synthyboy_core PRIVATE -Wall -Wextra -Wpedantic -ffp-contract=off)

if(SYNTHYBOY_BUILD_TESTS)
    include("${PROJECT_SOURCE_DIR}/core/tests/register_test.cmake")
endif()

add_subdirectory(tuning)
add_subdirectory(formula)
add_subdirectory(filters-extra)
add_subdirectory(wavetable-edit)
add_subdirectory(shapes)
# the custom LFO shapes and the velocity / note curves are evaluated with the shapes package
target_link_libraries(synthyboy_core PUBLIC synthyboy_shapes) # PUBLIC: the overlay previews custom LFO shapes with the same evaluator

if(SYNTHYBOY_BUILD_TESTS)
    add_subdirectory(tests)
endif()

# Packages with their own CMake (after the tests: they use synthyboy_add_test)
add_subdirectory(fx-extra-a)
add_subdirectory(fx-extra-b)

add_subdirectory(sample-osc)
add_subdirectory(granular)
add_subdirectory(spectral)
add_subdirectory(multisample)
# the user content library decodes WAV files with the sample oscillator's reader
target_link_libraries(synthyboy_core PUBLIC synthyboy_sampleosc synthyboy_granular synthyboy_spectral synthyboy_multisample)
# the engine runs Hyper/Dimension and Utility of fx-extra-a and Bode and Convolve of fx-extra-b in its effect chain
target_link_libraries(synthyboy_core PUBLIC synthyboy_fx_extra_a synthyboy_fx_extra_b)
