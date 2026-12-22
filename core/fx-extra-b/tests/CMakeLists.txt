# SynthyBoy - core/fx-extra-b tests (registered with CTest).
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later

find_package(Threads REQUIRED)

# The tests of the Convolve optimisation: every test_conv_<x>.cpp joins the executable (a new task adds no line here).
file(GLOB SYNTHYBOY_CONV_TESTS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/test_conv_*.cpp")

synthyboy_add_test(synthyboy_test_fx_extra_b
    test_fft.cpp
    test_bode.cpp
    test_convolve.cpp
    ${SYNTHYBOY_CONV_TESTS}
    LINK synthyboy_fx_extra_b
    TIMING_CASES conv_realfft_speed   # a CPU time ratio (<= 0.65): serial entry synthyboy_test_fx_extra_b_timing
)
target_include_directories(synthyboy_test_fx_extra_b PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/.." "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(synthyboy_test_fx_extra_b PRIVATE -ffp-contract=off)
