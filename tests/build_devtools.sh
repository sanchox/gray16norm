#!/usr/bin/env bash
set -euo pipefail

# Build gst-validate-1.0 (gst-devtools) from the release tarball and
# install it into PREFIX. Ubuntu 24.04 has no package for it.
# Needs: meson, ninja, libjson-glib-dev, the GStreamer development files.
#
# Usage: tests/build_devtools.sh PREFIX
# DEVTOOLS_VERSION and DEVTOOLS_SHA256 select another release.
# Use the release that matches the GStreamer version of the system.

prefix="${1:?usage: $0 PREFIX}"
version="${DEVTOOLS_VERSION:-1.24.2}"
sha256="${DEVTOOLS_SHA256:-fdd7c30c1aa1bb07800dd98a51e55211065619835e4889f5c92fe823b86cd8f4}"
name="gst-devtools-${version}"
url="https://gstreamer.freedesktop.org/src/gst-devtools/${name}.tar.xz"

mkdir -p "${prefix}"
prefix="$(cd "${prefix}" && pwd)"
work="$(mktemp -d)"
trap 'rm -rf "${work:?}"' EXIT

echo "[devtools] Downloading ${url}"
curl -sSfL -o "${work}/${name}.tar.xz" "${url}"
echo "${sha256}  ${work}/${name}.tar.xz" | sha256sum -c -
tar -xJf "${work}/${name}.tar.xz" -C "${work}"

echo "[devtools] Building ${name} into ${prefix}"
meson setup "${work}/build" "${work}/${name}" \
  --prefix="${prefix}" --libdir=lib --buildtype=release \
  -Dvalidate=enabled -Dcairo=disabled -Ddebug_viewer=disabled \
  -Dintrospection=disabled -Dtests=disabled -Dnls=disabled \
  -Ddoc=disabled -Dtools=enabled >"${work}/setup.log" ||
  { cat "${work}/setup.log"; exit 1; }
ninja -C "${work}/build" install >"${work}/build.log" ||
  { cat "${work}/build.log"; exit 1; }

LD_LIBRARY_PATH="${prefix}/lib" "${prefix}/bin/gst-validate-1.0" --help >/dev/null
echo "[devtools] Done. Run tests with: GST_DEVTOOLS=${prefix} make test-validate"
