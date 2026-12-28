# gray16norm: GStreamer plugin for 16-bit grayscale video

Show and process 16-bit grayscale video (`GRAY16_LE`) in GStreamer pipelines: thermal cameras, scientific and industrial cameras, and other sensors with more than 8 bits per pixel.

`v4l2src` gives frames in the V4L2 `Y16` pixel format as `GRAY16_LE`. `videoconvert` keeps only the high byte of each pixel. When the values use a narrow part of the 16-bit range, as in the raw output of a thermal camera, the picture is almost black. The elements of this plugin stretch the range of each frame to 8 bits, or map it to false colors (colormaps).

| `videoconvert` | `gray16norm` | `gray16norm palette=turbo` |
|:---:|:---:|:---:|
| ![videoconvert output: an almost black frame](docs/img/videoconvert.png) | ![gray16norm output: the full GRAY8 range](docs/img/gray16norm.png) | ![gray16norm output with the turbo palette](docs/img/gray16norm-turbo.png) |

The input is a synthetic 16-bit frame with values from 7498 to 8271. `docs/make_images.py` makes these images with the plugin.

Elements:

- `gray16norm`: maps the range of each frame (auto range) or a fixed range to `GRAY8`, or to RGB with a palette: turbo, viridis, magma, jet, prism.
- `gray16color`: maps each 16-bit value directly to a palette color (65536-entry LUT), without normalization.
- `gray16window`: keeps the 8 bits that change in the frame (shift only).

Other features:

- SIMD kernels: NEON on ARM, GNU vector extensions on x86-64 and other targets. They give the same bytes as the C code.
- DMABuf input, and output into the buffer pools of downstream elements. CI runs pipelines without frame copies on virtual kernel drivers: V4L2 camera (vivid), V4L2 encoder (vicodec) and `kmssink` (vkms).
- GStreamer 1.14 to 1.28. CI builds and tests on Debian 10 to sid and Ubuntu 20.04 to 24.04, on x86-64, arm64 and armv7.

## Quick start

Build the plugin and show a V4L2 camera that gives `Y16` frames:

```bash
make
export GST_PLUGIN_PATH="$PWD${GST_PLUGIN_PATH:+:$GST_PLUGIN_PATH}"
gst-launch-1.0 v4l2src device=/dev/video0 ! video/x-raw,format=GRAY16_LE ! \
  gray16norm palette=turbo ! video/x-raw,format=RGBx ! videoconvert ! autovideosink
```

`gray16norm` gives `GRAY8` when the downstream caps allow it. To get the palette colors, set a caps filter with an RGB format after it, as above.

For a camera that gives `Y16_BE` (`GRAY16_BE`), put `videoconvert ! video/x-raw,format=GRAY16_LE` before the element.

Simple preview pipeline with a test source:

```bash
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
  - `video/x-raw,format={ RGB, BGR, RGBx, BGRx, RGBA, BGRA }` (the alpha or X byte is always 255)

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
- `alpha` (uint, 0..255, default: 255): for `RGBA/BGRA`. In `RGBx/BGRx` the X byte is always 255.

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

- Input: DMABuf memory in system-memory caps (for example `v4l2src io-mode=dmabuf`), and `video/x-raw(memory:DMABuf),format=GRAY16_LE` caps (the form before GStreamer 1.24, and of vendor elements). With GStreamer 1.26 or later, also `video/x-raw(memory:DMABuf),format=DMA_DRM,drm-format="R16 "` caps (GStreamer 1.24 has no DRM fourcc for GRAY16_LE). Only linear DMABufs (no DRM modifier): the CPU reads the pixels. GStreamer synchronizes the CPU access to DMABufs.
- Output: system-memory caps. The element writes into the buffers of the downstream pool (for example `kmssink`, V4L2 encoders and sinks with `io-mode` mmap or dmabuf, `waylandsink`, the NXP `vpuenc_*` and `imxvideoconvert_*` elements, the Rockchip `mpp*enc` encoders), or into the memory of the allocator that downstream proposes (for example the udmabuf allocator of `glupload` and `gtk4paintablesink` in GStreamer 1.28). The output is in DMABuf memory if downstream gives DMABufs. The element keeps the row padding and the address alignment of the downstream pool. Its own pool gives 64-byte aligned frames (the Rockchip RGA copies frames that are not 16-byte aligned).

Example (camera to V4L2 encoder, no copies: the encoder gives its buffers):

```bash
gst-launch-1.0 v4l2src io-mode=dmabuf ! video/x-raw,format=GRAY16_LE ! \
  gray16norm ! video/x-raw,format=GRAY8 ! \
  v4l2fwhtenc output-io-mode=mmap ! fakesink
