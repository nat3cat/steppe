#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Run the pinned validator headlessly and keep its complete JSON and text summary.
set -euo pipefail

root="$(cd "$(dirname "$0")/../.." && pwd)"
# --exclude REGEX skips the tests it matches (clap-validator's own option); --output DIR
# is where the reports go.
exclude=()
output="${root}/build/validator"
while [[ $# -ge 2 ]]; do
  case "$1" in
    --exclude) exclude=(--exclude "$2") ;;
    --output) output="$2" ;;
    *) break ;;
  esac
  shift 2
done
if [[ $# -eq 0 ]]; then
  echo 'usage: tools/validator/run.sh [--exclude REGEX] [--output DIR] <plugin.clap>...' >&2
  exit 2
fi

# Windows (Git Bash) has `python`, not `python3`.
python=python3
case "$(uname -s)" in MINGW* | MSYS* | CYGWIN*) python=python ;; esac
binary="${CLAP_VALIDATOR_BIN:-$("${root}/tools/validator/build.sh" --path)}"
if [[ ! -x "${binary}" ]]; then
  echo "SKIP: ${binary} is absent; run ${root}/tools/validator/build.sh" >&2
  exit 77
fi

mkdir -p "${output}"
result=0
for input in "$@"; do
  if [[ ! -e "${input}" ]]; then  # a macOS .clap is a bundle, a folder
    echo "clap-validator: plugin does not exist: ${input}" >&2
    result=1
    continue
  fi
  plugin="$(realpath "${input}")"
  name="$(basename "${plugin}" .clap)"
  json="${output}/${name}.json"
  report="${output}/${name}.txt"
  stderr="${output}/${name}.stderr"

  # Some sandboxes block the validator's subprocess timeout helper; in-process
  # mode runs every headless check.
  code=0
  "${binary}" validate --json --in-process "${exclude[@]}" "${plugin}" >"${json}" 2>"${stderr}" || code=$?
  summary=0
  "${python}" - "${json}" "${report}" "${plugin}" "$("${binary}" --version)" "${code}" <<'PY' || summary=$?
import collections
import json
import sys

json_path, report_path, plugin, version, code = sys.argv[1:]
with open(report_path, "w", encoding="utf-8") as report:
    print(version, file=report)
    print(f"plugin: {plugin}", file=report)
    print(f"validator exit: {code}", file=report)
    try:
        with open(json_path, encoding="utf-8") as source:
            results = json.load(source)["results"]
    except (OSError, ValueError, KeyError) as error:
        print(f"could not read validator JSON: {error}", file=report)
        raise SystemExit(1)
    else:
        counts = collections.Counter(item["status"]["code"] for item in results)
        print("results: " + ", ".join(f"{key}={counts[key]}" for key in sorted(counts)), file=report)
        for item in results:
            status = item["status"]
            if status["code"] in ("success", "skipped"):
                continue
            test = next(iter(item["test"].values()))["test"]
            print(f"{status['code'].upper()}: {test}: {status.get('details')}", file=report)
PY
  cat "${report}"
  if (( code != 0 || summary != 0 )); then result=1; fi
done
exit "${result}"
