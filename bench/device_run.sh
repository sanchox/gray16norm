#!/bin/sh
# Run the static kernel benchmark once on each CPU type of this device
# (Linux or Android). Use the binary from "make bench/bench_kernels-static".
# Usage: device_run.sh [BINARY] [ROUNDS]
bin=${1:-./bench_kernels-static}
rounds=${2:-31}

core_name() {
  case "$1" in
    0x41/0xd03) echo "Cortex-A53" ;;
    0x41/0xd05) echo "Cortex-A55" ;;
    0x41/0xd08) echo "Cortex-A72" ;;
    0x41/0xd46) echo "Cortex-A510" ;;
    0x51/0x801 | 0x51/0x803 | 0x51/0x805) echo "Kryo Silver" ;;
    *) echo "unknown" ;;
  esac
}

echo "machine: $(uname -m)"
cpus=""
seen=""
cpu=""
impl=""
while read -r line; do
  case "$line" in
    processor*) cpu=${line##*: } ;;
    "CPU implementer"*) impl=${line##*: } ;;
    "CPU part"*)
      key="$impl/${line##*: }"
      case " $seen " in
        *" $key "*) ;;
        *)
          seen="$seen $key"
          cpus="$cpus $cpu:$key"
          ;;
      esac
      ;;
  esac
done </proc/cpuinfo

for entry in $cpus; do
  cpu=${entry%%:*}
  key=${entry#*:}
  freq=/sys/devices/system/cpu/cpu$cpu/cpufreq/scaling_cur_freq
  echo
  echo "## CPU $cpu: $(core_name "$key") ($key)"
  [ -r "$freq" ] && echo "current frequency: $(cat "$freq") kHz"
  mask=$(printf '%x' $((1 << cpu)))
  taskset "$mask" "$bin" --rounds "$rounds"
done
