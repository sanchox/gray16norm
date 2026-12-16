// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Kernel tests: the accelerated kernels (_simd) must give the same bytes
 * as the C kernels (_c), and the C kernels must match exact arithmetic.
 */

#include <gst/check/gstcheck.h>
#include <string.h>

#include "gray16kernels.h"

#define SRC_PAD 0xa5a5
#define DST_PAD 0x5a

typedef struct {
  gsize width, height, stride;
  guint8 *alloc;
  guint8 *data;
} Plane;

/* Plane with "offset" bytes from a 16-byte boundary. Row padding is
 * filled with "pad16" (source) or "pad8" (destination). */
static Plane
plane_new (gsize width, gsize height, gsize bytes_per_px, gsize extra,
    gsize offset, gboolean is_src)
{
  Plane p;
  p.width = width;
  p.height = height;
  p.stride = width * bytes_per_px + extra;
  p.alloc = g_malloc (p.stride * height + offset + 16);
  p.data = p.alloc + ((16 - (GPOINTER_TO_SIZE (p.alloc) & 15)) & 15) + offset;
  if (is_src) {
    for (gsize i = 0; i + 1 < p.stride * height; i += 2)
      GST_WRITE_UINT16_LE (p.data + i, SRC_PAD);
  } else {
    memset (p.data, DST_PAD, p.stride * height);
  }
  return p;
}

static void
plane_free (Plane * p)
{
  g_free (p->alloc);
}

static void
plane_set (Plane * p, gsize x, gsize y, guint16 v)
{
  GST_WRITE_UINT16_LE (p->data + y * p->stride + 2 * x, v);
}

static guint16
plane_get (const Plane * p, gsize x, gsize y)
{
  return GST_READ_UINT16_LE (p->data + y * p->stride + 2 * x);
}

static void
fill_random (GRand * rand, Plane * p, guint16 lo, guint16 hi)
{
  for (gsize y = 0; y < p->height; y++)
    for (gsize x = 0; x < p->width; x++)
      plane_set (p, x, y, (guint16) g_rand_int_range (rand, lo,
              (gint32) hi + 1));
}

static void
check_dst_padding (const Plane * d)
{
  for (gsize y = 0; y < d->height; y++)
    for (gsize i = d->width; i < d->stride; i++)
      fail_unless_equals_int (d->data[y * d->stride + i], DST_PAD);
}

/* Geometry cases: widths around the 8-pixel vector size, row padding,
 * and base pointers with 0 and 2 bytes offset. */
static const gsize widths[] = { 1, 2, 7, 8, 9, 15, 16, 17, 31, 33, 263 };
static const gsize heights[] = { 1, 3 };
static const gsize extras[] = { 0, 2, 30 };
static const gsize offsets[] = { 0, 2 };

#define N_GEOMETRIES (G_N_ELEMENTS (widths) * G_N_ELEMENTS (heights) * \
    G_N_ELEMENTS (extras) * G_N_ELEMENTS (offsets))

typedef struct {
  gsize width, height, extra, offset;
} Geometry;

static Geometry
geometry (guint i)
{
  Geometry g;
  g.offset = offsets[i % G_N_ELEMENTS (offsets)];
  i /= G_N_ELEMENTS (offsets);
  g.extra = extras[i % G_N_ELEMENTS (extras)];
  i /= G_N_ELEMENTS (extras);
  g.height = heights[i % G_N_ELEMENTS (heights)];
  i /= G_N_ELEMENTS (heights);
  g.width = widths[i];
  return g;
}

