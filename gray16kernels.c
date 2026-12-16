// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Pixel kernels for GRAY16_LE planes: C versions and accelerated versions.
 */

#include "gray16kernels.h"

#include <string.h>

/* Vector paths load pixels in host byte order. */
#if !defined(GRAY16_NO_SIMD) && G_BYTE_ORDER == G_LITTLE_ENDIAN
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#define GRAY16_HAVE_NEON 1
#if defined(__aarch64__)
#define GRAY16_HAVE_NEON64 1
#endif
#endif
#if (defined(__GNUC__) || defined(__clang__)) && !defined(__IBMC__)
#define GRAY16_HAVE_GNU_VECTOR 1
typedef guint16 gray16_u16x8 __attribute__ ((vector_size (16)));
#endif
#endif

static inline guint16
read16 (const guint8 * p)
{
  return (guint16) (p[0] | (p[1] << 8));
}

const gchar *
gray16_kernel_backend (Gray16Kernel kernel)
{
  switch (kernel) {
    case GRAY16_KERNEL_MINMAX:
#if defined(GRAY16_HAVE_NEON64)
      return "neon";
#elif defined(GRAY16_HAVE_GNU_VECTOR)
      return "gnu-vector";
#else
      return "c";
#endif
    case GRAY16_KERNEL_NORM8:
#if defined(GRAY16_HAVE_NEON64)
      return "neon";
#else
      return "c";
#endif
    case GRAY16_KERNEL_AND_OR:
    case GRAY16_KERNEL_WINDOW8:
#if defined(GRAY16_HAVE_NEON)
      return "neon";
#elif defined(GRAY16_HAVE_GNU_VECTOR)
      return "gnu-vector";
#else
      return "c";
#endif
  }
  return "c";
}

/* --- minmax --- */

void
gray16_minmax_c (const guint8 * src, gsize src_stride,
    gsize width, gsize height, guint16 * min, guint16 * max)
{
  guint16 lo = 0xffff, hi = 0;

  for (gsize y = 0; y < height; y++) {
    const guint8 *row = src + y * src_stride;
    for (gsize x = 0; x < width; x++) {
      const guint16 v = read16 (row + 2 * x);
      if (v < lo)
        lo = v;
      if (v > hi)
        hi = v;
    }
  }
  *min = lo;
  *max = hi;
}

void
gray16_minmax_simd (const guint8 * src, gsize src_stride,
    gsize width, gsize height, guint16 * min, guint16 * max)
{
#if defined(GRAY16_HAVE_NEON64)
  uint16x8_t vmin = vdupq_n_u16 (0xffff);
  uint16x8_t vmax = vdupq_n_u16 (0);
  guint16 lo = 0xffff, hi = 0;

  for (gsize y = 0; y < height; y++) {
    const guint16 *row = (const guint16 *) (src + y * src_stride);
    gsize x = 0;
    for (; x + 8 <= width; x += 8) {
      const uint16x8_t v = vld1q_u16 (row + x);
      vmin = vminq_u16 (vmin, v);
      vmax = vmaxq_u16 (vmax, v);
    }
    for (; x < width; x++) {
      const guint16 v = row[x];
      if (v < lo)
        lo = v;
      if (v > hi)
        hi = v;
    }
  }
  *min = MIN (lo, vminvq_u16 (vmin));
  *max = MAX (hi, vmaxvq_u16 (vmax));
#elif defined(GRAY16_HAVE_GNU_VECTOR)
  gray16_u16x8 vmin = { 0xffff, 0xffff, 0xffff, 0xffff,
    0xffff, 0xffff, 0xffff, 0xffff };
  gray16_u16x8 vmax = { 0 };
  guint16 lo = 0xffff, hi = 0;

  for (gsize y = 0; y < height; y++) {
    const guint8 *row = src + y * src_stride;
    gsize x = 0;
    for (; x + 8 <= width; x += 8) {
      gray16_u16x8 v;
      /* memcpy: unaligned-safe load */
      memcpy (&v, row + 2 * x, sizeof (v));
      const gray16_u16x8 lt = (gray16_u16x8) (v < vmin);
      const gray16_u16x8 gt = (gray16_u16x8) (v > vmax);
      vmin = (vmin & ~lt) | (v & lt);
      vmax = (vmax & ~gt) | (v & gt);
    }
    for (; x < width; x++) {
      const guint16 v = read16 (row + 2 * x);
      if (v < lo)
        lo = v;
      if (v > hi)
        hi = v;
    }
  }
  guint16 tmin[8], tmax[8];
  memcpy (tmin, &vmin, sizeof (tmin));
  memcpy (tmax, &vmax, sizeof (tmax));
  for (int i = 0; i < 8; i++) {
    if (tmin[i] < lo)
      lo = tmin[i];
    if (tmax[i] > hi)
      hi = tmax[i];
  }
  *min = lo;
  *max = hi;
#else
  gray16_minmax_c (src, src_stride, width, height, min, max);
#endif
}