```

With `output-io-mode=dmabuf-import`, a V4L2 encoder gives no buffers and needs DMABuf input; use `mmap` or `dmabuf`.

CPU access to DMABufs can be slow on some systems (uncached memory). Measure on the target device.

Vendor elements, from their source code (not tested on the hardware):

| Platform | Element | Formats of these elements that the elements here give | Buffers |
|---|---|---|---|
| NXP i.MX (imx-gst1.0-plugin) | `vpuenc_*` | i.MX 8M Mini (H1) and 8M Plus (VC8000E): `RGBx`, `BGRx`, `RGBA`, `BGRA`, `RGB16`, `BGR16`, `RGB15`; other encoders: YUV only | proposes a VPU pool (contiguous memory, aligned rows); copies other memory |
| NXP i.MX | `imxvideoconvert_g2d`, `imxvideoconvert_pxp` | the formats of the G2D or the PXP | proposes its pool; copies memory that is not contiguous or not aligned |
| Rockchip (gstreamer-rockchip) | `mpph264enc`, `mpph265enc` | `RGB`, `BGR`, `RGBx`, `BGRx`, `RGBA`, `BGRA`, `RGB16`, `BGR16`; no GRAY8 | proposes an MPP pool (DMABuf, aligned rows); imports aligned DMABufs, else copies |
| Rockchip | `rgavideoconvert` | `RGB`, `BGR`, `RGBx`, `BGRx`, `RGBA`, `BGRA`, `BGR16`; no GRAY8 | no pool; copies frames that are not 16-byte aligned |
| Allwinner (mainline) | `kmssink` (sun4i-drm) | the RGB formats of the display | proposes dumb buffers (tested with vkms) |
| Allwinner H3 (gst-plugin-cedar) | `cedar_h264enc` | NV12 only | no pool; always copies |

## LUT generation

LUT headers (65,536 RGB triplets per palette) are generated automatically at build time from the palette tables in `palettes/`. The build needs Python 3 only (no NumPy, no matplotlib), so it works on old systems and in cross builds (Yocto).

`palettes/NAME.txt` holds the 256 colors of a palette as 8-bit sRGB values (`round(255 * x)` of the matplotlib colormap), with its copyright holders and license. The LUT maps a 16-bit value `v` to the color `min(v * 256 // 65535, 255)`: the color that matplotlib gives for `v / 65535`. The tests compare every LUT entry with matplotlib 3.3 or later, if it is installed.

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

To write the colors of the palette tables from matplotlib again (needs matplotlib 3.3 or later and NumPy; the comment lines stay):

```bash
python3 lut_gen.py --update-palettes
```

Notes:
- Set `GST_DEBUG=gray16norm:4` to see transform logs.

## Build and install

Dependencies: GNU make, GStreamer 1.0 core and gst-plugins-base development packages (`gstreamer-1.0`, `gstreamer-video-1.0`, `gstreamer-allocators-1.0`), Python 3. The test tools also need NumPy (`tests/vectors/make_vectors.py`) and, for the palette checks, matplotlib 3.3 or newer.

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
- DMABuf tests (`tests/check/elements/dmabuf.c`): DMABuf input, output into the memory of a downstream allocator or pool, pools that change the config, DMA_DRM input caps and refused DRM modifiers. These tests use fake DMABufs (memfd files), so they run everywhere. With the kernel modules `vivid`, `vicodec` and `vkms`, more tests run real pipelines: camera to V4L2 encoder (`io-mode` mmap and dmabuf) and to `kmssink`. They fail if a copy is reported in the `GST_PERFORMANCE` log or if the output does not match the output for the same frame in system memory.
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
sudo chmod a+rw /dev/video* /dev/dri/card*
GRAY16_REQUIRE_DMABUF=1 make check
```

The workflow `.github/workflows/ci.yml` runs the tests on x86-64 and arm64 (GitHub-hosted runners), with SIMD on and off, and with sanitizers, compares the instruction counts with the previous commit (or the pull request base), and reports the coverage. It installs gst-plugins-bad, builds gst-devtools and sets `GRAY16_REQUIRE_TOOLS=1`. The `dmabuf` jobs load the virtual devices on the runners and run the real DMABuf tests. The `distro` jobs build and run `make check` (`tests/distro.sh`) in containers of Debian and Ubuntu releases with GStreamer 1.14 (Debian 10), 1.16 (Ubuntu 20.04), 1.18 (Debian 11), 1.20 (Ubuntu 22.04), 1.22 (Debian 12), 1.26 (Debian 13) and the newest (Debian unstable), on x86-64 and arm64, and Debian 12 on 32-bit ARM (QEMU) with and without NEON. These are the GStreamer versions of the NXP, Rockchip and Allwinner board support packages and distributions. The containers have Python 3 but no NumPy and no matplotlib: the build needs Python 3 only.

## Test vectors

`tests/vectors/` holds input frames (`*.gray16`, raw GRAY16_LE, frames one after the other) and `vectors.txt`, the expected output for each case. As with codec conformance streams, the expected values are MD5 checksums: one for each output frame and one for all output frames of a case, over the visible bytes of each row (no row padding). A numpy reference model of each element computes the expected values (`tests/vectors/make_vectors.py`); it does not use the C code. All builds (x86-64, aarch64, NEON, `SIMD=0`) must give the same bytes.

Vectors: all 65536 input values, a ramp with an odd width, 12-bit sensor noise, a 160x120 14-bit thermal-like frame, a narrow bit band, a flat frame, edge values, a checkerboard, and a four-frame sequence for `minmax-every-n`. Cases: 20 element configurations for each vector, 180 in total.

Three tests use the vectors:

- GstHarness (`make check`): all cases, MD5 of each frame. Input rows have different strides and padding.
- `videocodectestsink` from gst-plugins-bad 1.20 or later (`make check`): the MD5 of all frames of a case, as for codec conformance tests, for all 180 cases. This sink takes YUV formats only (I420 in all versions). A usual RGB to YUV conversion loses data (over all 2^24 colors, RGB to Y444 gives 2.7 million values with limited range, 4.0 million with full range), and `videoconvert` can change between versions (GStreamer 1.28 changed GRAY8 to Y444). So the test uses no conversion: `rawvideoparse` reads the output rows (R visible bytes, stride S, H rows) as I420 with a width of R and the stride S for all planes. The Y plane starts at the first row and covers every output byte, alpha included; the U and V planes start at row H/2, so that the frame size of `rawvideoparse` (from the last plane) is the size of the output frame. `make_vectors.py` writes the method and the expected checksum of each case.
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
- armv7 (32-bit): the compiler flags select the kernels. Without NEON flags (the default of Debian armhf), the build uses the GNU vector or C kernels. For a CPU with NEON (for example i.MX 6, Allwinner H3 and A20, Rockchip RK3288), add the flags:

```bash
make CFLAGS+=" -mfpu=neon -mfloat-abi=hard "
```

A build with NEON flags does not run on a CPU without NEON. CI tests armv7 with and without NEON (QEMU). Yocto builds give the flags of the machine.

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
|-- gstgray16filter.[ch]  # base class: caps and buffer allocation
|-- gray16kernels.[ch]    # pixel kernels: C and SIMD versions
|-- lut_gen.py            # palette LUT header generator
|-- palettes/             # palette tables (256 colors) and their licenses
|-- LICENSES/             # license texts of the palette tables
|-- docs/                 # README images and the script that makes them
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

LGPL-2.1-or-later (SPDX). `LICENSE` holds the text of the GNU LGPL version 2.1; the source headers give the SPDX identifier.

The palette tables in `palettes/` come from matplotlib and have their own licenses. Each file names its copyright holders and license (SPDX lines); `LICENSES/` holds the license texts. The plugin binary contains these colors (the LUT headers are made from them):

| Palette | Authors | License |
|---|---|---|
| turbo | Anton Mikhailov, Copyright 2019 Google LLC | Apache-2.0 (`LICENSES/Apache-2.0.txt`) |
| viridis | Nathaniel J. Smith, Stefan van der Walt, Eric Firing | CC0-1.0 (`LICENSES/CC0-1.0.txt`) |
| magma | Nathaniel J. Smith, Stefan van der Walt | CC0-1.0 (`LICENSES/CC0-1.0.txt`) |
| jet, prism | Copyright (c) 2012- Matplotlib Development Team; All Rights Reserved | Matplotlib license (`LICENSES/LicenseRef-Matplotlib.txt`) |

The tables are 8-bit values `round(255 * x)` of the floating point colors (the 256-entry lookup tables of the matplotlib colormaps).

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
