#!/usr/bin/env bash
# Code placement test. For each git ref, link the same plugin objects
# several times with a pad of PAD bytes before them, so only the address
# of the code changes. -z separate-code keeps .rodata (the LUTs) at the
# same address. Then measure the time per frame of each build.
# If the time changes with the pad, the element is sensitive to code
# placement, and a difference between refs smaller than this spread is
# not evidence of a code change.
#
# Usage: layout.sh REF...
# Environment: OUT (output dir), RUNS (rounds, default 9), FRAMES (frames
# per run, default 300), PADS (default "0 16 32 48 64 80 96 112"),
# CONFIGS (comma-separated config names, default all), PIN (CPU list for
# taskset, default none).
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
out=${OUT:-$root/bench/out-layout}
runs=${RUNS:-9}
frames=${FRAMES:-300}
pads=${PADS:-0 16 32 48 64 80 96 112}
only_configs=${CONFIGS:-}
pin=${PIN:-}

configs=(
  "norm-rgb-auto|gray16norm ! video/x-raw,format=RGB"
  "norm-gray8-auto|gray16norm ! video/x-raw,format=GRAY8"
)

[ $# -gt 0 ] || { echo "usage: $0 REF..." >&2; exit 2; }
mkdir -p "$out"
cc -O2 "$root/bench/bench.c" -o "$out/bench" \
  $(pkg-config --cflags --libs gstreamer-1.0 gstreamer-app-1.0)
libs=$(pkg-config --libs gstreamer-1.0 gstreamer-video-1.0 \
  gstreamer-allocators-1.0)

info="$out/builds.txt"
echo "build function addr%64 text_md5" >"$info"
names=()
for ref in "$@"; do
  sha=$(git -C "$root" rev-parse --short "$ref")
  src="$out/src-$sha"
  rm -rf "${src:?}"
  mkdir -p "$src"
  git -C "$root" archive "$ref" | tar -x -C "$src"
  make -C "$src" -s all
  # objects in link order, from the link command of the plugin
  rm -f "$src"/libgstgray16norm.so
  objs=$(make -C "$src" -n libgstgray16norm.so | tr ' ' '\n' | grep '\.o$')
  md5=$(cd "$src" && cat $objs | md5sum | cut -c1-12)
  for pad in $pads; do
    name="$sha-p$pad"
    dir="$out/$name"
    mkdir -p "$dir"
    {
      echo '.section .note.GNU-stack,"",%progbits'
      echo '.text'
      [ "$pad" -gt 0 ] && echo ".space $pad"
    } >"$dir/pad.s"
    cc -c "$dir/pad.s" -o "$dir/pad.o"
    (cd "$src" && cc -shared -Wl,-z,separate-code \
      -o "$dir/libgstgray16norm.so" "$dir/pad.o" $objs $libs)
    for fn in gst_gray16norm_transform_frame gray16_norm8_simd; do
      a=$(nm "$dir/libgstgray16norm.so" | awk -v f="$fn" '$3==f {print $1}')
      [ -n "$a" ] && echo "$name $fn $((16#$a % 64)) $md5" >>"$info"
    done
    names+=("$name")
  done
done

run=()
[ -n "$pin" ] && run=(taskset -c "$pin")
csv="$out/layout.csv"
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
        "${run[@]}" "$out/bench" "$desc" "$frames" 1920 1080)
      echo "$r,$cname,$name,$t" >>"$csv"
    done
  done
  echo "layout round $r of $runs done" >&2
done

python3 "$root/bench/layout_summary.py" "$csv" "$info" | tee "$out/layout.txt"
