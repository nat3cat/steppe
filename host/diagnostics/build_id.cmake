# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
# An unpacked source archive may be inside an unrelated checkout.
set(diagnostics_commit unknown)
set(diagnostics_dirty true)
if(EXISTS "${SOURCE_DIR}/.git")
  # Porcelain v2 reports HEAD and local changes in one read. All metadata
  # lines start with '#', and file records start with a status code.
  execute_process(COMMAND git --no-optional-locks status --porcelain=v2 --branch
      --no-ahead-behind --untracked-files=normal WORKING_DIRECTORY "${SOURCE_DIR}"
    OUTPUT_VARIABLE status ERROR_QUIET RESULT_VARIABLE result)
  if(result EQUAL 0 AND status MATCHES "(^|\n)# branch[.]oid ([0-9a-f]+)")
    set(diagnostics_commit "${CMAKE_MATCH_2}")
    if(NOT status MATCHES "\n[^#]")
      set(diagnostics_dirty false)
    endif()
  endif()
endif()
configure_file("${SOURCE_DIR}/host/diagnostics/src/diagnostics_build.h.in"
  "${OUTPUT_DIR}/diagnostics_build.h" @ONLY)
