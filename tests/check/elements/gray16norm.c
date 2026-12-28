// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Element tests for gray16norm. Expected values come from exact
 * arithmetic, independent of the element code.
 */

#include "common.h"

/* round ((v - lo) * scale / (hi - lo)), clamped to [0, scale] */
static guint32
exact_map (guint16 v, guint16 lo, guint16 hi, guint32 scale)
{
  const guint64 r = (guint64) hi - lo;
  if (v <= lo)
    return 0;
  if (v >= hi)
    return scale;
  return (guint32) ((2 * ((guint64) v - lo) * scale + r) / (2 * r));
}

static void
check_gray8 (GstVideoFrame * frame, const guint16 * px, gint w, gint h,
    guint16 lo, guint16 hi, gboolean full_range_shift)
{
  for (gint y = 0; y < h; y++) {
    const guint8 *row = frame_row (frame, y);
    for (gint x = 0; x < w; x++) {
      const guint16 v = px[y * w + x];
      const gint got = row[x];
      if (full_range_shift) {
        fail_unless_equals_int (got, v >> 8);
      } else if (v <= lo) {
        fail_unless_equals_int (got, 0);
      } else if (v >= hi) {
        fail_unless_equals_int (got, 255);
      } else {
        const gint want = (gint) exact_map (v, lo, hi, 255);
        fail_unless (ABS (got - want) <= 1,
            "v=%u lo=%u hi=%u got=%d want=%d", v, lo, hi, got, want);
      }
    }
  }
}

GST_START_TEST (test_caps_formats)
{
  const gchar *formats[] = { "GRAY8", "RGB", "BGR", "RGBx", "BGRx", "RGBA",
    "BGRA"
  };
  guint16 px[4 * 2] = { 0, 100, 200, 300, 400, 500, 600, 700 };

  for (guint i = 0; i < G_N_ELEMENTS (formats); i++) {
    GstHarness *h = harness_new ("gray16norm", 4, 2, formats[i]);
    GstVideoFrame frame;
    push_and_map (h, px, 4, 2, 8, &frame);
    fail_unless_equals_string (gst_video_format_to_string
        (GST_VIDEO_FRAME_FORMAT (&frame)), formats[i]);
    unmap_frame (&frame);
    gst_harness_teardown (h);
  }
}

GST_END_TEST;

GST_START_TEST (test_rejects_other_input)
{
  GstHarness *h = gst_harness_new ("gray16norm");
  gst_harness_set_src_caps_str (h,
      "video/x-raw,format=GRAY8,width=4,height=2,framerate=30/1");
  fail_unless_equals_int (gst_harness_push (h, gst_buffer_new_allocate (NULL,
              8, NULL)), GST_FLOW_NOT_NEGOTIATED);
  gst_harness_teardown (h);
}

GST_END_TEST;

GST_START_TEST (test_property_defaults)
{
  GstElement *e = gst_element_factory_make ("gray16norm", NULL);
  gboolean auto_range;
  guint black, white, every_n;
  gchar *palette;

  fail_unless (e != NULL);
  g_object_get (e, "auto-range", &auto_range, "black-level", &black,
      "white-level", &white, "minmax-every-n", &every_n, "palette", &palette,
      NULL);
  fail_unless (auto_range);
  fail_unless_equals_int (black, 0);
  fail_unless_equals_int (white, 65535);
  fail_unless_equals_int (every_n, 1);
  fail_unless_equals_string (palette, "turbo");
  g_free (palette);

  g_object_set (e, "palette", "virdis", NULL);
  g_object_get (e, "palette", &palette, NULL);
  fail_unless_equals_string (palette, "viridis");
  g_free (palette);

  g_object_set (e, "palette", "no-such-palette", NULL);
  g_object_get (e, "palette", &palette, NULL);
  fail_unless_equals_string (palette, "turbo");
  g_free (palette);
  gst_object_unref (e);
}

GST_END_TEST;