GST_START_TEST (test_backend)
{
  const gchar *names[] = { "minmax", "and_or", "norm8", "window8" };

  for (guint k = 0; k < G_N_ELEMENTS (names); k++)
    GST_INFO ("%s: %s", names[k], gray16_kernel_backend (k));
#if defined(GRAY16_NO_SIMD)
  for (guint k = 0; k < G_N_ELEMENTS (names); k++)
    fail_unless_equals_string (gray16_kernel_backend (k), "c");
#elif defined(__aarch64__)
  for (guint k = 0; k < G_N_ELEMENTS (names); k++)
    fail_unless_equals_string (gray16_kernel_backend (k), "neon");
#elif defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
  fail_unless_equals_string (gray16_kernel_backend (GRAY16_KERNEL_MINMAX),
      "gnu-vector");
  fail_unless_equals_string (gray16_kernel_backend (GRAY16_KERNEL_AND_OR),
      "gnu-vector");
  fail_unless_equals_string (gray16_kernel_backend (GRAY16_KERNEL_WINDOW8),
      "gnu-vector");
#endif
}

GST_END_TEST;

GST_START_TEST (test_minmax)
{
  GRand *rand = g_rand_new_with_seed (101);
  const guint16 ranges[][2] = { {0, 65535}, {1000, 1300}, {7, 7},
  {65535, 65535}, {0, 0}
  };

  for (guint gi = 0; gi < N_GEOMETRIES; gi++) {
    const Geometry g = geometry (gi);
    const gsize w = g.width, h = g.height, e = g.extra, o = g.offset;
    for (guint r = 0; r < G_N_ELEMENTS (ranges); r++) {
      Plane s = plane_new (w, h, 2, e, o, TRUE);
      guint16 lo = 0xffff, hi = 0, c_lo, c_hi, v_lo, v_hi;

      fill_random (rand, &s, ranges[r][0], ranges[r][1]);
      /* extremes in the last pixel exercise the scalar tail */
      plane_set (&s, w - 1, h - 1, ranges[r][0]);
      for (gsize y = 0; y < h; y++)
        for (gsize x = 0; x < w; x++) {
          lo = MIN (lo, plane_get (&s, x, y));
          hi = MAX (hi, plane_get (&s, x, y));
        }
      gray16_minmax_c (s.data, s.stride, w, h, &c_lo, &c_hi);
      gray16_minmax_simd (s.data, s.stride, w, h, &v_lo, &v_hi);
      fail_unless_equals_int (c_lo, lo);
      fail_unless_equals_int (c_hi, hi);
      fail_unless_equals_int (v_lo, lo);
      fail_unless_equals_int (v_hi, hi);
      plane_free (&s);
    }
  }
  g_rand_free (rand);
}

GST_END_TEST;

GST_START_TEST (test_and_or)
{
  GRand *rand = g_rand_new_with_seed (102);
  const guint16 ranges[][2] = { {0, 65535}, {0x0300, 0x0aff}, {0x1234, 0x1234}
  };

  for (guint gi = 0; gi < N_GEOMETRIES; gi++) {
    const Geometry g = geometry (gi);
    const gsize w = g.width, h = g.height, e = g.extra, o = g.offset;
    for (guint r = 0; r < G_N_ELEMENTS (ranges); r++) {
      Plane s = plane_new (w, h, 2, e, o, TRUE);
      guint16 a = 0xffff, b = 0, c_a, c_o, v_a, v_o;

      fill_random (rand, &s, ranges[r][0], ranges[r][1]);
      for (gsize y = 0; y < h; y++)
        for (gsize x = 0; x < w; x++) {
          a &= plane_get (&s, x, y);
          b |= plane_get (&s, x, y);
        }
      gray16_and_or_c (s.data, s.stride, w, h, &c_a, &c_o);
      gray16_and_or_simd (s.data, s.stride, w, h, &v_a, &v_o);
      fail_unless_equals_int (c_a, a);
      fail_unless_equals_int (c_o, b);
      fail_unless_equals_int (v_a, a);
      fail_unless_equals_int (v_o, b);
      plane_free (&s);
    }
  }
  g_rand_free (rand);
}

GST_END_TEST;

