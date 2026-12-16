// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Single-threaded element driver for instruction counting: pushes FRAMES
 * GRAY16_LE frames through LAUNCH with GstHarness and pulls the output.
 * Usage: count "<launch>" OUT_FORMAT WIDTH HEIGHT FRAMES
 */

#include <gst/gst.h>
#include <gst/check/gstharness.h>
#include <stdlib.h>

int
main (int argc, char **argv)
{
  gst_init (&argc, &argv);
  if (argc != 6)
    return 2;
  const gint w = atoi (argv[3]), h = atoi (argv[4]), n = atoi (argv[5]);
  const gsize size = (gsize) w * h * 2;
  enum { K = 8 };
  GstBuffer *frames[K];
  guint32 seed = 1;

  for (gint k = 0; k < K; k++) {
    frames[k] = gst_buffer_new_allocate (NULL, size, NULL);
    GstMapInfo map;
    gst_buffer_map (frames[k], &map, GST_MAP_WRITE);
    const guint16 lo = (guint16) (500 + 900 * k), hi = (guint16) (30000 + 3000 * k);
    for (gsize i = 0; i < size / 2; i++) {
      seed = seed * 1664525u + 1013904223u;
      GST_WRITE_UINT16_LE (map.data + 2 * i,
          lo + (seed >> 8) % (guint32) (hi - lo + 1));
    }
    gst_buffer_unmap (frames[k], &map);
  }

  GstHarness *hn = gst_harness_new_parse (argv[1]);
  gst_harness_set_src_caps (hn, gst_caps_new_simple ("video/x-raw",
          "format", G_TYPE_STRING, "GRAY16_LE", "width", G_TYPE_INT, w,
          "height", G_TYPE_INT, h, "framerate", GST_TYPE_FRACTION, 30, 1, NULL));
  gst_harness_set_sink_caps (hn, gst_caps_new_simple ("video/x-raw",
          "format", G_TYPE_STRING, argv[2], NULL));
  for (gint i = 0; i < n; i++) {
    GstBuffer *out = gst_harness_push_and_pull (hn,
        gst_buffer_ref (frames[i % K]));
    if (!out)
      return 1;
    gst_buffer_unref (out);
  }
  gst_harness_teardown (hn);
  for (gint k = 0; k < K; k++)
    gst_buffer_unref (frames[k]);
  return 0;
}
