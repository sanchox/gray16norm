// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Kernel benchmark: time per 1920x1080 frame of each kernel version.
 *
 * Method:
 * - The process runs on one CPU.
 * - One sample is the mean time of N calls. N is set so that one sample
 *   of the C version takes about --sample-ms.
 * - Each round takes one sample of every version, in random order.
 * - The result is the median of the rounds with a 95% confidence interval
 *   (order statistics), and the median of the per-round ratios to the
 *   C version (paired, so slow drift of the machine cancels out).
 *
 * Usage: bench_kernels [--rounds N] [--sample-ms MS] [--csv FILE]
 *
 * Uses libc only (no GLib calls), so it links statically for other
 * devices: make bench/bench_kernels-static
 */

#define _GNU_SOURCE /* NOLINT(bugprone-reserved-identifier): sched_getcpu */
#include <math.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "gray16kernels.h"

#if !defined(GRAY16_NO_SIMD) && defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#define BENCH_NEON_VARIANTS 1
#endif

#define WIDTH 1920
#define HEIGHT 1080
#define LO 12345
#define HI 54321
#define SHIFT 4
#define MAX_VERSIONS 4
#define MAX_ROUNDS 1001

static const guint8 *src;
static guint8 *dst;
static const gsize src_stride = (gsize) WIDTH * 2, dst_stride = WIDTH;
static volatile guint32 sink;
static guint32 rng_state = 1;

/* xorshift32: integer in [lo, hi) */
static guint32
rng_range (guint32 lo, guint32 hi)
{
  rng_state ^= rng_state << 13;
  rng_state ^= rng_state >> 17;
  rng_state ^= rng_state << 5;
  return lo + rng_state % (hi - lo);
}

#if defined(BENCH_NEON_VARIANTS)
/* Q8 factor with vmull_u16: max error 57 levels. */
static void
norm8_neon_q8 (const guint8 * s, gsize ss, guint8 * d, gsize ds, gsize w,
    gsize h, guint16 lo, guint16 hi)
{
  const guint32 range = (guint32) (hi - lo);
  const uint16x4_t vscale = vdup_n_u16 ((guint16) (((255u << 8) + (range >> 1))
          / range));
  const uint16x8_t vlo = vdupq_n_u16 (lo), vrange = vdupq_n_u16 (range);
  const uint32x4_t vround = vdupq_n_u32 (128u);

  for (gsize y = 0; y < h; y++) {
    const guint16 *in = (const guint16 *) (s + y * ss);
    guint8 *out = d + y * ds;
    for (gsize x = 0; x + 8 <= w; x += 8) {
      const uint16x8_t t = vminq_u16 (vqsubq_u16 (vld1q_u16 (in + x), vlo),
          vrange);
      const uint32x4_t l = vaddq_u32 (vmull_u16 (vget_low_u16 (t), vscale),
          vround);
      const uint32x4_t u = vaddq_u32 (vmull_u16 (vget_high_u16 (t), vscale),
          vround);
      vst1_u8 (out + x, vqmovn_u16 (vcombine_u16 (vshrn_n_u32 (l, 8),
                  vshrn_n_u32 (u, 8))));
    }
  }
}

/* Normalized 16-bit factor (2^15 <= scale < 2^16), vmull_u16 and a
 * rounding shift. */
static void
norm8_neon_norm16 (const guint8 * s, gsize ss, guint8 * d, gsize ds, gsize w,
    gsize h, guint16 lo, guint16 hi)
{
  const guint32 range = (guint32) (hi - lo);
  int sh = 0;
  while ((((guint64) 255 << (sh + 1)) + (range >> 1)) / range < 65536u)
    sh++;
  const uint16x4_t vscale = vdup_n_u16 ((guint16) ((((guint64) 255 << sh) +
              (range >> 1)) / range));
  const uint16x8_t vlo = vdupq_n_u16 (lo), vrange = vdupq_n_u16 (range);
  const int32x4_t vshift = vdupq_n_s32 (-sh);

  for (gsize y = 0; y < h; y++) {
    const guint16 *in = (const guint16 *) (s + y * ss);
    guint8 *out = d + y * ds;
    for (gsize x = 0; x + 8 <= w; x += 8) {
      const uint16x8_t t = vminq_u16 (vqsubq_u16 (vld1q_u16 (in + x), vlo),
          vrange);
      const uint32x4_t l = vrshlq_u32 (vmull_u16 (vget_low_u16 (t), vscale),
          vshift);
      const uint32x4_t u = vrshlq_u32 (vmull_u16 (vget_high_u16 (t), vscale),
          vshift);
      vst1_u8 (out + x, vqmovn_u16 (vcombine_u16 (vqmovn_u32 (l),
                  vqmovn_u32 (u))));
    }
  }
}
#endif

typedef void (*Norm8Fn) (const guint8 *, gsize, guint8 *, gsize, gsize, gsize,
    guint16, guint16);
typedef void (*ReduceFn) (const guint8 *, gsize, gsize, gsize, guint16 *,
    guint16 *);