GST_START_TEST (test_window8)
{
  GRand *rand = g_rand_new_with_seed (103);

  for (guint gi = 0; gi < N_GEOMETRIES; gi++) {
    const Geometry g = geometry (gi);
    const gsize w = g.width, h = g.height, e = g.extra, o = g.offset;
    for (guint shift = 0; shift <= 15; shift++) {
      Plane s = plane_new (w, h, 2, e, o, TRUE);
      Plane dc = plane_new (w, h, 1, e, o, FALSE);
      Plane dv = plane_new (w, h, 1, e, o, FALSE);

      fill_random (rand, &s, 0, 65535);
      gray16_window8_c (s.data, s.stride, dc.data, dc.stride, w, h, shift);
      gray16_window8_simd (s.data, s.stride, dv.data, dv.stride, w, h, shift);
      for (gsize y = 0; y < h; y++)
        for (gsize x = 0; x < w; x++) {
          const gint want = (plane_get (&s, x, y) >> shift) & 0xff;
          fail_unless_equals_int (dc.data[y * dc.stride + x], want);
          fail_unless_equals_int (dv.data[y * dv.stride + x], want);
        }
      check_dst_padding (&dc);
      check_dst_padding (&dv);
      plane_free (&s);
      plane_free (&dc);
      plane_free (&dv);
    }
  }
  g_rand_free (rand);
}

GST_END_TEST;

/* round (t * 255 / (hi - lo)) with exact integer arithmetic */
static gint
exact_norm8 (guint16 v, guint16 lo, guint16 hi)
{
  const guint64 r = (guint64) hi - lo;
  if (v <= lo)
    return 0;
  if (v >= hi)
    return 255;
  return (gint) ((2 * ((guint64) v - lo) * 255 + r) / (2 * r));
}

/* The formula in gray16kernels.h, with 64-bit arithmetic */
static gint
spec_norm8 (guint16 v, guint16 lo, guint16 hi)
{
  const guint64 r = (guint64) hi - lo;
  if (v <= lo)
    return 0;
  if (v >= hi)
    return 255;
  const guint64 scale = ((255ull << 16) + r / 2) / r;
  return (gint) MIN ((((guint64) v - lo) * scale + (1ull << 15)) >> 16, 255);
}

static const guint16 norm8_ranges[][2] = {
  {0, 1}, {0, 2}, {0, 255}, {0, 256}, {1000, 1300}, {0, 4095},
  {1000, 20000}, {0, 40000}, {12345, 54321}, {0, 65535}, {65534, 65535},
  {1, 65535}, {32767, 32768},
};

GST_START_TEST (test_norm8_simd_matches_c)
{
  GRand *rand = g_rand_new_with_seed (104);

  for (guint gi = 0; gi < N_GEOMETRIES; gi++) {
    const Geometry g = geometry (gi);
    const gsize w = g.width, h = g.height, e = g.extra, o = g.offset;
    for (guint r = 0; r < G_N_ELEMENTS (norm8_ranges); r++) {
      const guint16 lo = norm8_ranges[r][0], hi = norm8_ranges[r][1];
      Plane s = plane_new (w, h, 2, e, o, TRUE);
      Plane dc = plane_new (w, h, 1, e, o, FALSE);
      Plane dv = plane_new (w, h, 1, e, o, FALSE);

      /* values below lo and above hi test the clamping */
      fill_random (rand, &s, lo > 100 ? lo - 100 : 0,
          hi < 65435 ? hi + 100 : 65535);
      gray16_norm8_c (s.data, s.stride, dc.data, dc.stride, w, h, lo, hi);
      gray16_norm8_simd (s.data, s.stride, dv.data, dv.stride, w, h, lo, hi);
      for (gsize y = 0; y < h; y++)
        fail_unless (memcmp (dc.data + y * dc.stride, dv.data + y * dv.stride,
                w) == 0, "range %u..%u w=%" G_GSIZE_FORMAT, lo, hi, w);
      check_dst_padding (&dc);
      check_dst_padding (&dv);
      plane_free (&s);
      plane_free (&dc);
      plane_free (&dv);
    }
  }
  g_rand_free (rand);
}

GST_END_TEST;

/* All 65536 input values as one 256 x 256 plane */
static Plane
all_values_plane (void)
{
  Plane s = plane_new (256, 256, 2, 0, 0, TRUE);
  for (guint v = 0; v < 65536; v++)
    plane_set (&s, v % 256, v / 256, (guint16) v);
  return s;
}

