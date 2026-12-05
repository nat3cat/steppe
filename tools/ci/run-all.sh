#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Local CI: every preset, the license gate and the format check.
# Usage: tools/ci/run-all.sh [preset ...]   (default: all)
set -uo pipefail
cd "$(dirname "$0")/../.."
# The full sets of the heavy tests that run a short one by default
# (test_launch_sequence and others; AGENTS.md, Build and test) run in the
# release preset only, where they are cheap. The other presets run the default
# sets (short; reduced under asan and tsan). A SUPPLE_TESTS_FULL the caller
# sets, even empty, applies to every preset unchanged.
tests_full_set=${SUPPLE_TESTS_FULL+1}
presets=("$@")
[ ${#presets[@]} -eq 0 ] && presets=(dev release gcc asan tsan rtsan)
fail=0
declare -A result
python3 tools/license-check/check.py --root . && result[license]=pass || { result[license]=FAIL; fail=1; }
tools/ci/format.sh --check >/dev/null && result[format]=pass || { result[format]=FAIL; fail=1; }
for p in "${presets[@]}"; do
  if [ -n "$tests_full_set" ]; then run=(cmake)
  elif [ "$p" = release ]; then run=(env SUPPLE_TESTS_FULL=1 cmake)
  else run=(env -u SUPPLE_TESTS_FULL cmake)
  fi
  mkdir -p build; if "${run[@]}" --workflow --preset "$p" > "build/ci-$p.log" 2>&1; then
    result[$p]=pass
  else
    result[$p]=FAIL; fail=1
  fi
done
echo "== local CI summary"
for k in license format "${presets[@]}"; do printf '  %-8s %s\n' "$k" "${result[$k]}"; done
[ $fail -eq 0 ] || echo "logs: build/ci-<preset>.log"
exit $fail
