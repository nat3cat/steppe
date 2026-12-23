# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
# Writes the engine's tool lists as C arrays: ${OUT}/core_tools.c and ${OUT}/all_tools.c.
# Usage: cmake -DENGINE=<program> -DBIN2C=<Bin2c.cmake> -DOUT=<folder> -P embed_tools.cmake
set(ENV{ASAN_OPTIONS} "detect_leaks=0")
foreach(set core all)
  set(INPUT "${OUT}/${set}_tools.json")
  execute_process(COMMAND "${ENGINE}" registry --mcp-tools ${set} OUTPUT_FILE "${INPUT}"
                  COMMAND_ERROR_IS_FATAL ANY)
  set(OUTPUT "${OUT}/${set}_tools.c")
  set(SYMBOL supple_${set}_tools)
  include("${BIN2C}")
endforeach()
