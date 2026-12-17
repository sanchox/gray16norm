// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Helpers for the element tests: input buffers with custom strides,
 * harness setup and output access.
 */

#ifndef GRAY16_TEST_COMMON_H
#define GRAY16_TEST_COMMON_H

#include <gst/check/gstcheck.h>
#include <gst/check/gstharness.h>
#include <gst/video/video.h>
#include <string.h>

#include "gray16_to_rgb_lut.h"
#include "gray16_to_rgb_lut_viridis.h"
#include "gray16_to_rgb_lut_magma.h"
#include "gray16_to_rgb_lut_jet.h"
#include "gray16_to_rgb_lut_prism.h"

#define PAD_BYTE 0xa5

typedef const uint8_t (*Palette)[3];

static G_GNUC_UNUSED Palette
palette_by_name (const gchar * name)
{
  if (!g_strcmp0 (name, "viridis"))
    return gray16_to_rgb_viridis;
  if (!g_strcmp0 (name, "magma"))
    return gray16_to_rgb_magma;
  if (!g_strcmp0 (name, "jet"))
    return gray16_to_rgb_jet;
  if (!g_strcmp0 (name, "prism"))
    return gray16_to_rgb_prism;
  return gray16_to_rgb;
}

/* Frame of width x height pixels, random values in [lo, hi].
 * The first pixel is lo and the last pixel is hi. */
static G_GNUC_UNUSED guint16 *
random_frame (GRand * rand, gint width, gint height, guint16 lo, guint16 hi)
{
  guint16 *px = g_new (guint16, (gsize) width * height);
  for (gint i = 0; i < width * height; i++)
    px[i] = (guint16) g_rand_int_range (rand, lo, (gint32) hi + 1);
  px[0] = lo;
  px[width * height - 1] = hi;
  return px;
}

/* GRAY16_LE buffer with the given row stride in bytes and a GstVideoMeta.
 * Padding bytes get PAD_BYTE. */
static G_GNUC_UNUSED GstBuffer *
gray16_buffer_new (const guint16 * px, gint width, gint height, gint stride)
{
  GstBuffer *buf;
  GstMapInfo map;
  gsize offset[GST_VIDEO_MAX_PLANES] = { 0 };
  gint strides[GST_VIDEO_MAX_PLANES] = { stride };

  fail_unless (stride >= width * 2);
  buf = gst_buffer_new_allocate (NULL, (gsize) stride * height, NULL);
  fail_unless (gst_buffer_map (buf, &map, GST_MAP_WRITE));
  memset (map.data, PAD_BYTE, map.size);
  for (gint y = 0; y < height; y++)
    for (gint x = 0; x < width; x++)
      GST_WRITE_UINT16_LE (map.data + (gsize) y * stride + 2 * (gsize) x,
          px[(gsize) y * width + x]);
  gst_buffer_unmap (buf, &map);
  gst_buffer_add_video_meta_full (buf, GST_VIDEO_FRAME_FLAG_NONE,
      GST_VIDEO_FORMAT_GRAY16_LE, width, height, 1, offset, strides);
  return buf;
}

/* Harness for "launch" with GRAY16_LE input and "out_format" output. */
static G_GNUC_UNUSED GstHarness *
harness_new (const gchar * launch, gint width, gint height,
    const gchar * out_format)
{
  GstHarness *h = gst_harness_new_parse (launch);
  gst_harness_set_src_caps (h, gst_caps_new_simple ("video/x-raw",
          "format", G_TYPE_STRING, "GRAY16_LE",
          "width", G_TYPE_INT, width, "height", G_TYPE_INT, height,
          "framerate", GST_TYPE_FRACTION, 30, 1, NULL));
  gst_harness_set_sink_caps (h, gst_caps_new_simple ("video/x-raw",
          "format", G_TYPE_STRING, out_format, NULL));
  return h;
}

/* Push one frame and map the output. Unmap with gst_video_frame_unmap ()
 * and unref the buffer in frame->buffer. */
