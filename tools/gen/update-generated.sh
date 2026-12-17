#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Regenerates all committed generator and golden outputs from the dev build:
# skill/generated/, libs/command-bus/tests/golden/, and
# docs/demos/mcp-synth-session.md.
set -euo pipefail
cd "$(dirname "$0")/../.."
slug=$(sed -n 's/^set(PRODUCT_SLUG "\(.*\)").*/\1/p' cmake/Product.cmake)
jobs="${CMAKE_BUILD_PARALLEL_LEVEL:-2}"
cmake --build --preset dev --parallel "$jobs" --target \
  "${slug}-sandbox" "${slug}-engine" "${slug}-mcp" \
  plugin-marram notation-ref music-signals-ref command-bus.tests >/dev/null
tool=build/dev/host/sandbox/${slug}-sandbox
rm -rf skill/generated/sandbox
"$tool" registry --markdown-dir skill/generated/sandbox
"$tool" registry --mcp-tools > skill/generated/sandbox-mcp-tools.json
"$tool" registry --lua > skill/generated/sandbox.lua
engine=build/dev/host/engine/${slug}-engine
rm -rf skill/generated/engine
"$engine" registry --markdown-dir skill/generated/engine
"$engine" registry --mcp-tools > skill/generated/engine-mcp-tools.json
"$engine" registry --lua > skill/generated/engine.lua
"$engine" modules --markdown > skill/generated/rack-modules.md
build/dev/libs/notation/notation-ref > skill/generated/notation-reference.md
build/dev/libs/music/music-signals-ref > skill/generated/music-signals.md
cmake -DEXAMPLES=plugins/suite/examples -DOUT=skill/generated/dsp-examples.md -P tools/gen/dsp_examples.cmake
SUPPLE_UPDATE_BUS_GOLDENS=1 build/dev/libs/command-bus/command-bus.tests >/dev/null
TMPDIR=/tmp python3 tests/integration/mcp_demo.py --write \
  "$tool" "build/dev/mcp/${slug}-mcp" build/dev/plugins/clap/Marram.clap \
  docs/demos/mcp-synth-session.md >/dev/null
echo "updated skill/generated/{sandbox,engine}/, {sandbox,engine}-{mcp-tools.json,lua}, rack-modules.md, notation-reference.md, music-signals.md, dsp-examples.md, command-bus goldens, and docs/demos/mcp-synth-session.md"