/* --- and_or --- */

void
gray16_and_or_c (const guint8 * src, gsize src_stride,
    gsize width, gsize height, guint16 * and_mask, guint16 * or_mask)
{
  guint16 a = 0xffff, o = 0;

  for (gsize y = 0; y < height; y++) {
    const guint8 *row = src + y * src_stride;
    for (gsize x = 0; x < width; x++) {
      const guint16 v = read16 (row + 2 * x);
      a &= v;
      o |= v;
    }
  }
  *and_mask = a;
  *or_mask = o;
}

void
gray16_and_or_simd (const guint8 * src, gsize src_stride,
    gsize width, gsize height, guint16 * and_mask, guint16 * or_mask)
{
#if defined(GRAY16_HAVE_NEON)
  uint16x8_t va = vdupq_n_u16 (0xffff);
  uint16x8_t vo = vdupq_n_u16 (0);
  guint16 a = 0xffff, o = 0;

  for (gsize y = 0; y < height; y++) {
    const guint16 *row = (const guint16 *) (src + y * src_stride);
    gsize x = 0;
    for (; x + 8 <= width; x += 8) {
      const uint16x8_t v = vld1q_u16 (row + x);
      va = vandq_u16 (va, v);
      vo = vorrq_u16 (vo, v);
    }
    for (; x < width; x++) {
      a &= row[x];
      o |= row[x];
    }
  }
  guint16 ta[8], to[8];
  vst1q_u16 (ta, va);
  vst1q_u16 (to, vo);
  for (int i = 0; i < 8; i++) {
    a &= ta[i];
    o |= to[i];
  }
  *and_mask = a;
  *or_mask = o;
#elif defined(GRAY16_HAVE_GNU_VECTOR)
  gray16_u16x8 va = { 0xffff, 0xffff, 0xffff, 0xffff,
    0xffff, 0xffff, 0xffff, 0xffff };
  gray16_u16x8 vo = { 0 };
  guint16 a = 0xffff, o = 0;

  for (gsize y = 0; y < height; y++) {
    const guint8 *row = src + y * src_stride;
    gsize x = 0;
    for (; x + 8 <= width; x += 8) {
      gray16_u16x8 v;
      memcpy (&v, row + 2 * x, sizeof (v));
      va &= v;
      vo |= v;
    }
    for (; x < width; x++) {
      const guint16 v = read16 (row + 2 * x);
      a &= v;
      o |= v;
    }
  }
  guint16 ta[8], to[8];
  memcpy (ta, &va, sizeof (ta));
  memcpy (to, &vo, sizeof (to));
  for (int i = 0; i < 8; i++) {
    a &= ta[i];
    o |= to[i];
  }
  *and_mask = a;
  *or_mask = o;
#else
  gray16_and_or_c (src, src_stride, width, height, and_mask, or_mask);
#endif
}

/* --- norm8 --- */

static inline guint32
norm8_scale (guint32 range)
{
  return ((255u << 16) + (range >> 1)) / range;
}

void
gray16_norm8_c (const guint8 * src, gsize src_stride,
    guint8 * dst, gsize dst_stride, gsize width, gsize height,
    guint16 lo, guint16 hi)
{
  const guint32 scale = norm8_scale ((guint32) (hi - lo));

  for (gsize y = 0; y < height; y++) {
    const guint8 *in = src + y * src_stride;
    guint8 *out = dst + y * dst_stride;
    for (gsize x = 0; x < width; x++) {
      const guint16 v = read16 (in + 2 * x);
      if (v <= lo) {
        out[x] = 0;
      } else if (v >= hi) {
        out[x] = 255;
      } else {
        /* t < range keeps t * scale below 2^32 */
        const guint32 val = ((guint32) (v - lo) * scale + (1u << 15)) >> 16;
        out[x] = (guint8) MIN (val, 255u);
      }
    }
  }
}

