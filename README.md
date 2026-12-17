### GstGray16Norm: GStreamer 1.0 plugin for 16-bit grayscale normalization and coloring

This repository provides a GStreamer plugin with elements to normalize 16-bit grayscale video to GRAY8 and to map 16-bit grayscale to RGB using palette LUTs.

## Quick start

Build and run a simple preview pipeline:

```bash
make
export GST_PLUGIN_PATH="$PWD${GST_PLUGIN_PATH:+:$GST_PLUGIN_PATH}"
gst-launch-1.0 -v videotestsrc num-buffers=30 ! videoconvert ! \
  video/x-raw,format=GRAY16_LE ! gray16norm ! videoconvert ! autovideosink
```

Manual levels example (normalized GRAY8 via fixed range):

```bash
gst-launch-1.0 -v videotestsrc ! videoconvert ! \
  video/x-raw,format=GRAY16_LE ! gray16norm auto-range=false \
  black-level=1000 white-level=20000 ! videoconvert ! autovideosink
```

Play from a raw 16-bit file:

```bash
gst-launch-1.0 -v filesrc location=your_input.raw ! \
  rawvideoparse width=<W> height=<H> format=gray16-le framerate=30/1 ! \
  gray16norm ! videoconvert ! autovideosink
```

## Elements

### gray16norm (normalize GRAY16_LE to GRAY8 or color using a palette)

- Sink caps: `video/x-raw,format=GRAY16_LE`
- Src caps:
  - `video/x-raw,format=GRAY8`
  - `video/x-raw,format={ RGB, BGR, RGBx, BGRx, RGBA, BGRA }` (alpha is always 255)

Key properties:
- `auto-range` (bool, default: true): per-frame min/max auto scaling.
- `black-level`/`white-level` (uint): manual scaling window when `auto-range=false`.
- `minmax-every-n` (uint, default: 1): with `auto-range=true`, scan min/max every Nth frame and reuse the last values in between. The first frame after caps negotiation is always scanned.
- `palette` (string, default: `turbo`): one of `turbo`, `viridis`, `magma`, `jet`, `prism` (applies to RGB output modes).

If the range is empty (flat frame, or `white-level <= black-level`), every pixel maps to the lowest level: 0 for GRAY8, the first palette color for RGB output.

Colorized output example (per-frame auto range, RGBx):

```bash
gst-launch-1.0 -v videotestsrc ! videoconvert ! \
  video/x-raw,format=GRAY16_LE ! gray16norm palette=viridis ! \
  video/x-raw,format=RGBx ! fakesink sync=false
```

Manual levels, BGR output:

```bash
gst-launch-1.0 -v videotestsrc ! videoconvert ! \
  video/x-raw,format=GRAY16_LE ! gray16norm auto-range=false black-level=1000 white-level=20000 palette=turbo ! \
  video/x-raw,format=BGR ! fakesink sync=false
```

### gray16color (direct Gray16 -> RGB via LUT, without normalization)

Direct table mapping `dst = LUT[src16]` using a 65,536-entry palette LUT, packed into the selected output format.

- Sink caps: `video/x-raw,format=GRAY16_LE`
- Src caps: `video/x-raw,format={ RGBx, BGRx, RGBA, BGRA, RGB16, BGR16, RGB15 }`

Properties:
- `palette` (string, default: `turbo`): `turbo`, `viridis`, `magma`, `jet`, `prism`.
- `alpha` (uint, 0..255, default: 255): for `RGBA/BGRA`.

Examples:
- RGBx (fast path on many platforms):
```bash
gst-launch-1.0 -v videotestsrc num-buffers=30 ! videoconvert ! \
  video/x-raw,format=GRAY16_LE ! gray16color palette=viridis ! \
  video/x-raw,format=RGBx ! fakesink sync=false
```
- BGR16 (RGB565):
```bash
gst-launch-1.0 -v videotestsrc num-buffers=30 ! videoconvert ! \
  video/x-raw,format=GRAY16_LE ! gray16color palette=turbo ! \
  video/x-raw,format=BGR16 ! fakesink sync=false
```

Note on H.264/H.265 encoders: many HW encoders expect YUV (`NV12/NV21/I420`). Use `gray16color` -> `videoconvert` to convert RGBx/BGRx to the required YUV format.

### gray16window (bit-window to GRAY8)

`gray16window` extracts an 8-bit window from 16-bit grayscale by detecting the most significant changing bit across the frame and right-shifting all pixels so that up to 8 informative bits remain. Useful when the signal occupies a narrow bit range and you want a quick GRAY8 view without choosing manual levels.

