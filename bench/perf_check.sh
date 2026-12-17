#!/usr/bin/env bash
# Performance regression test: user-space instructions per frame of each
# element, for the working tree (or HEAD_REF) and BASE_REF. Fails if a
# config needs more than THRESHOLD percent more instructions than the base.
# Instructions per frame = (count for FRAMES2 - count for FRAMES1) /
# (FRAMES2 - FRAMES1), so plugin loading and LUT building cancel out.
# Counter: perf (instructions:u) if available, else valgrind callgrind.
#
# Usage: perf_check.sh BASE_REF [HEAD_REF]
# Environment: OUT, THRESHOLD (percent, default 1), WIDTH, HEIGHT.
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
out=${OUT:-$root/bench/out-perf}
threshold=${THRESHOLD:-1}
width=${WIDTH:-640}
height=${HEIGHT:-480}
frames1=10
frames2=40
base_ref=$1
head_ref=${2:-}

configs=(
  "norm-gray8-auto|gray16norm|GRAY8"
  "norm-gray8-manual|gray16norm auto-range=false black-level=1000 white-level=20000|GRAY8"
  "norm-rgbx-auto|gray16norm|RGBx"
  "norm-rgb-auto|gray16norm|RGB"
  "color-rgbx|gray16color|RGBx"
  "color-rgb16|gray16color|RGB16"
  "window-gray8|gray16window|GRAY8"
)

mkdir -p "$out"
cc -O2 "$root/bench/count.c" -o "$out/count" \
  $(pkg-config --cflags --libs gstreamer-1.0 gstreamer-check-1.0)

build() {
  local name=$1 ref=$2 dir="$out/$1"
  rm -rf "${dir:?}"
  mkdir -p "$dir"
  if [ -n "$ref" ]; then
    git -C "$root" archive "$ref" | tar -x -C "$dir"
  else
    cp "$root"/*.c "$root"/*.h "$root"/Makefile "$root"/lut_gen.py "$dir/"
    cp -r "$root"/palettes "$dir/"
    touch "$dir"/gray16_to_rgb_lut*.h 2>/dev/null || true
  fi
  make -C "$dir" -s all
}
build base "$base_ref"
build head "$head_ref"

if perf stat -e instructions:u true >/dev/null 2>&1; then
  counter=perf
else
  counter=callgrind
fi
echo "counter: $counter, frame ${width}x${height}"

count() {
  local plugin=$1 launch=$2 format=$3 frames=$4
  local env=(GST_REGISTRY_1_0="$out/reg-$(basename "$plugin").bin"
    GST_PLUGIN_PATH_1_0="$plugin" GST_PLUGIN_SYSTEM_PATH_1_0=
    GST_REGISTRY_FORK=no)
  # first run writes the registry
  env "${env[@]}" "$out/count" "$launch" "$format" 16 16 1
  if [ "$counter" = perf ]; then
    env "${env[@]}" perf stat -x, -e instructions:u -o "$out/perf.csv" -- \
      "$out/count" "$launch" "$format" "$width" "$height" "$frames"
    awk -F, '$3 ~ /instructions/ { print $1 }' "$out/perf.csv"
  else
    env "${env[@]}" valgrind --tool=callgrind --callgrind-out-file="$out/cg.out" \
      "$out/count" "$launch" "$format" "$width" "$height" "$frames" 2>/dev/null
    awk '/^summary:/ { print $2 }' "$out/cg.out"
  fi
}

failed=0
report="$out/perf_check.txt"
{
  echo "| config | base instr/frame | head instr/frame | change |"
  echo "|---|---|---|---|"
} >"$report"
for c in "${configs[@]}"; do
  IFS='|' read -r name launch format <<<"$c"
  per_frame=()
  for build_name in base head; do
    a=$(count "$out/$build_name" "$launch" "$format" "$frames1")
    b=$(count "$out/$build_name" "$launch" "$format" "$frames2")
    per_frame+=($(((b - a) / (frames2 - frames1))))
  done
  change=$(awk -v a="${per_frame[0]}" -v b="${per_frame[1]}" \
    'BEGIN { printf "%+.2f", (b - a) * 100.0 / a }')
  mark=""
  if awk -v c="$change" -v t="$threshold" 'BEGIN { exit !(c > t) }'; then
    mark=" FAIL"
    failed=1
  fi
  echo "| $name | ${per_frame[0]} | ${per_frame[1]} | $change%$mark |" >>"$report"
done
cat "$report"
if [ "$failed" = 1 ]; then
  echo "instructions per frame grew by more than $threshold% (THRESHOLD)"
fi
exit "$failed"