GST_START_TEST (test_gray8_auto)
{
  GRand *rand = g_rand_new_with_seed (1);

  for (guint i = 0; i < G_N_ELEMENTS (test_widths); i++) {
    const gint w = test_widths[i], h = test_heights[i];
    const guint16 ranges[][2] = { {0, 1}, {1000, 1300}, {12345, 54321},
    {0, 65535}
    };
    for (guint r = 0; r < G_N_ELEMENTS (ranges); r++) {
      const guint16 lo = ranges[r][0], hi = ranges[r][1];
      guint16 *px = random_frame (rand, w, h, lo, hi);
      GstHarness *hn = harness_new ("gray16norm", w, h, "GRAY8");
      GstVideoFrame frame;

      if (w * h < 2)
        px[0] = lo;
      push_and_map (hn, px, w, h, test_stride (w, i + r), &frame);
      if (w * h < 2) {
        fail_unless_equals_int (frame_row (&frame, 0)[0], 0);
      } else {
        check_gray8 (&frame, px, w, h, lo, hi, FALSE);
      }
      unmap_frame (&frame);
      gst_harness_teardown (hn);
      g_free (px);
    }
  }
  g_rand_free (rand);
}

GST_END_TEST;

GST_START_TEST (test_gray8_manual)
{
  GRand *rand = g_rand_new_with_seed (2);
  const gint w = 101, h = 5;
  guint16 *px = random_frame (rand, w, h, 0, 65535);
  GstHarness *hn = harness_new ("gray16norm auto-range=false "
      "black-level=1000 white-level=20000", w, h, "GRAY8");
  GstVideoFrame frame;

  push_and_map (hn, px, w, h, test_stride (w, 1), &frame);
  check_gray8 (&frame, px, w, h, 1000, 20000, FALSE);
  unmap_frame (&frame);
  gst_harness_teardown (hn);
  g_free (px);
  g_rand_free (rand);
}

GST_END_TEST;

GST_START_TEST (test_gray8_manual_full_range)
{
  GRand *rand = g_rand_new_with_seed (3);
  const gint w = 17, h = 3;
  guint16 *px = random_frame (rand, w, h, 0, 65535);
  GstHarness *hn = harness_new ("gray16norm auto-range=false", w, h, "GRAY8");
  GstVideoFrame frame;

  push_and_map (hn, px, w, h, test_stride (w, 2), &frame);
  check_gray8 (&frame, px, w, h, 0, 65535, TRUE);
  unmap_frame (&frame);
  gst_harness_teardown (hn);
  g_free (px);
  g_rand_free (rand);
}

GST_END_TEST;

/* Expected color: palette entry within 1 of the exact 16-bit index */
static void
check_color_px (const guint8 * p, const gchar * format, Palette pal,
    guint16 v, guint16 lo, guint16 hi)
{
  const gboolean bgr = format[0] == 'B';
  const guint8 rgb[3] = { p[bgr ? 2 : 0], p[1], p[bgr ? 0 : 2] };

  if (strlen (format) == 4)
    fail_unless_equals_int (p[3], 255);

  const gint64 idx = hi > lo ? exact_map (v, lo, hi, 65535) : 0;
  for (gint64 d = -1; d <= 1; d++) {
    const gint64 k = CLAMP (idx + d, 0, 65535);
    if (!memcmp (rgb, pal[k], 3))
      return;
  }
  const uint8_t *want = pal[CLAMP (idx, 0, 65535)];
  fail ("v=%u lo=%u hi=%u got=(%u,%u,%u) want=(%u,%u,%u)", v, lo, hi,
      rgb[0], rgb[1], rgb[2], want[0], want[1], want[2]);
}

GST_START_TEST (test_color_formats)
{
  const gchar *formats[] = { "RGB", "BGR", "RGBx", "BGRx", "RGBA", "BGRA" };
  const gint bpp[] = { 3, 3, 4, 4, 4, 4 };
  GRand *rand = g_rand_new_with_seed (4);

  for (guint f = 0; f < G_N_ELEMENTS (formats); f++) {
    for (gint manual = 0; manual <= 1; manual++) {
      const gint w = 17, h = 3;
      const guint16 lo = 2000, hi = 30000;
      guint16 *px = random_frame (rand, w, h, manual ? 0 : lo,
          manual ? 65535 : hi);
      gchar *launch = manual ?
          g_strdup ("gray16norm palette=viridis auto-range=false "
          "black-level=2000 white-level=30000") :
          g_strdup ("gray16norm palette=viridis");
      GstHarness *hn = harness_new (launch, w, h, formats[f]);
      GstVideoFrame frame;

      push_and_map (hn, px, w, h, test_stride (w, f), &frame);
      for (gint y = 0; y < h; y++)
        for (gint x = 0; x < w; x++)
          check_color_px (frame_px (&frame, x, y, bpp[f]), formats[f],
              gray16_to_rgb_viridis, px[y * w + x], lo, hi);
      unmap_frame (&frame);
      gst_harness_teardown (hn);
      g_free (launch);
      g_free (px);
    }
  }
  g_rand_free (rand);
}

