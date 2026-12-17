#!/usr/bin/env bash
# Build system checks. Each check builds its own copy of the tree.
set -uo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
failed=0

# copy NAME [keep-luts]: copy the sources to $work/NAME
copy() {
  local d="$work/$1"
  mkdir -p "$d"
  cp "$root"/*.c "$root"/Makefile "$root"/lut_gen.py "$d/"
  cp -r "$root"/palettes "$d/"
  for h in "$root"/*.h; do
    case "$(basename "$h")" in
      gray16_to_rgb_lut*) ;;
      *) cp "$h" "$d/" ;;
    esac
  done
  if [ "${2:-}" = keep-luts ] && ls "$root"/gray16_to_rgb_lut*.h >/dev/null 2>&1; then
    cp "$root"/gray16_to_rgb_lut*.h "$d/"
    touch "$d"/gray16_to_rgb_lut*.h
  fi
  echo "$d"
}

check() {
  local name=$1
  shift
  if "$@"; then
    echo "[build] OK: $name"
  else
    echo "[build] FAIL: $name"
    failed=1
  fi
}

# "make -j8" runs the LUT generator once.
parallel_luts() {
  local d n
  d=$(copy parallel)
  n=$(make -C "$d" -j8 2>&1 | grep -c '^Generating')
  [ "$n" -eq 1 ] && [ -f "$d/libgstgray16norm.so" ]
}

# CFLAGS from the environment are added to the required flags.
env_cflags() {
  local d log cmd
  d=$(copy env keep-luts)
  log=$(CFLAGS=-DGRAY16_ENV_FLAG make -C "$d" 2>&1) || return 1
  cmd=$(grep -- '-c gstgray16norm.c' <<<"$log")
  grep -q -- '-DGRAY16_ENV_FLAG' <<<"$cmd" &&
    grep -q -- '-fPIC' <<<"$cmd" &&
    grep -q -- 'gstreamer-1.0' <<<"$cmd" &&
    [ -f "$d/libgstgray16norm.so" ]
}

# CFLAGS on the command line are added to the required flags.
cmdline_cflags() {
  local d log cmd
  d=$(copy cmdline keep-luts)
  log=$(make -C "$d" CFLAGS+=" -DGRAY16_CMD_FLAG" 2>&1) || return 1
  cmd=$(grep -- '-c gstgray16norm.c' <<<"$log")
  grep -q -- '-DGRAY16_CMD_FLAG' <<<"$cmd" &&
    grep -q -- '-fPIC' <<<"$cmd" &&
    [ -f "$d/libgstgray16norm.so" ]
}

# "make debug" builds with AddressSanitizer.
debug_build() {
  local d
  d=$(copy debug keep-luts)
  make -C "$d" -s debug >/dev/null 2>&1 &&
    [ "$(nm -D "$d/libgstgray16norm.so" | grep -c '__asan_')" -gt 0 ]
}

check "make -j8 runs the LUT generator once" parallel_luts
check "CFLAGS from the environment" env_cflags
check "CFLAGS on the command line" cmdline_cflags
check "make debug uses sanitizers" debug_build
exit "$failed"
