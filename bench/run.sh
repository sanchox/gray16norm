#!/usr/bin/env bash
# Benchmarks:
# - kernels: every kernel version (bench/bench_kernels.c);
# - elements: time per frame of each element, for the plugin built with
#   SIMD kernels ("simd"), with C kernels only ("c", SIMD=0) and, if
#   BASE_REF is set, from that git ref ("base").
# Environment: OUT (output dir), RUNS (element rounds), FRAMES (frames per
# element run), KERNEL_ROUNDS, BASE_REF.
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
out=${OUT:-$root/bench/out}
runs=${RUNS:-15}
frames=${FRAMES:-300}
kernel_rounds=${KERNEL_ROUNDS:-31}
base_ref=${BASE_REF:-}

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

copy_tree() {
  local dir=$1
  rm -rf "${dir:?}"
  mkdir -p "$dir/bench"
  cp "$root"/*.c "$root"/*.h "$root"/Makefile "$root"/lut_gen.py "$dir/"
  cp -r "$root"/palettes "$dir/"
  cp "$root/bench/bench_kernels.c" "$dir/bench/"
  touch "$dir"/gray16_to_rgb_lut*.h 2>/dev/null || true
}

names=(simd c)
copy_tree "$out/simd"
make -C "$out/simd" -s all bench/bench_kernels
copy_tree "$out/c"
make -C "$out/c" -s SIMD=0 all
if [ -n "$base_ref" ]; then
  rm -rf "${out:?}/base"
  mkdir -p "$out/base"
  git -C "$root" archive "$base_ref" | tar -x -C "$out/base"
  make -C "$out/base" -s all
  names+=(base)
fi

echo "## Kernels"
"$out/simd/bench/bench_kernels" --rounds "$kernel_rounds" \
  --csv "$out/kernels.csv" | tee "$out/kernels.txt"

cc -O2 "$root/bench/bench.c" -o "$out/bench" \
  $(pkg-config --cflags --libs gstreamer-1.0 gstreamer-app-1.0)

csv="$out/elements.csv"
echo "run,config,variant,ms_per_frame" >"$csv"
for r in $(seq 1 "$runs"); do
  for c in "${configs[@]}"; do
    cname=${c%%|*}
    desc=${c#*|}
    for name in $(printf '%s\n' "${names[@]}" | shuf); do
      t=$(GST_REGISTRY_1_0="$out/reg-$name.bin" \
        GST_PLUGIN_PATH_1_0="$out/$name" \
        "$out/bench" "$desc" "$frames" 1920 1080)
      echo "$r,$cname,$name,$t" >>"$csv"
    done
  done
  echo "element round $r of $runs done" >&2
done

echo
echo "## Elements"
python3 "$root/bench/summary.py" "$csv" c | tee "$out/elements.txt"