typedef void (*Window8Fn) (const guint8 *, gsize, guint8 *, gsize, gsize,
    gsize, guint);
typedef void (*AnyFn) (void);

typedef struct {
  const gchar *kernel;
  const gchar *version;
  void (*run) (AnyFn fn);
  AnyFn fn;
} Version;

static void
run_reduce (AnyFn fn)
{
  guint16 a, b;
  ((ReduceFn) fn) (src, src_stride, WIDTH, HEIGHT, &a, &b);
  sink += a + b;
}

static void
run_norm8 (AnyFn fn)
{
  ((Norm8Fn) fn) (src, src_stride, dst, dst_stride, WIDTH, HEIGHT, LO, HI);
  sink += dst[WIDTH / 2];
}

static void
run_window8 (AnyFn fn)
{
  ((Window8Fn) fn) (src, src_stride, dst, dst_stride, WIDTH, HEIGHT, SHIFT);
  sink += dst[WIDTH / 2];
}

static double
now_ns (void)
{
  struct timespec ts;
  clock_gettime (CLOCK_MONOTONIC, &ts);
  return (double) ts.tv_sec * 1e9 + (double) ts.tv_nsec;
}

static double
sample_ns (const Version * v, guint iters)
{
  const double t0 = now_ns ();
  for (guint i = 0; i < iters; i++)
    v->run (v->fn);
  return (now_ns () - t0) / iters;
}

static int
cmp_double (const void *a, const void *b)
{
  const double x = *(const double *) a, y = *(const double *) b;
  return (x > y) - (x < y);
}

/* Median and 95% confidence interval of the median (order statistics) */
static void
median_ci (const double *v, guint n, double *med, double *lo, double *hi)
{
  double *s = malloc (n * sizeof (double));
  memcpy (s, v, n * sizeof (double));
  qsort (s, n, sizeof (double), cmp_double);
  *med = n % 2 ? s[n / 2] : (s[n / 2 - 1] + s[n / 2]) / 2;
  const double half = 0.98 * sqrt ((double) n);
  gint l = (gint) floor (n / 2.0 - half), h = (gint) ceil (n / 2.0 + half) - 1;
  *lo = s[CLAMP (l, 0, (gint) n - 1)];
  *hi = s[CLAMP (h, 0, (gint) n - 1)];
  free (s);
}

static int
max_error_vs_c (Norm8Fn fn)
{
  guint8 *ref = malloc (dst_stride * HEIGHT);
  int err = 0;
  gray16_norm8_c (src, src_stride, ref, dst_stride, WIDTH, HEIGHT, LO, HI);
  fn (src, src_stride, dst, dst_stride, WIDTH, HEIGHT, LO, HI);
  for (gsize i = 0; i < dst_stride * HEIGHT; i++)
    err = MAX (err, abs ((int) dst[i] - (int) ref[i]));
  free (ref);
  return err;
}