GST_END_TEST;

GST_START_TEST (test_color_full_range_is_identity_index)
{
  const gchar *palettes[] = { "turbo", "viridis", "magma", "jet", "prism" };
  GRand *rand = g_rand_new_with_seed (5);

  for (guint p = 0; p < G_N_ELEMENTS (palettes); p++) {
    const gint w = 9, h = 2;
    guint16 *px = random_frame (rand, w, h, 0, 65535);
    gchar *launch = g_strdup_printf ("gray16norm auto-range=false palette=%s",
        palettes[p]);
    GstHarness *hn = harness_new (launch, w, h, "RGB");
    Palette pal = palette_by_name (palettes[p]);
    GstVideoFrame frame;

    push_and_map (hn, px, w, h, test_stride (w, p), &frame);
    for (gint y = 0; y < h; y++)
      for (gint x = 0; x < w; x++)
        fail_unless (!memcmp (frame_px (&frame, x, y, 3),
                pal[px[y * w + x]], 3), "palette %s v=%u", palettes[p],
            px[y * w + x]);
    unmap_frame (&frame);
    gst_harness_teardown (hn);
    g_free (launch);
    g_free (px);
  }
  g_rand_free (rand);
}

GST_END_TEST;

GST_START_TEST (test_flat_frame)
{
  const gint w = 9, h = 2;
  guint16 px[9 * 2];
  GstVideoFrame frame;
  GstHarness *hn;

  for (gint i = 0; i < w * h; i++)
    px[i] = 5000;

  hn = harness_new ("gray16norm", w, h, "GRAY8");
  push_and_map (hn, px, w, h, test_stride (w, 0), &frame);
  for (gint y = 0; y < h; y++)
    for (gint x = 0; x < w; x++)
      fail_unless_equals_int (frame_row (&frame, y)[x], 0);
  unmap_frame (&frame);
  gst_harness_teardown (hn);

  hn = harness_new ("gray16norm", w, h, "RGBA");
  push_and_map (hn, px, w, h, test_stride (w, 1), &frame);
  for (gint y = 0; y < h; y++)
    for (gint x = 0; x < w; x++) {
      const guint8 *p = frame_px (&frame, x, y, 4);
      fail_unless (!memcmp (p, gray16_to_rgb[0], 3));
      fail_unless_equals_int (p[3], 255);
    }
  unmap_frame (&frame);
  gst_harness_teardown (hn);
}

GST_END_TEST;

GST_START_TEST (test_white_not_above_black)
{
  const gint w = 8, h = 2;
  guint16 px[8 * 2];
  GstVideoFrame frame;
  GstHarness *hn;

  for (gint i = 0; i < w * h; i++)
    px[i] = (guint16) (i * 4000);

  hn = harness_new ("gray16norm auto-range=false black-level=30000 "
      "white-level=10000", w, h, "GRAY8");
  push_and_map (hn, px, w, h, test_stride (w, 0), &frame);
  for (gint y = 0; y < h; y++)
    for (gint x = 0; x < w; x++)
      fail_unless_equals_int (frame_row (&frame, y)[x], 0);
  unmap_frame (&frame);
  gst_harness_teardown (hn);
}

GST_END_TEST;

GST_START_TEST (test_minmax_every_n)
{
  GRand *rand = g_rand_new_with_seed (6);
  const gint w = 17, h = 3;
  guint16 *a = random_frame (rand, w, h, 10000, 20000);
  guint16 *b = random_frame (rand, w, h, 30000, 40000);
  /* every-n=3: frame 1 scans, frames 2 and 3 reuse, frame 4 scans */
  const guint16 *frames[] = { a, b, b, b };
  const guint16 expect_lo[] = { 10000, 10000, 10000, 30000 };
  const guint16 expect_hi[] = { 20000, 20000, 20000, 40000 };
  GstHarness *hn = harness_new ("gray16norm minmax-every-n=3", w, h, "GRAY8");

  for (guint i = 0; i < G_N_ELEMENTS (frames); i++) {
    GstVideoFrame frame;
    push_and_map (hn, frames[i], w, h, test_stride (w, i), &frame);
    check_gray8 (&frame, frames[i], w, h, expect_lo[i], expect_hi[i], FALSE);
    unmap_frame (&frame);
  }
  gst_harness_teardown (hn);
  g_free (a);
  g_free (b);
  g_rand_free (rand);
}

