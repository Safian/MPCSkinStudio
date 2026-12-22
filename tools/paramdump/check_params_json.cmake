# Usage: cmake -DDUMP=<synthyboy_paramdump> -DDOC=<docs/params.json> -DTMP=<scratch file> -P check_params_json.cmake
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
# Fails when the output of synthyboy_paramdump differs from the committed docs/params.json (regenerate with: synthyboy_paramdump > docs/params.json).
execute_process(COMMAND "${DUMP}" OUTPUT_FILE "${TMP}" RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "synthyboy_paramdump failed (${rc})")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${TMP}" "${DOC}" RESULT_VARIABLE differs)
if(NOT differs EQUAL 0)
    message(FATAL_ERROR "docs/params.json is out of date: run  synthyboy_paramdump > docs/params.json")
endif()