- Sink caps: `video/x-raw,format=GRAY16_LE`
- Src caps: `video/x-raw,format=GRAY8`

Example:

```bash
gst-launch-1.0 -v videotestsrc num-buffers=30 ! videoconvert ! \
  video/x-raw,format=GRAY16_LE ! gray16window ! \
  videoconvert ! autovideosink
```

Enable element-specific logs if needed:

```bash
GST_DEBUG=gray16window:4 gst-inspect-1.0 gray16window
```

### DMABuf memory (all elements)

The elements process the pixels on the CPU. They take and give DMABuf memory, so a pipeline can stay zero-copy from a camera to an encoder or a display:

- Input: DMABuf memory in system-memory caps (for example `v4l2src io-mode=dmabuf`), and `video/x-raw(memory:DMABuf),format=DMA_DRM` caps. GStreamer synchronizes the CPU access to DMABufs.
- Output to a downstream pool: if downstream proposes a buffer pool (for example `kmssink`, V4L2 encoders and sinks with `io-mode=mmap` or `dmabuf`, `waylandsink`), the element writes into these buffers. If downstream proposes only an allocator, the element uses it.
- Output from a DMA heap: set `dma-heap` (for example `/dev/dma_heap/system`, or `/dev/dma_heap/linux,cma` for contiguous memory). Then the element allocates DMABufs from the heap when downstream proposes no pool (for example V4L2 encoders with `output-io-mode=dmabuf-import`, which copy other memory), and offers `memory:DMABuf` output caps.
- Only linear DMABufs (no DRM modifier) are negotiated, because the CPU reads and writes the pixels.
- DMA_DRM caps need a DRM fourcc for the format. GStreamer 1.24 has none for GRAY16_LE, GRAY8 and RGB15; GStreamer 1.26 and later have them for GRAY16_LE (`R16`) and GRAY8 (`R8`). The pad templates follow the GStreamer version at run time. With GStreamer 1.24, DMABuf input still works in system-memory caps.

Property of all elements:
- `dma-heap` (string, default: empty): DMA heap device for DMABuf output. Empty: system memory.

Example (camera to V4L2 encoder, no copies):

```bash
gst-launch-1.0 v4l2src io-mode=dmabuf ! video/x-raw,format=GRAY16_LE ! \
  gray16norm dma-heap=/dev/dma_heap/system ! video/x-raw,format=GRAY8 ! \
  v4l2fwhtenc output-io-mode=dmabuf-import ! fakesink
```

CPU access to DMABufs can be slow on some systems (uncached memory). Measure on the target device.

## LUT generation

LUT headers (65,536 RGB triplets per palette) are generated automatically at build time. This ensures all palettes are available for RGB output.

Generated files and symbols:
- `gray16_to_rgb_lut.h` -> `gray16_to_rgb` (Turbo)
- `gray16_to_rgb_lut_viridis.h` -> `gray16_to_rgb_viridis` (Viridis)
- `gray16_to_rgb_lut_magma.h` -> `gray16_to_rgb_magma` (Magma)
- `gray16_to_rgb_lut_jet.h` -> `gray16_to_rgb_jet` (Jet)
- `gray16_to_rgb_lut_prism.h` -> `gray16_to_rgb_prism` (Prism; high-contrast bands)

Manual regeneration (optional):

```bash
make generate-luts            # all palettes
python3 lut_gen.py --palette viridis
python3 lut_gen.py --palette magma
python3 lut_gen.py --palette jet
python3 lut_gen.py --palette prism
```

Notes:
- The build requires Python 3, NumPy, and Matplotlib. Install system-wide or in a venv (e.g., `pip install numpy matplotlib`).
- Set `GST_DEBUG=gray16norm:4` to see transform logs.

## Build and install

Dependencies: GNU make 4.3 or newer, GStreamer 1.0 core and gst-plugins-base development packages (`gstreamer-1.0`, `gstreamer-video-1.0`, `gstreamer-allocators-1.0`), Python 3 with NumPy and Matplotlib.

`CFLAGS`, `LDFLAGS` and `LDLIBS` from the environment or the command line are added to the required flags.

```bash
make                  # builds libgstgray16norm.so in the repo root
make install          # installs to $HOME/.local/lib/gstreamer-1.0 (default)
make uninstall        # removes the installed .so
make clean            # removes objects and outputs
make debug            # rebuild with ASan/UBSan and debug info
```

If GStreamer does not discover the plugin, set:

```bash
export GST_PLUGIN_PATH="$PWD${GST_PLUGIN_PATH:+:$GST_PLUGIN_PATH}"
# For installed plugin:
export GST_PLUGIN_PATH="$HOME/.local/lib/gstreamer-1.0${GST_PLUGIN_PATH:+:$GST_PLUGIN_PATH}"
```

