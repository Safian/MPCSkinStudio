# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
add_executable(synthyboy_skin_preview gpu_preview.cpp)
target_link_libraries(synthyboy_skin_preview PRIVATE synthyboy_core)
target_compile_features(synthyboy_skin_preview PRIVATE cxx_std_17)
