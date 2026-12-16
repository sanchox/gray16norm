#!/usr/bin/env bash
# Run-to-run noise of the element benchmark. Runs one plugin build REPEAT
# times per mode and reports the spread of the time per frame and, if
# perf has hardware counters, of cycles and instructions.
# Modes: no pinning, one CPU, two SMT siblings, two different cores.
# Frame sizes: 1920x1080 (data from L3 or DRAM) and 320x240 (data in L2).
#
# Usage: noise.sh PLUGIN_DIR
# Environment: OUT (output dir), REPEAT (default 15).
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
plugin=$(cd "$1" && pwd)
out=${OUT:-$root/bench/out-noise}
repeat=${REPEAT:-15}

mkdir -p "$out"
cc -O2 "$root/bench/bench.c" -o "$out/bench" \
  $(pkg-config --cflags --libs gstreamer-1.0 gstreamer-app-1.0)

lscpu -e=CPU,CORE,SOCKET | tee "$out/topology.txt"
smt=$(lscpu -p=CPU,CORE | grep -v '^#' | awk -F, '
  { if ($2 in first) { print first[$2] "," $1; exit } first[$2] = $1 }')
cores=$(lscpu -p=CPU,CORE | grep -v '^#' | awk -F, '!seen[$2]++ { print $1 }' |
  head -2 | paste -sd, -)

modes=("none|" "one-cpu|0")
[ -n "$smt" ] && modes+=("smt-siblings|$smt")
[ "$(echo "$cores" | tr ',' '\n' | wc -l)" -ge 2 ] && modes+=("two-cores|$cores")

have_perf=0
perf stat -e cycles,instructions true >/dev/null 2>&1 && have_perf=1

report="$out/noise.txt"
{
  echo "| frame | pinning | ms/frame median | ms/frame CV | cycles CV | instructions CV |"
  echo "|---|---|---|---|---|---|"
} >"$report"

for size in "1920 1080 300" "320 240 10000"; do
  set -- $size
  for m in "${modes[@]}"; do
    name=${m%%|*}
    cpus=${m#*|}
    run=()
    [ -n "$cpus" ] && run=(taskset -c "$cpus")
    times="$out/times-$1x$2-$name.txt"
    : >"$times"
    for i in $(seq 1 "$repeat"); do
      if [ "$have_perf" = 1 ]; then
        perf stat -x, -e cycles,instructions -o "$out/perf-$i.csv" -- \
          env GST_REGISTRY_1_0="$out/reg.bin" GST_PLUGIN_PATH_1_0="$plugin" \
          "${run[@]}" "$out/bench" "gray16norm ! video/x-raw,format=GRAY8" \
          "$3" "$1" "$2" >>"$times"
        awk -F, '$3 ~ /cycles|instructions/ { print $3 "," $1 }' \
          "$out/perf-$i.csv" >>"$times.perf"
      else
        GST_REGISTRY_1_0="$out/reg.bin" GST_PLUGIN_PATH_1_0="$plugin" \
          "${run[@]}" "$out/bench" "gray16norm ! video/x-raw,format=GRAY8" \
          "$3" "$1" "$2" >>"$times"
      fi
    done
    python3 - "$times" "$1x$2" "$name" >>"$report" <<'EOF'
import os
import statistics as st
import sys

path, frame, mode = sys.argv[1:4]
t = [float(x) for x in open(path).read().split()]
cv = lambda v: f"{st.stdev(v) / st.mean(v) * 100:.1f}%"
cells = [frame, mode, f"{st.median(t):.3f}", cv(t)]
ctr = {}
if os.path.exists(path + ".perf"):
    for line in open(path + ".perf"):
        ev, val = line.strip().split(",")
        if val.replace(".", "").isdigit():
            ctr.setdefault(ev.split(":")[0], []).append(float(val))
for ev in ("cycles", "instructions"):
    cells.append(cv(ctr[ev]) if len(ctr.get(ev, [])) > 1 else "n/a")
print("| " + " | ".join(cells) + " |")
EOF
  done
done
cat "$report"