GST_END_TEST;

GST_START_TEST (test_minmax_scan_after_caps_change)
{
  GRand *rand = g_rand_new_with_seed (7);
  guint16 *a = random_frame (rand, 8, 2, 10000, 20000);
  guint16 *b = random_frame (rand, 9, 3, 30000, 40000);
  GstHarness *hn = harness_new ("gray16norm minmax-every-n=100", 8, 2,
      "GRAY8");
  GstVideoFrame frame;

  push_and_map (hn, a, 8, 2, test_stride (8, 0), &frame);
  unmap_frame (&frame);
  gst_harness_set_src_caps_str (hn,
      "video/x-raw,format=GRAY16_LE,width=9,height=3,framerate=30/1");
  push_and_map (hn, b, 9, 3, test_stride (9, 1), &frame);
  check_gray8 (&frame, b, 9, 3, 30000, 40000, FALSE);
  unmap_frame (&frame);
  gst_harness_teardown (hn);
  g_free (a);
  g_free (b);
  g_rand_free (rand);
}

GST_END_TEST;

GST_START_TEST (test_palette_change_while_playing)
{
  GRand *rand = g_rand_new_with_seed (8);
  const gint w = 16, h = 2;
  guint16 *px = random_frame (rand, w, h, 0, 65535);
  GstHarness *hn = harness_new ("gray16norm auto-range=false", w, h, "BGRx");
  GstVideoFrame frame;

  push_and_map (hn, px, w, h, test_stride (w, 0), &frame);
  for (gint x = 0; x < w; x++)
    check_color_px (frame_px (&frame, x, 0, 4), "BGRx", gray16_to_rgb,
        px[x], 0, 65535);
  unmap_frame (&frame);

  GstElement *e = gst_harness_find_element (hn, "gray16norm");
  g_object_set (e, "palette", "magma", NULL);
  gst_object_unref (e);
  push_and_map (hn, px, w, h, test_stride (w, 0), &frame);
  for (gint x = 0; x < w; x++)
    check_color_px (frame_px (&frame, x, 0, 4), "BGRx",
        gray16_to_rgb_magma, px[x], 0, 65535);
  unmap_frame (&frame);
  gst_harness_teardown (hn);
  g_free (px);
  g_rand_free (rand);
}

GST_END_TEST;

typedef struct {
  const gchar *name;
  gint bpp;
} ColorFormat;

static const ColorFormat color_formats[] = {
  {"RGB", 3}, {"BGR", 3}, {"RGBx", 4}, {"BGRx", 4}, {"RGBA", 4}, {"BGRA", 4},
};

/* Exact color check: pixel p must hold rgb in the layout of "format" */
static void
check_color_exact (const guint8 * p, const gchar * format, const uint8_t * rgb)
{
  const gboolean bgr = format[0] == 'B';
  fail_unless (p[0] == rgb[bgr ? 2 : 0] && p[1] == rgb[1]
      && p[2] == rgb[bgr ? 0 : 2], "%s: got (%u,%u,%u) want (%u,%u,%u)", format,
      p[0], p[1], p[2], rgb[0], rgb[1], rgb[2]);
  if (strlen (format) == 4)
    fail_unless_equals_int (p[3], 255);
}

GST_START_TEST (test_caps_query)
{
  const gchar *const src_formats[] = { "GRAY8", "RGB", "BGR", "RGBx", "BGRx",
    "RGBA", "BGRA"
  };
  const gchar *const sink_formats[] = { "GRAY16_LE" };
  const gchar *const rgbx[] = { "RGBx" };

  check_pad_caps ("gray16norm", "src", NULL, src_formats,
      G_N_ELEMENTS (src_formats));
  check_pad_caps ("gray16norm", "sink", NULL, sink_formats, 1);
  check_pad_caps ("gray16norm", "src", "video/x-raw,format=RGBx", rgbx, 1);
}