void
gray16_norm8_simd (const guint8 * src, gsize src_stride,
    guint8 * dst, gsize dst_stride, gsize width, gsize height,
    guint16 lo, guint16 hi)
{
#if defined(GRAY16_HAVE_NEON64)
  const guint32 range = (guint32) (hi - lo);
  const guint32 scale = norm8_scale (range);
  const uint16x8_t vlo = vdupq_n_u16 (lo);
  const uint16x8_t vrange = vdupq_n_u16 ((guint16) range);
  const uint32x4_t vscale = vdupq_n_u32 (scale);
  const uint32x4_t vround = vdupq_n_u32 (1u << 15);

  for (gsize y = 0; y < height; y++) {
    const guint16 *in = (const guint16 *) (src + y * src_stride);
    guint8 *out = dst + y * dst_stride;
    gsize x = 0;
    for (; x + 8 <= width; x += 8) {
      /* t = clamp (v - lo, 0, range); t <= range keeps t * scale below 2^32 */
      const uint16x8_t t = vminq_u16 (vqsubq_u16 (vld1q_u16 (in + x), vlo),
          vrange);
      const uint32x4_t l = vmlaq_u32 (vround, vmovl_u16 (vget_low_u16 (t)),
          vscale);
      const uint32x4_t h = vmlaq_u32 (vround, vmovl_u16 (vget_high_u16 (t)),
          vscale);
      const uint16x8_t p = vcombine_u16 (vshrn_n_u32 (l, 16),
          vshrn_n_u32 (h, 16));
      vst1_u8 (out + x, vqmovn_u16 (p));
    }
    if (x < width)
      gray16_norm8_c ((const guint8 *) (in + x), 0, out + x, 0, width - x, 1,
          lo, hi);
  }
#else
  gray16_norm8_c (src, src_stride, dst, dst_stride, width, height, lo, hi);
#endif
}

/* --- window8 --- */

void
gray16_window8_c (const guint8 * src, gsize src_stride,
    guint8 * dst, gsize dst_stride, gsize width, gsize height, guint shift)
{
  for (gsize y = 0; y < height; y++) {
    const guint8 *in = src + y * src_stride;
    guint8 *out = dst + y * dst_stride;
    for (gsize x = 0; x < width; x++)
      out[x] = (guint8) ((read16 (in + 2 * x) >> shift) & 0xffu);
  }
}

void
gray16_window8_simd (const guint8 * src, gsize src_stride,
    guint8 * dst, gsize dst_stride, gsize width, gsize height, guint shift)
{
#if defined(GRAY16_HAVE_NEON)
  const int16x8_t vshift = vdupq_n_s16 ((int16_t) -(int) shift);

  for (gsize y = 0; y < height; y++) {
    const guint16 *in = (const guint16 *) (src + y * src_stride);
    guint8 *out = dst + y * dst_stride;
    gsize x = 0;
    for (; x + 8 <= width; x += 8)
      vst1_u8 (out + x, vmovn_u16 (vshlq_u16 (vld1q_u16 (in + x), vshift)));
    for (; x < width; x++)
      out[x] = (guint8) ((in[x] >> shift) & 0xffu);
  }
#elif defined(GRAY16_HAVE_GNU_VECTOR)
  for (gsize y = 0; y < height; y++) {
    const guint8 *in = src + y * src_stride;
    guint8 *out = dst + y * dst_stride;
    gsize x = 0;
    for (; x + 8 <= width; x += 8) {
      gray16_u16x8 v;
      guint16 t[8];
      memcpy (&v, in + 2 * x, sizeof (v));
      v >>= shift;
      memcpy (t, &v, sizeof (t));
      for (int i = 0; i < 8; i++)
        out[x + i] = (guint8) (t[i] & 0xffu);
    }
    for (; x < width; x++)
      out[x] = (guint8) ((read16 (in + 2 * x) >> shift) & 0xffu);
  }
#else
  gray16_window8_c (src, src_stride, dst, dst_stride, width, height, shift);
#endif
}
