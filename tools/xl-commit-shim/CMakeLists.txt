# SynthyBoy - xl-commit-shim host test (fake libdrm + the Page Guard marker checks), the recipe of tools/xl-commit-shim/README.md. Added by the top level
# CMakeLists.txt when SYNTHYBOY_BUILD_TESTS is ON. The shim itself is built for the device by build.sh, not here.
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later

add_executable(xl_commit_shim_host xl-commit-shim.c test_shim_host.c)
target_compile_definitions(xl_commit_shim_host PRIVATE SHIM_TEST)
target_compile_options(xl_commit_shim_host PRIVATE -Wall -Wextra)
target_link_libraries(xl_commit_shim_host PRIVATE Threads::Threads)
add_test(NAME xl_commit_shim_host COMMAND xl_commit_shim_host)