GST_END_TEST;

GST_START_TEST (test_input_colorimetry)
{
  const gint w = 8, h = 2;
  guint16 px[8 * 2];
  GstHarness *hn = gst_harness_new ("gray16norm");
  GstVideoFrame frame;

  for (gint i = 0; i < w * h; i++)
    px[i] = (guint16) (i * 4000);
  gst_harness_set_src_caps_str (hn, "video/x-raw,format=GRAY16_LE,width=8,"
      "height=2,framerate=30/1,colorimetry=1:4:0:0");
  gst_harness_set_sink_caps_str (hn, "video/x-raw,format=RGBx");
  push_and_map (hn, px, w, h, test_stride (w, 0), &frame);
  unmap_frame (&frame);
  gst_harness_teardown (hn);
}

GST_END_TEST;

GST_START_TEST (test_color_full_range_all_formats)
{
  GRand *rand = g_rand_new_with_seed (9);

  for (guint f = 0; f < G_N_ELEMENTS (color_formats); f++) {
    const gint w = 17, h = 2;
    guint16 *px = random_frame (rand, w, h, 0, 65535);
    GstHarness *hn = harness_new ("gray16norm auto-range=false palette=jet",
        w, h, color_formats[f].name);
    GstVideoFrame frame;

    push_and_map (hn, px, w, h, test_stride (w, f), &frame);
    for (gint y = 0; y < h; y++)
      for (gint x = 0; x < w; x++)
        check_color_exact (frame_px (&frame, x, y, color_formats[f].bpp),
            color_formats[f].name, gray16_to_rgb_jet[px[y * w + x]]);
    unmap_frame (&frame);
    gst_harness_teardown (hn);
    g_free (px);
  }
  g_rand_free (rand);
}

GST_END_TEST;

GST_START_TEST (test_flat_frame_all_formats)
{
  const gint w = 9, h = 2;
  guint16 px[9 * 2];

  for (gint i = 0; i < w * h; i++)
    px[i] = 777;
  for (guint f = 0; f < G_N_ELEMENTS (color_formats); f++) {
    GstHarness *hn = harness_new ("gray16norm palette=magma", w, h,
        color_formats[f].name);
    GstVideoFrame frame;

    push_and_map (hn, px, w, h, test_stride (w, f), &frame);
    for (gint y = 0; y < h; y++)
      for (gint x = 0; x < w; x++)
        check_color_exact (frame_px (&frame, x, y, color_formats[f].bpp),
            color_formats[f].name, gray16_to_rgb_magma[0]);
    unmap_frame (&frame);
    gst_harness_teardown (hn);
  }
}

GST_END_TEST;

/* The packed 32-bit LUT is reused for the same range and built again for
 * a new range. */
GST_START_TEST (test_color_lut_cache)
{
  GRand *rand = g_rand_new_with_seed (10);
  const gint w = 16, h = 2;
  guint16 *a = random_frame (rand, w, h, 2000, 30000);
  guint16 *b = random_frame (rand, w, h, 5000, 9000);
  const guint16 *frames[] = { a, a, b, a };
  const guint16 lo[] = { 2000, 2000, 5000, 2000 };
  const guint16 hi[] = { 30000, 30000, 9000, 30000 };
  GstHarness *hn = harness_new ("gray16norm palette=viridis", w, h, "RGBx");

  for (guint i = 0; i < G_N_ELEMENTS (frames); i++) {
    GstVideoFrame frame;
    push_and_map (hn, frames[i], w, h, test_stride (w, i), &frame);
    for (gint y = 0; y < h; y++)
      for (gint x = 0; x < w; x++)
        check_color_px (frame_px (&frame, x, y, 4), "RGBx",
            gray16_to_rgb_viridis, frames[i][y * w + x], lo[i], hi[i]);
    unmap_frame (&frame);
  }
  gst_harness_teardown (hn);
  g_free (a);
  g_free (b);
  g_rand_free (rand);
}

GST_END_TEST;

/* With a reused range, values outside it go to the first and last
 * palette entries. */