static G_GNUC_UNUSED void
push_and_map (GstHarness * h, const guint16 * px, gint width, gint height,
    gint stride, GstVideoFrame * frame)
{
  GstBuffer *out;
  GstCaps *caps;
  GstVideoInfo info;

  out = gst_harness_push_and_pull (h,
      gray16_buffer_new (px, width, height, stride));
  fail_unless (out != NULL);
  caps = gst_pad_get_current_caps (h->sinkpad);
  fail_unless (caps != NULL);
  fail_unless (gst_video_info_from_caps (&info, caps));
  gst_caps_unref (caps);
  fail_unless_equals_int (GST_VIDEO_INFO_WIDTH (&info), width);
  fail_unless_equals_int (GST_VIDEO_INFO_HEIGHT (&info), height);
  fail_unless (gst_video_frame_map (frame, &info, out, GST_MAP_READ));
  gst_buffer_unref (out);
}

static G_GNUC_UNUSED void
unmap_frame (GstVideoFrame * frame)
{
  gst_video_frame_unmap (frame);
}

static G_GNUC_UNUSED const guint8 *
frame_row (GstVideoFrame * frame, gint y)
{
  return (const guint8 *) GST_VIDEO_FRAME_PLANE_DATA (frame, 0) +
      (gsize) y * GST_VIDEO_FRAME_PLANE_STRIDE (frame, 0);
}

/* Address of pixel x in row y, bpp bytes per pixel */
static G_GNUC_UNUSED const guint8 *
frame_px (GstVideoFrame * frame, gint x, gint y, gint bpp)
{
  return frame_row (frame, y) + (gsize) x * bpp;
}

/* Caps query on an unlinked pad of "factory": the system-memory caps of
 * the result must have exactly the formats in "formats". With "filter",
 * only filtered formats. (memory:DMABuf caps: tests/check/elements/dmabuf.c) */
static G_GNUC_UNUSED void
check_pad_caps (const gchar * factory, const gchar * pad_name,
    const gchar * filter_str, const gchar * const *formats, guint n_formats)
{
  GstElement *e = gst_element_factory_make (factory, NULL);
  GstPad *pad;
  GstCaps *filter = filter_str ? gst_caps_from_string (filter_str) : NULL;
  GstCaps *all, *caps;
  GstCaps *want = gst_caps_new_empty ();

  fail_unless (e != NULL);
  pad = gst_element_get_static_pad (e, pad_name);
  all = gst_pad_query_caps (pad, filter);
  caps = gst_caps_new_empty ();
  for (guint i = 0; i < gst_caps_get_size (all); i++)
    if (gst_caps_features_is_equal (gst_caps_get_features (all, i),
            GST_CAPS_FEATURES_MEMORY_SYSTEM_MEMORY))
      gst_caps_append_structure (caps,
          gst_structure_copy (gst_caps_get_structure (all, i)));
  gst_caps_unref (all);
  for (guint i = 0; i < n_formats; i++)
    gst_caps_append (want, gst_caps_new_simple ("video/x-raw", "format",
            G_TYPE_STRING, formats[i], NULL));
  fail_unless (gst_caps_is_subset (caps, want) && gst_caps_is_subset (want,
          caps), "pad %s of %s: got %" GST_PTR_FORMAT, pad_name, factory, caps);
  gst_caps_unref (want);
  gst_caps_unref (caps);
  if (filter)
    gst_caps_unref (filter);
  gst_object_unref (pad);
  gst_object_unref (e);
}

/* Frame sizes that cover vector bodies and scalar tails */
static const gint test_widths[] = { 1, 7, 8, 9, 15, 16, 17, 101 };
static const gint test_heights[] = { 1, 2, 3, 3, 2, 1, 4, 5 };

static G_GNUC_UNUSED gint
test_stride (gint width, guint variant)
{
  switch (variant % 3) {
    case 0:
      return GST_ROUND_UP_4 (width * 2);
    case 1:
      return width * 2 + 2;
    default:
      return width * 2 + 34;
  }
}

#endif
