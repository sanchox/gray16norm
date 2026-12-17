CC          ?= gcc
PKG_CONFIG  ?= pkg-config

# Plugin name (output .so)
TARGET      ?= libgstgray16norm.so
SRC         := gstgray16norm.c gstgray16window.c gstgray16color.c gstgray16plugin.c \
               gstgray16filter.c gray16kernels.c
OBJ         := $(SRC:.c=.o)

# Mandatory LUT headers (generated at build time)
LUT_HEADERS := \
  gray16_to_rgb_lut.h \
  gray16_to_rgb_lut_viridis.h \
  gray16_to_rgb_lut_magma.h \
  gray16_to_rgb_lut_jet.h \
  gray16_to_rgb_lut_prism.h

# Dependencies (gstreamer-allocators-1.0: DMABuf memory)
GST_DEPS    ?= gstreamer-1.0 gstreamer-video-1.0 gstreamer-allocators-1.0

# Flags
CSTD        ?= -std=gnu11
WARN        ?= -Wall -Wextra -Wformat=2 -Wshadow -Wpointer-arith -Wcast-qual -Wno-unused-parameter
OPT         ?= -O2
SANITIZERS  ?=
# SIMD=0 builds the C kernels only (reference build)
SIMD        ?= 1
ifeq ($(SIMD),0)
SIMD_CFLAGS := -DGRAY16_NO_SIMD
endif

GST_CFLAGS  ?= $(shell $(PKG_CONFIG) --cflags $(GST_DEPS))
GST_LIBS    ?= $(shell $(PKG_CONFIG) --libs $(GST_DEPS))

# Optional ARM tuning (can be overridden by environment)
ARCH        ?= $(shell uname -m)
ifeq ($(ARCH),aarch64)
# On aarch64 (ARMv8-A) NEON is baseline
ARCH_CFLAGS ?= -march=armv8-a+simd -mtune=cortex-a53
endif

# User CFLAGS, LDFLAGS and LDLIBS (environment or command line) are added
# to the required flags.
CFLAGS      ?=
LDFLAGS     ?=
LDLIBS      ?=
ALL_CFLAGS   = $(CSTD) $(WARN) $(OPT) -fPIC $(ARCH_CFLAGS) $(SIMD_CFLAGS) $(CFLAGS) $(GST_CFLAGS) $(SANITIZERS)
ALL_LDLIBS   = $(LDLIBS) $(GST_LIBS)

# Install path (typical user-local)
INSTALL_DIR ?= $(HOME)/.local/lib/gstreamer-1.0

.PHONY: all clean install uninstall debug \
        check coverage test test-smoke test-functional test-python test-build \
        test-validate validate-expectations test-all bench perf-check \
        format check-format lint style \
        generate-luts

all: $(TARGET)

$(TARGET): $(OBJ)
	$(CC) -shared $(SANITIZERS) $(LDFLAGS) -o $@ $^ $(ALL_LDLIBS)

%.o: %.c
	$(CC) $(ALL_CFLAGS) -c $< -o $@

# Ensure LUTs are present before compiling elements that use them
gstgray16norm.o: $(LUT_HEADERS) gray16kernels.h gstgray16filter.h
gstgray16color.o: $(LUT_HEADERS) gstgray16filter.h
gstgray16window.o: gray16kernels.h gstgray16filter.h
gray16kernels.o: gray16kernels.h
gstgray16filter.o: gstgray16filter.h

# One run of lut_gen.py makes all headers. A stamp file does this with all
# GNU make versions; a missing header runs the generator again.
LUT_STAMP   := lut_gen.stamp

