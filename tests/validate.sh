#!/usr/bin/env bash
set -euo pipefail

# Run the validateflow tests (tests/validate/*.validatetest) with
# gst-validate-1.0. validateflow records the events and the buffer
# checksums on the source pad of each element and compares them with the
# expectation files in tests/validate/VECTOR/flow-expectations.
#
# Usage: tests/validate.sh [--generate]
#   --generate          write the expectation files again
# Environment:
#   GST_DEVTOOLS=DIR    gst-devtools install prefix (tests/build_devtools.sh)
#   GRAY16_REQUIRE_TOOLS=1  fail when gst-validate-1.0 is missing
#
# After --generate, run "python3 tests/vectors/make_vectors.py --check"
# to compare the new checksums with the reference model.

cd "$(dirname "$0")/.."

generate=false
if [ "${1:-}" = "--generate" ]; then
  generate=true
fi

if [ -n "${GST_DEVTOOLS:-}" ]; then
  export PATH="${GST_DEVTOOLS}/bin:${PATH}"
  export LD_LIBRARY_PATH="${GST_DEVTOOLS}/lib${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
fi

if ! command -v gst-validate-1.0 >/dev/null 2>&1; then
  if [ "${GRAY16_REQUIRE_TOOLS:-0}" = 1 ]; then
    echo "[validate] FAIL: gst-validate-1.0 not found"
    exit 1
  fi
  echo "SKIP: gst-validate-1.0 not found (see tests/build_devtools.sh)"
  exit 0
fi

logs="${PWD}/tests/validate/logs"
mkdir -p "${logs}"
export GST_PLUGIN_PATH_1_0="${PWD}"
export GST_REGISTRY_FORK=no
export GST_REGISTRY_1_0="${logs}/registry.bin"
export GST_VALIDATE_LOGSDIR="${logs}"
# generate-expectations=false: a missing expectation file is an error.
export GST_VALIDATE_CONFIG="validateflow, generate-expectations=${generate}"

if [ "${generate}" = true ]; then
  rm -rf tests/validate/*/flow-expectations
fi

failed=0
for t in tests/validate/*.validatetest; do
  name="$(basename "${t}" .validatetest)"
  if gst-validate-1.0 --set-test-file "${t}" >"${logs}/${name}.log" 2>&1; then
    echo "[validate] PASS: ${t}"
  else
    echo "[validate] FAIL: ${t} (log: ${logs}/${name}.log)"
    grep -A6 'critical\|Bail out' "${logs}/${name}.log" | head -40 || true
    failed=1
  fi
done
exit "${failed}"