GST_START_TEST (test_minmax_every_n_color_clamp)
{
  const gchar *formats[] = { "RGBx", "RGB" };
  const gint bpp[] = { 4, 3 };
  GRand *rand = g_rand_new_with_seed (11);

  for (guint f = 0; f < G_N_ELEMENTS (formats); f++) {
    const gint w = 17, h = 3;
    guint16 *a = random_frame (rand, w, h, 10000, 20000);
    guint16 *b = random_frame (rand, w, h, 5000, 25000);
    GstHarness *hn = harness_new ("gray16norm minmax-every-n=2", w, h,
        formats[f]);
    GstVideoFrame frame;

    push_and_map (hn, a, w, h, test_stride (w, 0), &frame);
    unmap_frame (&frame);
    push_and_map (hn, b, w, h, test_stride (w, 1), &frame);
    for (gint y = 0; y < h; y++)
      for (gint x = 0; x < w; x++)
        check_color_px (frame_px (&frame, x, y, bpp[f]), formats[f],
            gray16_to_rgb, b[y * w + x], 10000, 20000);
    unmap_frame (&frame);
    gst_harness_teardown (hn);
    g_free (a);
    g_free (b);
  }
  g_rand_free (rand);
}

GST_END_TEST;

GST_START_TEST (test_palette_names)
{
  const gchar *names[] = { "turbo", "viridis", "magma", "jet", "prism" };
  GstElement *e = gst_element_factory_make ("gray16norm", NULL);

  for (guint i = 0; i < G_N_ELEMENTS (names); i++) {
    gchar *upper = g_ascii_strup (names[i], -1);
    gchar *got;
    g_object_set (e, "palette", upper, NULL);
    g_object_get (e, "palette", &got, NULL);
    fail_unless_equals_string (got, names[i]);
    g_free (got);
    g_free (upper);
  }
  gst_object_unref (e);
}

GST_END_TEST;

GST_START_TEST (test_propose_allocation_video_meta)
{
  guint16 px[8 * 2] = { 0 };
  GstHarness *hn = harness_new ("gray16norm", 8, 2, "GRAY8");
  GstVideoFrame frame;
  GstCaps *caps;
  GstQuery *query;

  push_and_map (hn, px, 8, 2, 16, &frame);
  unmap_frame (&frame);
  caps = gst_pad_get_current_caps (hn->srcpad);
  query = gst_query_new_allocation (caps, TRUE);
  fail_unless (gst_pad_peer_query (hn->srcpad, query));
  fail_unless (gst_query_find_allocation_meta (query, GST_VIDEO_META_API_TYPE,
          NULL));
  gst_query_unref (query);
  gst_caps_unref (caps);
  gst_harness_teardown (hn);
}

GST_END_TEST;

/* Property changes from other threads while frames flow. Every output
 * frame must come from one of the configurations. */
GST_START_TEST (test_stress_property_changes)
{
  const gint w = 64, h = 16;
  GRand *rand = g_rand_new_with_seed (12);
  guint16 *px = random_frame (rand, w, h, 0, 65535);
  GstHarness *hn = gst_harness_new ("gray16norm");
  GValue pal_a = G_VALUE_INIT, pal_b = G_VALUE_INIT;
  GValue auto_on = G_VALUE_INIT, auto_off = G_VALUE_INIT;
  GstHarnessThread *threads[4];

  gst_harness_set_src_caps (hn, gst_caps_new_simple ("video/x-raw",
          "format", G_TYPE_STRING, "GRAY16_LE", "width", G_TYPE_INT, w,
          "height", G_TYPE_INT, h, "framerate", GST_TYPE_FRACTION, 30, 1, NULL));
  gst_harness_set_sink_caps_str (hn, "video/x-raw,format=BGRA");
  g_value_init (&pal_a, G_TYPE_STRING);
  g_value_set_string (&pal_a, "turbo");
  g_value_init (&pal_b, G_TYPE_STRING);
  g_value_set_string (&pal_b, "prism");
  g_value_init (&auto_on, G_TYPE_BOOLEAN);
  g_value_set_boolean (&auto_on, TRUE);
  g_value_init (&auto_off, G_TYPE_BOOLEAN);
  g_value_set_boolean (&auto_off, FALSE);
  threads[0] = gst_harness_stress_property_start_full (hn, "palette",
      &pal_a, 0);
  threads[1] = gst_harness_stress_property_start_full (hn, "palette",
      &pal_b, 0);
  threads[2] = gst_harness_stress_property_start_full (hn,
      "auto-range", &auto_on, 0);
  threads[3] = gst_harness_stress_property_start_full (hn,
      "auto-range", &auto_off, 0);

  for (gint i = 0; i < 200; i++) {
    GstVideoFrame frame;
    push_and_map (hn, px, w, h, test_stride (w, i), &frame);
    const guint8 *p0 = frame_px (&frame, 0, 0, 4);
    Palette pal = (p0[2] == gray16_to_rgb_prism[px[0]][0]
        && p0[1] == gray16_to_rgb_prism[px[0]][1]
        && p0[0] == gray16_to_rgb_prism[px[0]][2]) ? gray16_to_rgb_prism :
        gray16_to_rgb;
    for (gint y = 0; y < h; y++)
      for (gint x = 0; x < w; x++)
        check_color_px (frame_px (&frame, x, y, 4), "BGRA", pal,
            px[y * w + x], 0, 65535);
    unmap_frame (&frame);
  }
  for (guint t = 0; t < G_N_ELEMENTS (threads); t++)
    gst_harness_stress_thread_stop (threads[t]);
  g_value_unset (&pal_a);
  g_value_unset (&pal_b);
  g_value_unset (&auto_on);
  g_value_unset (&auto_off);
  gst_harness_teardown (hn);
  g_free (px);
  g_rand_free (rand);
}

