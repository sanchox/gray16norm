#!/usr/bin/env bash
set -euo pipefail

# Build and test in a Debian or Ubuntu system, for example a container:
#   docker run --rm -v "$PWD:/src" -w /src debian:bullseye bash tests/distro.sh
# It installs the packages of the distribution, prints their versions,
# builds the plugin and runs "make check".
#
# Usage: tests/distro.sh [LUT_DIR]
#   LUT_DIR: LUT headers to use if the matplotlib of the distribution cannot
#   make them (the turbo palette needs matplotlib 3.3), as in a cross build.
# CFLAGS from the environment are added to the build flags.

cd "$(dirname "$0")/.."
lut_dir="${1:-}"
export DEBIAN_FRONTEND=noninteractive

. /etc/os-release

# Move the package sources of a release to its archive server
archive_sources() {
  local files
  files=$(ls /etc/apt/sources.list /etc/apt/sources.list.d/*.list \
    /etc/apt/sources.list.d/*.sources 2>/dev/null || true)
  # shellcheck disable=SC2086
  sed -i -e 's|deb.debian.org/debian-security|archive.debian.org/debian-security|g' \
    -e 's|security.debian.org/debian-security|archive.debian.org/debian-security|g' \
    -e 's|deb.debian.org|archive.debian.org|g' \
    -e 's|archive.ubuntu.com|old-releases.ubuntu.com|g' \
    -e 's|security.ubuntu.com|old-releases.ubuntu.com|g' \
    -e 's|ports.ubuntu.com/ubuntu-ports|old-releases.ubuntu.com/ubuntu|g' $files
  sed -i -e '/-updates/d' $files 2>/dev/null || true
}

update() {
  apt-get -o Acquire::Check-Valid-Until=false update 2>&1 | tee /tmp/apt.log
  ! grep -q '^E:\|^Err:' /tmp/apt.log
}

install_packages() {
  apt-get install -y --no-install-recommends \
    build-essential pkg-config ca-certificates \
    libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev \
    gstreamer1.0-tools gstreamer1.0-plugins-base \
    gstreamer1.0-plugins-good gstreamer1.0-plugins-bad \
    python3 python3-numpy python3-matplotlib
}

# Remove the security and updates sources (one-line format only)
drop_update_sources() {
  sed -i -e '/security/d' -e '/-updates/d' /etc/apt/sources.list 2>/dev/null || true
}

# A release that moves to the archive can fail in update or in install
if ! { update && install_packages; }; then
  echo "[distro] package servers refuse ${PRETTY_NAME}: without updates"
  drop_update_sources
  if ! { update && install_packages; }; then
    echo "[distro] package servers refuse ${PRETTY_NAME}: using the archive"
    archive_sources
    update
    install_packages
  fi
fi

echo "[distro] system: ${PRETTY_NAME} ($(uname -m))"
echo "[distro] GStreamer: $(pkg-config --modversion gstreamer-1.0)"
echo "[distro] compiler: $(cc --version | head -n 1)"
echo "[distro] make: $(make --version | head -n 1)"
python3 -c 'import sys, numpy, matplotlib
print("[distro] python", sys.version.split()[0], "numpy", numpy.__version__,
      "matplotlib", matplotlib.__version__)'

if python3 lut_gen.py --all; then
  echo "[distro] LUT headers: made with the matplotlib of the distribution"
elif [ -n "${lut_dir}" ]; then
  echo "[distro] LUT headers: the matplotlib of the distribution cannot make" \
    "them; using ${lut_dir}"
  cp "${lut_dir}"/gray16_to_rgb_lut*.h .
else
  exit 1
fi
touch lut_gen.stamp gray16_to_rgb_lut*.h

make
make check
