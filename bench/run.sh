#!/usr/bin/env bash
# Build plugin variants and measure the time per frame of each element.
# Environment: OUT (output dir), RUNS (rounds), FRAMES (frames per run),
# VARIANTS and CONFIGS (comma-separated names, default all),
# MAKE_OPT (OPT value for the variant builds).
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
out=${OUT:-$root/bench/out}
runs=${RUNS:-7}
frames=${FRAMES:-300}
only_variants=${VARIANTS:-}
only_configs=${CONFIGS:-}
make_opt=${MAKE_OPT:-}
srcs=(gstgray16norm.c gstgray16window.c gstgray16color.c gstgray16plugin.c lut_gen.py Makefile)

# name:git-ref:patch
variants=(
  "predma:bdfcb18:"
  "orig:25ac6dd:"
  "cur:HEAD:"
  "nodma:HEAD:nodma.patch"
  "q8:HEAD:q8.patch"
  "norm16:HEAD:norm16.patch"
)

configs=(
  "norm-gray8-auto|gray16norm ! video/x-raw,format=GRAY8"
  "norm-gray8-manual|gray16norm auto-range=false black-level=1000 white-level=20000 ! video/x-raw,format=GRAY8"
  "norm-rgbx-auto|gray16norm ! video/x-raw,format=RGBx"
  "norm-rgb-auto|gray16norm ! video/x-raw,format=RGB"
  "color-rgbx|gray16color ! video/x-raw,format=RGBx"
  "color-rgb16|gray16color ! video/x-raw,format=RGB16"
  "window-gray8|gray16window ! video/x-raw,format=GRAY8"
  "baseline-identity|identity"
)

mkdir -p "$out"
make -C "$root" -s

names=()
for v in "${variants[@]}"; do
  IFS=: read -r name ref patchfile <<<"$v"
  if [ -n "$only_variants" ] && [[ ",$only_variants," != *",$name,"* ]]; then
    continue
  fi
  dir="$out/$name"
  rm -rf "${dir:?}"
  mkdir -p "$dir"
  git -C "$root" archive "$ref" "${srcs[@]}" | tar -x -C "$dir"
  if [ -n "$patchfile" ]; then
    patch -s -d "$dir" -p1 <"$root/bench/variants/$patchfile"
  fi
  cp "$root"/gray16_to_rgb_lut*.h "$dir/"
  touch "$dir"/gray16_to_rgb_lut*.h
  make -C "$dir" -s ${make_opt:+OPT="$make_opt"}
  names+=("$name")
done

cc -O2 "$root/bench/bench.c" -o "$out/bench" \
  $(pkg-config --cflags --libs gstreamer-1.0 gstreamer-app-1.0)

if [ "$(uname -m)" = aarch64 ]; then
  cc -O2 -march=armv8-a+simd -mtune=cortex-a53 "$root/bench/neon_bench.c" \
    -o "$out/neon_bench"
  "$out/neon_bench" 200 | tee "$out/neon.txt"
fi

csv="$out/results.csv"
echo "run,config,variant,ms_per_frame" >"$csv"
for r in $(seq 1 "$runs"); do
  for c in "${configs[@]}"; do
    cname=${c%%|*}
    desc=${c#*|}
    if [ -n "$only_configs" ] && [[ ",$only_configs," != *",$cname,"* ]]; then
      continue
    fi
    for name in $(printf '%s\n' "${names[@]}" | shuf); do
      t=$(GST_REGISTRY_1_0="$out/reg-$name.bin" \
        GST_PLUGIN_PATH_1_0="$out/$name" \
        "$out/bench" "$desc" "$frames" 1920 1080)
      echo "$r,$cname,$name,$t" >>"$csv"
    done
  done
  echo "round $r of $runs done"
done

python3 "$root/bench/summary.py" "$csv" | tee "$out/summary.txt"