## Tests

All tests use the plugin in the repository root (no install).

- `make check`: kernel tests and element tests (`tests/check/`, GstCheck and GstHarness).
  - Kernel tests: each accelerated kernel must give the same bytes as the C kernel. The C kernels must match exact arithmetic. Inputs cover all 65536 values, widths around the 8-pixel vector size, row padding and unaligned rows. Writes outside the row are errors.
  - Element tests: the output of each element must match values from exact arithmetic, for all output formats, odd widths, row strides, property changes during playback, empty ranges and caps changes. Stress tests change properties from other threads while frames flow (`gst_harness_stress_property_start_full`).
- `make test-smoke`: run `gst-inspect-1.0` for each element; fail if an element is missing.
- `make test-functional`: short `gst-launch-1.0` pipelines; fail if a pipeline fails.
- Caps tests (`tests/check/elements/caps.c`): accept-caps queries on both pads, the caps transform in both directions (formats, kept and removed fields, ANY, EMPTY, filters, several structures), and `set_caps` with caps that the pads reject.
- Test vectors (`tests/check/elements/vectors.c`): every case of `tests/vectors/vectors.txt` must give the expected MD5 for each output frame (GstHarness) and for all output frames (`videocodectestsink`). See "Test vectors" below.
- DMABuf tests (`tests/check/elements/dmabuf.c`): DMABuf input, output into the memory of a downstream allocator or pool, pools that change the config, DMA_DRM caps, refused DRM modifiers and DMA heap errors. These tests use fake DMABufs (memfd files), so they run everywhere. With `/dev/dma_heap/system` and the kernel modules `vivid`, `vicodec` and `vkms`, more tests run real pipelines: camera to V4L2 encoder (`io-mode` mmap, dmabuf and dmabuf-import) and to `kmssink`. They fail if a copy is reported in the `GST_PERFORMANCE` log or if the output does not match the output for the same frame in system memory.
- `make test-python`: unit tests of `lut_gen.py` (every palette, `--all`, aliases and errors) and a check that the committed test vectors match the reference model.
- `make test-build`: build system checks (`tests/build.sh`): `make -j8` runs the LUT generator once, `CFLAGS` from the environment and the command line are added to the required flags, `make debug` uses sanitizers.
- `make test-validate`: validateflow tests (`tests/validate.sh`, needs `gst-validate-1.0`). See "Test vectors" below.
- `make test-all`: all of the above.
- `make coverage`: line and branch coverage of `make check` (needs `gcovr`).
- `make perf-check BASE_REF=<ref>`: performance regression test (`bench/perf_check.sh`). It counts the user-space instructions per frame of each element for the working tree and for BASE_REF, and fails if a config needs more than 1% (`THRESHOLD`) more instructions. Instruction counts do not depend on machine load, so small changes are visible. It uses `perf` if the CPU counters are available, else `valgrind --tool=callgrind`.

Test variants:

```bash
make SIMD=0 check                 # C kernels only
make clean
ASAN_OPTIONS=detect_leaks=0 make check OPT="-O1 -g" \
  SANITIZERS="-fsanitize=address,undefined"
```

Tests that need `videocodectestsink` (gst-plugins-bad) or `gst-validate-1.0` are skipped when the tool is missing. Set `GRAY16_REQUIRE_TOOLS=1` to make a missing tool a failure. The real DMABuf tests are skipped when the devices are missing; set `GRAY16_REQUIRE_DMABUF=1` to make this a failure. To run them on Linux:

```bash
sudo modprobe vivid
sudo modprobe vicodec
sudo modprobe vkms
sudo chmod a+rw /dev/video* /dev/dri/card* /dev/dma_heap/system
GRAY16_REQUIRE_DMABUF=1 make check
```

The workflow `.github/workflows/ci.yml` runs the tests on x86-64 and arm64 (GitHub-hosted runners), with SIMD on and off, and with sanitizers, compares the instruction counts with the previous commit (or the pull request base), and reports the coverage. It installs gst-plugins-bad, builds gst-devtools and sets `GRAY16_REQUIRE_TOOLS=1`. The `dmabuf` jobs load the virtual devices on the runners and run the real DMABuf tests. A Debian 13 container job runs `make check` with GStreamer 1.26 (DMA_DRM caps for GRAY16_LE and GRAY8).

## Test vectors