GST_START_TEST (test_norm8_all_values)
{
  Plane s = all_values_plane ();
  Plane dc = plane_new (256, 256, 1, 0, 0, FALSE);
  Plane dv = plane_new (256, 256, 1, 0, 0, FALSE);

  for (guint r = 0; r < G_N_ELEMENTS (norm8_ranges); r++) {
    const guint16 lo = norm8_ranges[r][0], hi = norm8_ranges[r][1];
    gint prev = 0;

    gray16_norm8_c (s.data, s.stride, dc.data, dc.stride, 256, 256, lo, hi);
    gray16_norm8_simd (s.data, s.stride, dv.data, dv.stride, 256, 256, lo,
        hi);
    fail_unless (memcmp (dc.data, dv.data, 65536) == 0);
    for (guint v = 0; v < 65536; v++) {
      const gint got = dc.data[v];
      const gint want = exact_norm8 ((guint16) v, lo, hi);
      fail_unless_equals_int (got, spec_norm8 ((guint16) v, lo, hi));
      fail_unless (ABS (got - want) <= 1, "range %u..%u v=%u got=%d want=%d",
          lo, hi, v, got, want);
      if (v <= lo || v >= hi)
        fail_unless_equals_int (got, want);
      fail_unless (got >= prev, "not monotonic at v=%u", v);
      prev = got;
    }
  }
  plane_free (&s);
  plane_free (&dc);
  plane_free (&dv);
}

GST_END_TEST;

/* Every range lo = 0, hi = 1..65535 at the values where rounding errors
 * are largest: just above lo, the middle, and just below hi. */
GST_START_TEST (test_norm8_every_range)
{
  Plane s = plane_new (9, 1, 2, 0, 0, TRUE);
  Plane dc = plane_new (9, 1, 1, 0, 0, FALSE);
  Plane dv = plane_new (9, 1, 1, 0, 0, FALSE);

  for (guint hi = 1; hi <= 65535; hi++) {
    const guint16 vals[9] = { 0, 1, (guint16) (hi / 3), (guint16) (hi / 2),
      (guint16) (hi / 2 + 1), (guint16) (2 * hi / 3), (guint16) (hi - 1),
      (guint16) hi, (guint16) (hi > 1 ? hi - 2 : 0)
    };
    for (guint i = 0; i < 9; i++)
      plane_set (&s, i, 0, vals[i]);
    gray16_norm8_c (s.data, s.stride, dc.data, dc.stride, 9, 1, 0, hi);
    gray16_norm8_simd (s.data, s.stride, dv.data, dv.stride, 9, 1, 0, hi);
    fail_unless (memcmp (dc.data, dv.data, 9) == 0, "hi=%u", hi);
    for (guint i = 0; i < 9; i++) {
      const gint want = exact_norm8 (vals[i], 0, hi);
      fail_unless_equals_int (dc.data[i], spec_norm8 (vals[i], 0, hi));
      fail_unless (ABS ((gint) dc.data[i] - want) <= 1,
          "hi=%u v=%u got=%u want=%d", hi, vals[i], dc.data[i], want);
    }
  }
  plane_free (&s);
  plane_free (&dc);
  plane_free (&dv);
}

GST_END_TEST;

static Suite *
kernels_suite (void)
{
  Suite *s = suite_create ("kernels");
  TCase *tc = tcase_create ("general");

  suite_add_tcase (s, tc);
  tcase_set_timeout (tc, 300);
  tcase_add_test (tc, test_backend);
  tcase_add_test (tc, test_minmax);
  tcase_add_test (tc, test_and_or);
  tcase_add_test (tc, test_window8);
  tcase_add_test (tc, test_norm8_simd_matches_c);
  tcase_add_test (tc, test_norm8_all_values);
  tcase_add_test (tc, test_norm8_every_range);
  return s;
}

GST_CHECK_MAIN (kernels);
