#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Regenerates every committed output of the dev build: skill/generated/ and
# libs/command-bus/tests/golden/.
set -euo pipefail
cd "$(dirname "$0")/../.."
slug=$(sed -n 's/^set(PRODUCT_SLUG "\(.*\)").*/\1/p' cmake/Product.cmake)
jobs="${CMAKE_BUILD_PARALLEL_LEVEL:-2}"
cmake --build --preset dev --parallel "$jobs" --target \
  "${slug}-sandbox" "${slug}-engine" notation-ref music-signals-ref command-bus.tests >/dev/null
out=skill/generated
for program in sandbox engine; do
  rm -rf "$out/$program"
  "build/dev/host/$program/$slug-$program" registry --markdown-dir "$out/$program"
done
"build/dev/host/engine/$slug-engine" modules --markdown > "$out/rack-modules.md"
build/dev/libs/notation/notation-ref > "$out/notation-reference.md"
build/dev/libs/music/music-signals-ref > "$out/music-signals.md"
cmake -DEXAMPLES=plugins/suite/examples -DOUT="$out/dsp-examples.md" -P tools/gen/dsp_examples.cmake
SUPPLE_UPDATE_BUS_GOLDENS=1 build/dev/libs/command-bus/command-bus.tests >/dev/null
echo "updated $out/ and libs/command-bus/tests/golden/"
