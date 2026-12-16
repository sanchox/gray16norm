// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Pixel kernels for GRAY16_LE planes.
 *
 * Each kernel has a portable C version (_c) and an accelerated version
 * (_simd). The _simd version uses NEON or GNU vector extensions when the
 * compiler supports them, else it calls the C version. Both versions
 * give bit-exact results. Define GRAY16_NO_SIMD to build the C versions
 * only.
 */

#ifndef GRAY16_KERNELS_H
#define GRAY16_KERNELS_H

#include <glib.h>

G_BEGIN_DECLS

typedef enum {
  GRAY16_KERNEL_MINMAX,
  GRAY16_KERNEL_AND_OR,
  GRAY16_KERNEL_NORM8,
  GRAY16_KERNEL_WINDOW8,
} Gray16Kernel;

/* Implementation of the _simd version: "neon", "gnu-vector" or "c" */
const gchar *gray16_kernel_backend (Gray16Kernel kernel);

/* Minimum and maximum pixel value. width and height must not be 0. */
void gray16_minmax_c (const guint8 * src, gsize src_stride,
    gsize width, gsize height, guint16 * min, guint16 * max);
void gray16_minmax_simd (const guint8 * src, gsize src_stride,
    gsize width, gsize height, guint16 * min, guint16 * max);

/* Bitwise AND and OR of all pixel values. */
void gray16_and_or_c (const guint8 * src, gsize src_stride,
    gsize width, gsize height, guint16 * and_mask, guint16 * or_mask);
void gray16_and_or_simd (const guint8 * src, gsize src_stride,
    gsize width, gsize height, guint16 * and_mask, guint16 * or_mask);

/* GRAY16 -> GRAY8 range mapping. Requires lo < hi.
 * v <= lo: 0. v >= hi: 255. Else (t * s + 2^15) >> 16, with t = v - lo
 * and s = round (255 * 2^16 / (hi - lo)). The result differs from
 * round (t * 255 / (hi - lo)) by 1 at most. */
void gray16_norm8_c (const guint8 * src, gsize src_stride,
    guint8 * dst, gsize dst_stride, gsize width, gsize height,
    guint16 lo, guint16 hi);
void gray16_norm8_simd (const guint8 * src, gsize src_stride,
    guint8 * dst, gsize dst_stride, gsize width, gsize height,
    guint16 lo, guint16 hi);

/* GRAY16 -> GRAY8 bit window: dst = (v >> shift) & 0xff. shift <= 15. */
void gray16_window8_c (const guint8 * src, gsize src_stride,
    guint8 * dst, gsize dst_stride, gsize width, gsize height, guint shift);
void gray16_window8_simd (const guint8 * src, gsize src_stride,
    guint8 * dst, gsize dst_stride, gsize width, gsize height, guint shift);

G_END_DECLS

#endif
