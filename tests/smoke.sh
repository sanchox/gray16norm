#!/usr/bin/env bash
set -euo pipefail

# Simple smoke test:
# 1) build the plugin
# 2) set GST_PLUGIN_PATH to the repo root
# 3) run gst-inspect-1.0 for each element

echo "[smoke] Building plugin..."
make -s clean && make -s

export GST_PLUGIN_PATH="${PWD}${GST_PLUGIN_PATH:+:${GST_PLUGIN_PATH}}"

if ! command -v gst-inspect-1.0 >/dev/null 2>&1; then
  echo "SKIP: gst-inspect-1.0 missing"
  exit 0
fi

failed=0
for element in gray16norm gray16color gray16window; do
  echo "[smoke] Running: gst-inspect-1.0 ${element}"
  if ! gst-inspect-1.0 "${element}" >/dev/null 2>&1; then
    echo "[smoke] FAIL: element '${element}' not discoverable"
    echo "[smoke] Current GST_PLUGIN_PATH: ${GST_PLUGIN_PATH:-<unset>}"
    failed=1
  fi
done

exit "${failed}"