$(LUT_STAMP): lut_gen.py $(wildcard palettes/*.txt)
	@echo "Generating LUT headers (turbo, viridis, magma, jet, prism)..."
	@python3 lut_gen.py --all
	@touch $@

$(LUT_HEADERS): $(LUT_STAMP)
	@test -f $@ || { $(RM) $(LUT_STAMP); $(MAKE) --no-print-directory $(LUT_STAMP); }

install: $(TARGET)
	@echo "Installing to $(INSTALL_DIR)..."
	install -d "$(INSTALL_DIR)"
	install -m 0644 "$(TARGET)" "$(INSTALL_DIR)/"
	@echo "Done. You may need: export GST_PLUGIN_PATH=\"$(INSTALL_DIR)\""

uninstall:
	$(RM) -f "$(INSTALL_DIR)/$(TARGET)"

clean:
	$(RM) -f $(OBJ) $(TARGET) $(LUT_HEADERS) $(LUT_STAMP) $(CHECK_PROGS) $(BENCH_PROG) \
		$(BENCH_PROG)-static \
		$(TESTS_DIR)/check/registry.bin *.gcda *.gcno \
		$(TESTS_DIR)/check/*.gcda $(TESTS_DIR)/check/*.gcno \
		$(TESTS_DIR)/check/elements/*.gcda $(TESTS_DIR)/check/elements/*.gcno

# Quick build with sanitizers
debug:
	$(MAKE) clean
	$(MAKE) OPT="-O0 -g" SANITIZERS="-fsanitize=address,undefined"

TESTS_DIR := tests

# Test entry points
# Unit and element tests (GstCheck)
CHECK_CFLAGS ?= $(shell $(PKG_CONFIG) --cflags gstreamer-check-1.0)
CHECK_LIBS   ?= $(shell $(PKG_CONFIG) --libs gstreamer-check-1.0)
BENCH_PROG   := bench/bench_kernels
CHECK_PROGS  := $(TESTS_DIR)/check/kernels \
                $(TESTS_DIR)/check/elements/gray16norm \
                $(TESTS_DIR)/check/elements/gray16color \
                $(TESTS_DIR)/check/elements/gray16window \
                $(TESTS_DIR)/check/elements/caps \
                $(TESTS_DIR)/check/elements/vectors \
                $(TESTS_DIR)/check/elements/dmabuf

$(TESTS_DIR)/check/kernels: $(TESTS_DIR)/check/kernels.c gray16kernels.o
	$(CC) $(ALL_CFLAGS) $(CHECK_CFLAGS) -I. -o $@ $< gray16kernels.o \
		$(SANITIZERS) $(LDFLAGS) $(CHECK_LIBS) $(ALL_LDLIBS)

$(TESTS_DIR)/check/elements/%: $(TESTS_DIR)/check/elements/%.c \
		$(TESTS_DIR)/check/elements/common.h $(LUT_HEADERS)
	$(CC) $(ALL_CFLAGS) $(CHECK_CFLAGS) -I. -o $@ $< \
		$(SANITIZERS) $(LDFLAGS) $(CHECK_LIBS) $(ALL_LDLIBS)

check: $(TARGET) $(CHECK_PROGS)
	@set -e; for t in $(CHECK_PROGS); do \
	  echo "[check] $$t"; \
	  GST_PLUGIN_PATH_1_0="$(CURDIR)" GST_REGISTRY_FORK=no \
	  GST_REGISTRY_1_0="$(CURDIR)/$(TESTS_DIR)/check/registry.bin" \
	  ./$$t; \
	done

# Line and branch coverage of "make check" (needs gcovr)
coverage:
	$(MAKE) clean
	$(MAKE) check OPT="-O0 -g" SANITIZERS="--coverage"
	gcovr --root . --filter 'gst.*\.c' --filter 'gray16kernels\.c' \
		--txt --print-summary

test: test-smoke

test-smoke:
	@bash "$(TESTS_DIR)/smoke.sh"

test-functional:
	@bash "$(TESTS_DIR)/functional.sh"

test-python:
	@python3 -m unittest discover -s $(TESTS_DIR) -p 'test_*.py'

test-build:
	@bash "$(TESTS_DIR)/build.sh"

# validateflow tests (needs gst-validate-1.0, see tests/build_devtools.sh)
test-validate: $(TARGET)
	@bash "$(TESTS_DIR)/validate.sh"

# Write the validateflow expectation files again and compare their
# checksums with the reference model
validate-expectations: $(TARGET)
	@bash "$(TESTS_DIR)/validate.sh" --generate
	@python3 "$(TESTS_DIR)/vectors/make_vectors.py" --check

test-all: check test-python test-build test-validate test-smoke test-functional

$(BENCH_PROG): bench/bench_kernels.c gray16kernels.o gray16kernels.h
	$(CC) $(ALL_CFLAGS) -I. \
		-DBENCH_CFLAGS='"$(CSTD) $(OPT) $(ARCH_CFLAGS) $(SIMD_CFLAGS) $(CFLAGS)"' \
		-o $@ $< gray16kernels.o $(SANITIZERS) $(LDFLAGS) $(ALL_LDLIBS) -lm

# Static kernel benchmark for other devices (libc only)
$(BENCH_PROG)-static: bench/bench_kernels.c gray16kernels.c gray16kernels.h
	$(CC) $(CSTD) $(WARN) $(OPT) $(ARCH_CFLAGS) $(SIMD_CFLAGS) $(CFLAGS) \
		$(shell $(PKG_CONFIG) --cflags glib-2.0) -I. \
		-DBENCH_CFLAGS='"$(CSTD) $(OPT) $(ARCH_CFLAGS) $(SIMD_CFLAGS) $(CFLAGS)"' \
		-static -o $@ bench/bench_kernels.c gray16kernels.c $(LDFLAGS) -lm

bench:
	@bash bench/run.sh

# Instructions per frame against BASE_REF (default HEAD)
BASE_REF ?= HEAD
perf-check:
	@bash bench/perf_check.sh "$(BASE_REF)"

# Code style helpers
format:
	@if command -v clang-format >/dev/null; then \
	  clang-format -i $(SRC); \
	else \
	  echo "SKIP: clang-format not found"; \
	fi

check-format:
	@if command -v clang-format >/dev/null; then \
	  clang-format --dry-run -Werror $(SRC); \
	else \
	  echo "SKIP: clang-format not found"; \
	fi

lint:
	@if command -v clang-tidy >/dev/null; then \
	  clang-tidy $(SRC) -- $(CSTD) -fPIC $$($(PKG_CONFIG) --cflags $(GST_DEPS)); \
	else \
	  echo "SKIP: clang-tidy not found"; \
	fi

style: check-format lint

# Generate LUT headers (requires python3)
generate-luts: $(LUT_HEADERS)