`tests/vectors/` holds input frames (`*.gray16`, raw GRAY16_LE, frames one after the other) and `vectors.txt`, the expected output for each case. As with codec conformance streams, the expected values are MD5 checksums: one for each output frame and one for all output frames of a case, over the visible bytes of each row (no row padding). A numpy reference model of each element computes the expected values (`tests/vectors/make_vectors.py`); it does not use the C code. All builds (x86-64, aarch64, NEON, `SIMD=0`) must give the same bytes.

Vectors: all 65536 input values, a ramp with an odd width, 12-bit sensor noise, a 160x120 14-bit thermal-like frame, a narrow bit band, a flat frame, edge values, a checkerboard, and a four-frame sequence for `minmax-every-n`. Cases: 20 element configurations for each vector, 180 in total.

Three tests use the vectors:

- GstHarness (`make check`): all cases, MD5 of each frame. Input rows have different strides and padding.
- `videocodectestsink` from gst-plugins-bad (`make check`): the MD5 of all frames of a case, as for codec conformance tests, for all 180 cases. This sink takes YUV formats only. A usual RGB to YUV conversion loses data (over all 2^24 colors, RGB to Y444 gives 2.7 million values with limited range, 4.0 million with full range), so the test uses conversions with no loss:
  - Rows of a multiple of 16 bytes (112 cases): the output bytes are read as Y42B with a width of R/2, where R is the row size in bytes. Y42B then has no row padding, and the sink hashes all output bytes in order, alpha included.
  - GRAY8 (24 cases): `videoconvert` to Y444 (Y is the gray value, U and V are 128).
  - RGB formats (44 cases): `videoconvert` to planar GBR (no color matrix), read as Y444, which has the same layout. The checksum covers G, B and R; it has no alpha. `videoconvert` extends 5 and 6 bit values by bit replication.
  `make_vectors.py` writes the method and the expected checksum of each case.
- validateflow from gst-devtools (`make test-validate`): `tests/validate/VECTOR.validatetest` sends a vector through all cases (`tee`) and records the events and buffers on the source pad of each element: caps, segment, timestamps, flags, metas and the MD5 of each buffer. `tests/validate/VECTOR/flow-expectations/` holds the expected records. validateflow takes the checksum of the whole buffer, so the tests use only the cases with no row padding (rows of a multiple of 4 bytes). `make_vectors.py --check` compares each buffer checksum in these files with the reference model.

Ubuntu 24.04 has no package for gst-devtools. To build `gst-validate-1.0` (about 10 seconds) and run the validateflow tests:

```bash
sudo apt-get install meson ninja-build libjson-glib-dev
bash tests/build_devtools.sh ~/gst-devtools
GST_DEVTOOLS=~/gst-devtools make test-validate
```

`tests/build_devtools.sh` builds gst-devtools 1.24.2, the version of GStreamer in Ubuntu 24.04. For another GStreamer version, set `DEVTOOLS_VERSION` and `DEVTOOLS_SHA256`.

To add a vector or a case, edit `make_vectors.py`, then run:

```bash
python3 tests/vectors/make_vectors.py
GST_DEVTOOLS=~/gst-devtools make validate-expectations
```

The first command writes the vectors, `vectors.txt` and the `.validatetest` files. The second command writes the validateflow expectation files and compares their checksums with the reference model. Examine the changes in the expectation files before you commit them.

## Benchmarks

`make bench` (or `bash bench/run.sh`) measures 1920x1080 frames:

- Kernels (`bench/bench_kernels.c`): each version of each kernel. On aarch64 it also measures two other NEON versions of the GRAY16 -> GRAY8 mapping: `neon-q8` (8-bit factor, error up to 57 levels) and `neon-norm16` (16-bit factor and a rounding shift). The process runs on one CPU. Each round takes one sample of every version in random order. The table shows the median of the rounds with a 95% confidence interval, the median of the per-round time ratios to the C version, and the maximum error against the C version.
- Elements (`bench/bench.c`): time per frame of each element, for the plugin built with SIMD kernels (`simd`), with C kernels only (`c`) and, if `BASE_REF` is set, from that git ref (`base`). Ratios are paired by round.

Environment variables: `OUT` (default `bench/out`), `KERNEL_ROUNDS` (default 31), `RUNS` (default 15), `FRAMES` (default 300), `BASE_REF`.

The workflow `.github/workflows/bench.yml` runs the benchmarks on x86-64 and arm64 runners and compares with the previous commit. The results are in the job summary and in the artifacts.

Element times also depend on the placement of code and data in memory. On some machines, two builds that run the same number of instructions differ by up to 30%. To compare kernel versions, use the kernel benchmark.

To measure the kernels on another device (for example a board or an Android phone with Cortex-A53 or Cortex-A55 cores), build a static binary and run it on each CPU type of the device. The bench workflow also uploads the aarch64 binary as an artifact.

