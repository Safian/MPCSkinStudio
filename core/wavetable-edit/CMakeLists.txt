# SynthyBoy - wavetable library (data model, FFT, resampling, WAV export).
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later

add_library(synthyboy_wtedit STATIC
    src/fft.cpp
    src/wavetable.cpp
    src/resample.cpp
    src/wav_export.cpp)

target_include_directories(synthyboy_wtedit
    PUBLIC  "${CMAKE_CURRENT_SOURCE_DIR}/../include")

target_compile_features(synthyboy_wtedit PUBLIC cxx_std_17)
set_target_properties(synthyboy_wtedit PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_EXTENSIONS OFF)

target_compile_options(synthyboy_wtedit PRIVATE -Wall -Wextra -Wpedantic -ffp-contract=off)

target_link_libraries(synthyboy_core PUBLIC synthyboy_wtedit)

if(SYNTHYBOY_BUILD_TESTS)
    find_package(Threads REQUIRED)
    add_executable(synthyboy_test_wtedit
        tests/test_wtedit.cpp
        "${PROJECT_SOURCE_DIR}/core/tests/test_main.cpp")
    target_link_libraries(synthyboy_test_wtedit PRIVATE synthyboy_wtedit synthyboy_core Threads::Threads)
    target_include_directories(synthyboy_test_wtedit PRIVATE
        "${PROJECT_SOURCE_DIR}/core/include"
        "${PROJECT_SOURCE_DIR}/core/tests")
    set_target_properties(synthyboy_test_wtedit PROPERTIES CXX_EXTENSIONS OFF)
    target_compile_options(synthyboy_test_wtedit PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME synthyboy_test_wtedit COMMAND synthyboy_test_wtedit)
endif()
