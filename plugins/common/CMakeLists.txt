# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
# Hosts and source exports use the same CLAP extension headers.
add_library(semantic-params-abi INTERFACE)
target_include_directories(semantic-params-abi INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/../suite/semantic/include)
target_link_libraries(semantic-params-abi INTERFACE supple::clap)
add_library(supple::semantic-params-abi ALIAS semantic-params-abi)

if(SUPPLE_BUILD_TESTS)
  if(UNIX AND NOT APPLE)
    add_executable(clap-unload-probe tools/clap_unload_probe.cpp)
    target_link_libraries(clap-unload-probe PRIVATE supple::clap ${CMAKE_DL_LIBS})
    supple_target_defaults(clap-unload-probe)
  endif()

  # Checks any plugin's semantic extension through the real host.
  add_executable(semantic-conformance tools/semantic_conformance.cpp)
  target_link_libraries(semantic-conformance PRIVATE supple::clap-host supple::core-json)
  supple_target_defaults(semantic-conformance)

  # Each tool below compiles what they share (tools/clap_tool.h) for itself: a
  # program may be a combined work with the GPL plug-in host, a library here
  # may not (cmake/LicenseIsolation.cmake).

  # Checks that a render after reset() depends only on the state set for it
  # (host/sandbox/src/render.cpp reuses one instance across renders).
  add_executable(clap-reset-check tools/clap_reset_check.cpp tools/clap_tool.cpp)
  target_link_libraries(clap-reset-check PRIVATE supple::clap-host)
  supple_target_defaults(clap-reset-check)

  # Checks that output does not depend on the host's block size under
  # sample-accurate automation (the engine's real-time/offline match).
  add_executable(clap-block-check tools/clap_block_check.cpp tools/clap_tool.cpp)
  target_link_libraries(clap-block-check PRIVATE supple::clap-host)
  supple_target_defaults(clap-block-check)

  # Checks that nothing sounds after the tail a plug-in reports, and that a host
  # may let it rest once it says so.
  add_executable(clap-tail-check tools/clap_tail_check.cpp tools/clap_tool.cpp)
  target_link_libraries(clap-tail-check PRIVATE supple::clap-host supple::core-json)
  supple_target_defaults(clap-tail-check)

  # Damaged saved state, refused cleanly or accepted whole.
  add_executable(clap-state-check tools/clap_state_check.cpp tools/clap_tool.cpp)
  target_link_libraries(clap-state-check PRIVATE supple::clap-host supple::core-json)
  supple_target_defaults(clap-state-check)

  # A plugin's cost and its output per setup, to keep a change's sound
  # (plugins/AGENTS.md); run by hand, not a test.
  add_executable(clap-bench tools/clap_bench.cpp tools/clap_tool.cpp)
  target_link_libraries(clap-bench PRIVATE supple::clap-host supple::core-json)
  supple_target_defaults(clap-bench)

  # The worst single block under stress (chords, steals, a pedalled
  # cluster) against one block's real-time budget; run by hand, not a test.
  add_executable(clap-worstblock tools/clap_worstblock.cpp tools/clap_tool.cpp)
  target_link_libraries(clap-worstblock PRIVATE supple::clap-host supple::core-json)
  supple_target_defaults(clap-worstblock)
endif()