```bash
make bench/bench_kernels-static          # on an aarch64 host
adb push bench/bench_kernels-static bench/device_run.sh /data/local/tmp/
adb shell "cd /data/local/tmp && chmod +x bench_kernels-static && sh device_run.sh ./bench_kernels-static"
```

`bench/layout.sh REF...` measures how much code placement alone changes the element times. For each git ref it links the same objects with a pad of 0 to 112 bytes before them (environment variable `PADS`), so only the code address changes. A difference between refs that is smaller than the spread over pads is not evidence of a code change. The workflow `.github/workflows/layout.yml` runs it on x86-64 and arm64.

`bench/noise.sh PLUGIN_DIR` runs one build many times with different CPU pinning (none, one CPU, two SMT siblings, two cores) and frame sizes (1920x1080 and 320x240), and reports the spread of the time per frame and, if perf has hardware counters, of cycles and instructions.

## SIMD backends and performance

The pixel kernels are in `gray16kernels.c`. Each kernel has a C version and an accelerated version. Both give the same bytes.

| Kernel | aarch64 | armv7 with NEON | x86-64 and other GCC/Clang targets |
|---|---|---|---|
| min/max (auto range) | NEON | GNU vector | GNU vector |
| AND/OR (bit window) | NEON | NEON | GNU vector |
| GRAY16 -> GRAY8 mapping | NEON | C | C |
| bit window extraction | NEON | NEON | GNU vector |

- `make SIMD=0` builds the C kernels only. Big-endian hosts use the C kernels.
- GRAY16 -> GRAY8 mapping: `(t * s + 2^15) >> 16` with `t = v - min` and `s = round(255 * 2^16 / (max - min))`. The result differs from exact rounding by 1 level at most.
- Manual mode with the full range [0, 65535] uses `v >> 8`.
- 32-bit color output uses a packed 65536-entry LUT. The element builds it again when the range, palette or format changes.

## NEON build notes

- aarch64: NEON is enabled by default; no extra flags required.
- armv7 (32-bit): enable NEON if available, for example:

```bash
make CFLAGS+=" -mfpu=neon -mfloat-abi=hard "
```

If NEON is unavailable, the plugin falls back to scalar paths automatically.

## Environment variables

- `GST_PLUGIN_PATH`: include the build dir or install dir so GStreamer finds the plugin.
- `GST_DEBUG`: set to `gray16norm:LEVEL` (e.g., `gray16norm:4`) for plugin logs.
- Optional: `GST_DEBUG_FILE=debug.log` to save logs to a file.

## Project structure

```
.
|-- Makefile              # build, test and benchmark targets
|-- README.md             # this document
|-- gstgray16plugin.c     # plugin registration
|-- gstgray16norm.c       # GRAY8 and RGB output implementation
|-- gstgray16window.c     # GRAY16 -> GRAY8 bit-window extractor
|-- gstgray16color.c      # direct GRAY16 -> RGB via LUT
|-- gstgray16filter.[ch]  # base class: caps, DMABuf and buffer allocation
|-- gray16kernels.[ch]    # pixel kernels: C and SIMD versions
|-- lut_gen.py            # palette LUT header generator
|-- tests/
|   |-- check/            # GstCheck kernel, element, caps, vector and DMABuf tests
|   |-- vectors/          # test vectors and their reference model
|   |-- validate/         # validateflow tests and expectation files
|   |-- validate.sh       # run the validateflow tests
|   |-- build_devtools.sh # build gst-validate-1.0 from source
|   |-- smoke.sh
|   `-- functional.sh
`-- bench/                # kernel and element benchmarks
```

## Code style and linters

We follow common GStreamer C conventions. Formatting is approximated via clang-format (GNU-like profile, 2-space indentation).

- Formatting:
  - `.clang-format`, `.editorconfig`
  - `make format`, `make check-format`
- Linting:
  - `.clang-tidy`
  - `make lint`
- Combined: `make style`

English-only requirement: All documentation, comments, and commit messages must be in English.

## License

SPDX: LGPL-2.1-or-later. See source headers, `GST_PLUGIN_DEFINE`, and the `LICENSE` file.

## Troubleshooting

- If the plugin isn't discovered, dump the registry/search path:

```bash
GST_DEBUG=GST_REGISTRY:6 gst-inspect-1.0 gray16norm |& sed -n '1,120p'
```

- Remove registry cache when changing install paths:

```bash
rm -f ~/.cache/gstreamer-1.0/registry.*
```

- Increase plugin logs:

```bash
GST_DEBUG=gray16norm:6
export GST_DEBUG_FILE=debug.log   # optional
```