int
main (int argc, char **argv)
{
  guint rounds = 31;
  double sample_ms = 20;
  const gchar *csv_path = NULL;

  for (int i = 1; i + 1 < argc; i += 2) {
    if (!strcmp (argv[i], "--rounds"))
      rounds = (guint) CLAMP (strtoul (argv[i + 1], NULL, 10), 3, MAX_ROUNDS);
    else if (!strcmp (argv[i], "--sample-ms"))
      sample_ms = strtod (argv[i + 1], NULL);
    else if (!strcmp (argv[i], "--csv"))
      csv_path = argv[i + 1];
  }

  cpu_set_t set;
  CPU_ZERO (&set);
  CPU_SET (sched_getcpu (), &set);
  if (sched_setaffinity (0, sizeof (set), &set) != 0)
    fprintf (stderr, "warning: cannot pin to one CPU\n");

  guint16 *frame = malloc ((gsize) WIDTH * HEIGHT * sizeof (guint16));
  for (gsize i = 0; i < (gsize) WIDTH * HEIGHT; i++)
    frame[i] = GUINT16_TO_LE ((guint16) rng_range (LO, HI + 1));
  src = (const guint8 *) frame;
  dst = malloc (dst_stride * HEIGHT);

  const Version versions[] = {
    {"minmax", "c", run_reduce, (AnyFn) gray16_minmax_c},
    {"minmax", "simd", run_reduce, (AnyFn) gray16_minmax_simd},
    {"and_or", "c", run_reduce, (AnyFn) gray16_and_or_c},
    {"and_or", "simd", run_reduce, (AnyFn) gray16_and_or_simd},
    {"window8", "c", run_window8, (AnyFn) gray16_window8_c},
    {"window8", "simd", run_window8, (AnyFn) gray16_window8_simd},
    {"norm8", "c", run_norm8, (AnyFn) gray16_norm8_c},
    {"norm8", "simd", run_norm8, (AnyFn) gray16_norm8_simd},
#if defined(BENCH_NEON_VARIANTS)
    {"norm8", "neon-q8", run_norm8, (AnyFn) norm8_neon_q8},
    {"norm8", "neon-norm16", run_norm8, (AnyFn) norm8_neon_norm16},
#endif
  };
  const guint nv = G_N_ELEMENTS (versions);
  const gchar *backend[] = {
    gray16_kernel_backend (GRAY16_KERNEL_MINMAX),
    gray16_kernel_backend (GRAY16_KERNEL_AND_OR),
    gray16_kernel_backend (GRAY16_KERNEL_WINDOW8),
    gray16_kernel_backend (GRAY16_KERNEL_NORM8),
  };

  printf ("compiler: %s\n", __VERSION__);
#if defined(BENCH_CFLAGS)
  printf ("flags: %s\n", BENCH_CFLAGS);
#endif
  printf ("frame: %dx%d, rounds: %u, sample: %.0f ms\n\n", WIDTH, HEIGHT,
      rounds, sample_ms);

  /* warm up and calibrate per kernel on the C version */
  guint iters[G_N_ELEMENTS (versions)];
  for (guint v = 0; v < nv; v++) {
    if (strcmp (versions[v].version, "c") != 0)
      continue;
    double t = 0;
    for (int k = 0; k < 3; k++)
      t = sample_ns (&versions[v], 2);
    guint n = (guint) MAX (1.0, sample_ms * 1e6 / t);
    for (guint w = 0; w < nv; w++)
      if (!strcmp (versions[w].kernel, versions[v].kernel))
        iters[w] = n;
  }
  for (guint v = 0; v < nv; v++)
    sample_ns (&versions[v], 2);

  double *t = calloc ((gsize) nv * rounds, sizeof (double));
  guint order[G_N_ELEMENTS (versions)];
  for (guint v = 0; v < nv; v++)
    order[v] = v;
  for (guint r = 0; r < rounds; r++) {
    for (guint i = nv - 1; i > 0; i--) {
      const guint j = rng_range (0, i + 1);
      const guint x = order[i];
      order[i] = order[j];
      order[j] = x;
    }
    for (guint i = 0; i < nv; i++)
      t[order[i] * rounds + r] = sample_ns (&versions[order[i]],
          iters[order[i]]);
  }

  FILE *csv = csv_path ? fopen (csv_path, "w") : NULL;
  if (csv) {
    fprintf (csv, "kernel,version,round,ns_per_frame\n");
    for (guint v = 0; v < nv; v++)
      for (guint r = 0; r < rounds; r++)
        fprintf (csv, "%s,%s,%u,%.1f\n", versions[v].kernel,
            versions[v].version, r, t[v * rounds + r]);
    fclose (csv);
  }

  printf ("| kernel | version | backend | ms/frame (95%% CI) | time / c "
      "(95%% CI) | max error vs c |\n");
  printf ("|---|---|---|---|---|---|\n");
  for (guint v = 0; v < nv; v++) {
    guint c = 0;
    for (guint w = 0; w < nv; w++)
      if (!strcmp (versions[w].kernel, versions[v].kernel) &&
          !strcmp (versions[w].version, "c"))
        c = w;
    double med, lo, hi, rmed, rlo, rhi, ratio[MAX_ROUNDS];
    median_ci (t + (gsize) v * rounds, rounds, &med, &lo, &hi);
    for (guint r = 0; r < rounds; r++)
      ratio[r] = t[v * rounds + r] / t[c * rounds + r];
    median_ci (ratio, rounds, &rmed, &rlo, &rhi);

    const gchar *be = "c";
    if (!strcmp (versions[v].version, "simd"))
      be = backend[v / 2];
    else if (strcmp (versions[v].version, "c") != 0)
      be = "neon";
    gchar err[16] = "0";
    if (!strcmp (versions[v].kernel, "norm8"))
      snprintf (err, sizeof (err), "%d", max_error_vs_c ((Norm8Fn)
              versions[v].fn));
    printf ("| %s | %s | %s | %.3f (%.3f..%.3f) | %.3f (%.3f..%.3f) | %s |\n",
        versions[v].kernel, versions[v].version, be, med / 1e6, lo / 1e6,
        hi / 1e6, rmed, rlo, rhi, err);
  }

#if defined(BENCH_NEON_VARIANTS)
  /* cost of the exact Q16 kernel relative to the Q8 kernel */
  {
    guint s = 0, q = 0;
    for (guint v = 0; v < nv; v++) {
      if (!strcmp (versions[v].version, "simd")
          && !strcmp (versions[v].kernel, "norm8"))
        s = v;
      if (!strcmp (versions[v].version, "neon-q8"))
        q = v;
    }
    double ratio[MAX_ROUNDS], med, lo, hi;
    for (guint r = 0; r < rounds; r++)
      ratio[r] = t[s * rounds + r] / t[q * rounds + r];
    median_ci (ratio, rounds, &med, &lo, &hi);
    printf ("\nnorm8 simd / neon-q8: %.3f (95%% CI %.3f..%.3f)\n", med, lo,
        hi);
  }
#endif

  free (t);
  free (frame);
  free (dst);
  return sink == 0x12345678 ? 1 : 0;
}