GST_END_TEST;

/* libgstvideo unpacks the X byte of RGBx and BGRx as alpha */
GST_START_TEST (test_x_byte_opaque_after_videoconvert)
{
  const gchar *const x_formats[] = { "RGBx", "BGRx" };
  const gint w = 37, h = 5;
  GRand *rand = g_rand_new_with_seed (5);
  guint16 *px = random_frame (rand, w, h, 7000, 9000);

  for (guint f = 0; f < G_N_ELEMENTS (x_formats); f++) {
    gchar *launch = g_strdup_printf ("gray16norm palette=turbo ! "
        "video/x-raw,format=%s ! videoconvert", x_formats[f]);
    GstHarness *hn = harness_new (launch, w, h, "BGRA");
    GstVideoFrame frame;

    push_and_map (hn, px, w, h, test_stride (w, 1), &frame);
    for (gint y = 0; y < h; y++)
      for (gint x = 0; x < w; x++)
        fail_unless_equals_int (frame_px (&frame, x, y, 4)[3], 255);
    unmap_frame (&frame);
    gst_harness_teardown (hn);
    g_free (launch);
  }
  g_free (px);
  g_rand_free (rand);
}

GST_END_TEST;

static Suite *
gray16norm_suite (void)
{
  Suite *s = suite_create ("gray16norm");
  TCase *tc = tcase_create ("general");

  suite_add_tcase (s, tc);
  tcase_add_test (tc, test_caps_formats);
  tcase_add_test (tc, test_rejects_other_input);
  tcase_add_test (tc, test_property_defaults);
  tcase_add_test (tc, test_gray8_auto);
  tcase_add_test (tc, test_gray8_manual);
  tcase_add_test (tc, test_gray8_manual_full_range);
  tcase_add_test (tc, test_color_formats);
  tcase_add_test (tc, test_color_full_range_is_identity_index);
  tcase_add_test (tc, test_flat_frame);
  tcase_add_test (tc, test_white_not_above_black);
  tcase_add_test (tc, test_minmax_every_n);
  tcase_add_test (tc, test_minmax_scan_after_caps_change);
  tcase_add_test (tc, test_palette_change_while_playing);
  tcase_add_test (tc, test_caps_query);
  tcase_add_test (tc, test_input_colorimetry);
  tcase_add_test (tc, test_color_full_range_all_formats);
  tcase_add_test (tc, test_flat_frame_all_formats);
  tcase_add_test (tc, test_color_lut_cache);
  tcase_add_test (tc, test_minmax_every_n_color_clamp);
  tcase_add_test (tc, test_palette_names);
  tcase_add_test (tc, test_propose_allocation_video_meta);
  tcase_add_test (tc, test_stress_property_changes);
  tcase_add_test (tc, test_x_byte_opaque_after_videoconvert);
  return s;
}

GST_CHECK_MAIN (gray16norm);
