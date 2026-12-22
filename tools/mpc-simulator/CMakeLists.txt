# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later

add_executable(synthyboy_mpc_sim EXCLUDE_FROM_ALL main.cpp)
target_include_directories(synthyboy_mpc_sim PRIVATE "${PROJECT_SOURCE_DIR}/shell-mpc")
target_link_libraries(synthyboy_mpc_sim PRIVATE synthyboy_core Threads::Threads)
target_compile_features(synthyboy_mpc_sim PRIVATE cxx_std_17)
target_compile_options(synthyboy_mpc_sim PRIVATE -Wall -Wextra -Wpedantic)
