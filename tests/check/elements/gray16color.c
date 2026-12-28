// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Element tests for gray16color. Expected pixels come from the palette
 * tables and the GStreamer pixel layouts, independent of the element code.
 */

#include "common.h"

typedef struct {
  const gchar *name;
  gint bpp;
} Format;

static const Format formats[] = {
  {"RGBx", 4}, {"BGRx", 4}, {"RGBA", 4}, {"BGRA", 4},
  {"RGB16", 2}, {"BGR16", 2}, {"RGB15", 2},
};

static void
check_px (const guint8 * p, const gchar * format, const uint8_t * rgb,
    guint alpha)
{
  const guint r = rgb[0], g = rgb[1], b = rgb[2];

  if (!strcmp (format, "RGBx") || !strcmp (format, "RGBA")) {
    fail_unless (p[0] == r && p[1] == g && p[2] == b);
  } else if (!strcmp (format, "BGRx") || !strcmp (format, "BGRA")) {
    fail_unless (p[0] == b && p[1] == g && p[2] == r);
  } else {
    const guint got = GST_READ_UINT16_LE (p);
    guint want;
    if (!strcmp (format, "RGB16"))
      want = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
    else if (!strcmp (format, "BGR16"))
      want = ((b >> 3) << 11) | ((g >> 2) << 5) | (r >> 3);
    else
      want = ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
    fail_unless_equals_int (got, want);
  }
  if (strlen (format) == 4)
    fail_unless_equals_int (p[3], format[3] == 'A' ? alpha : 255);
}

static void
check_frame (GstVideoFrame * frame, const guint16 * px, gint w, gint h,
    const Format * f, Palette pal, guint alpha)
{
  for (gint y = 0; y < h; y++)
    for (gint x = 0; x < w; x++)
      check_px (frame_px (frame, x, y, f->bpp), f->name,
          pal[px[(gsize) y * w + x]],
          alpha);
}

GST_START_TEST (test_formats_and_palettes)
{
  const gchar *palettes[] = { "turbo", "viridis", "magma", "jet", "prism" };
  GRand *rand = g_rand_new_with_seed (11);

  for (guint f = 0; f < G_N_ELEMENTS (formats); f++) {
    for (guint p = 0; p < G_N_ELEMENTS (palettes); p++) {
      const gint w = test_widths[(f + p) % G_N_ELEMENTS (test_widths)];
      const gint h = test_heights[(f + p) % G_N_ELEMENTS (test_heights)];
      guint16 *px = random_frame (rand, w, h, 0, 65535);
      gchar *launch = g_strdup_printf ("gray16color palette=%s alpha=77",
          palettes[p]);
      GstHarness *hn = harness_new (launch, w, h, formats[f].name);
      GstVideoFrame frame;

      push_and_map (hn, px, w, h, test_stride (w, f + p), &frame);
      check_frame (&frame, px, w, h, &formats[f], palette_by_name (palettes[p]),
          77);
      unmap_frame (&frame);
      gst_harness_teardown (hn);
      g_free (launch);
      g_free (px);
    }
  }
  g_rand_free (rand);
}

GST_END_TEST;

GST_START_TEST (test_property_defaults)
{
  GstElement *e = gst_element_factory_make ("gray16color", NULL);
  guint alpha;
  gchar *palette;

  fail_unless (e != NULL);
  g_object_get (e, "alpha", &alpha, "palette", &palette, NULL);
  fail_unless_equals_int (alpha, 255);
  fail_unless_equals_string (palette, "turbo");
  g_free (palette);

  g_object_set (e, "palette", "no-such-palette", NULL);
  g_object_get (e, "palette", &palette, NULL);
  fail_unless_equals_string (palette, "turbo");
  g_free (palette);
  gst_object_unref (e);
}

GST_END_TEST;

GST_START_TEST (test_property_change_while_playing)
{
  GRand *rand = g_rand_new_with_seed (12);
  const gint w = 9, h = 2;
  guint16 *px = random_frame (rand, w, h, 0, 65535);
  GstHarness *hn = harness_new ("gray16color", w, h, "RGBA");
  GstVideoFrame frame;

  push_and_map (hn, px, w, h, test_stride (w, 0), &frame);
  check_frame (&frame, px, w, h, &formats[2], gray16_to_rgb, 255);
  unmap_frame (&frame);

  GstElement *e = gst_harness_find_element (hn, "gray16color");
  g_object_set (e, "palette", "prism", NULL);
  push_and_map (hn, px, w, h, test_stride (w, 1), &frame);
  check_frame (&frame, px, w, h, &formats[2], gray16_to_rgb_prism, 255);
  unmap_frame (&frame);

  g_object_set (e, "alpha", 9, NULL);
  push_and_map (hn, px, w, h, test_stride (w, 2), &frame);
  check_frame (&frame, px, w, h, &formats[2], gray16_to_rgb_prism, 9);
  unmap_frame (&frame);
  gst_object_unref (e);
  gst_harness_teardown (hn);
  g_free (px);
  g_rand_free (rand);
}

GST_END_TEST;

GST_START_TEST (test_rejects_other_input)
{
  GstHarness *h = gst_harness_new ("gray16color");
  gst_harness_set_src_caps_str (h,
      "video/x-raw,format=GRAY8,width=4,height=2,framerate=30/1");
  fail_unless_equals_int (gst_harness_push (h, gst_buffer_new_allocate (NULL,
              8, NULL)), GST_FLOW_NOT_NEGOTIATED);
  gst_harness_teardown (h);
}

GST_END_TEST;

GST_START_TEST (test_caps_query)
{
  const gchar *const src_formats[] = { "RGBx", "BGRx", "RGBA", "BGRA",
    "RGB16", "BGR16", "RGB15"
  };
  const gchar *const sink_formats[] = { "GRAY16_LE" };
  const gchar *const rgb16[] = { "RGB16" };

  check_pad_caps ("gray16color", "src", NULL, src_formats,
      G_N_ELEMENTS (src_formats));
  check_pad_caps ("gray16color", "sink", NULL, sink_formats, 1);
  check_pad_caps ("gray16color", "src", "video/x-raw,format=RGB16", rgb16, 1);
}

GST_END_TEST;

GST_START_TEST (test_palette_names)
{
  const gchar *names[] = { "turbo", "viridis", "magma", "jet", "prism" };
  GstElement *e = gst_element_factory_make ("gray16color", NULL);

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

/* Palette and alpha changes from other threads while frames flow. Each
 * output frame must come from one palette and one alpha value. */
GST_START_TEST (test_stress_property_changes)
{
  const gint w = 64, h = 16;
  GRand *rand = g_rand_new_with_seed (13);
  guint16 *px = random_frame (rand, w, h, 0, 65535);
  GstHarness *hn = gst_harness_new ("gray16color");
  GValue v[4] = { G_VALUE_INIT, G_VALUE_INIT, G_VALUE_INIT, G_VALUE_INIT };
  const gchar *props[4] = { "palette", "palette", "alpha", "alpha" };
  GstHarnessThread *threads[4];

  gst_harness_set_src_caps (hn, gst_caps_new_simple ("video/x-raw",
          "format", G_TYPE_STRING, "GRAY16_LE", "width", G_TYPE_INT, w,
          "height", G_TYPE_INT, h, "framerate", GST_TYPE_FRACTION, 30, 1, NULL));
  gst_harness_set_sink_caps_str (hn, "video/x-raw,format=RGBA");
  g_value_init (&v[0], G_TYPE_STRING);
  g_value_set_string (&v[0], "turbo");
  g_value_init (&v[1], G_TYPE_STRING);
  g_value_set_string (&v[1], "prism");
  g_value_init (&v[2], G_TYPE_UINT);
  g_value_set_uint (&v[2], 10);
  g_value_init (&v[3], G_TYPE_UINT);
  g_value_set_uint (&v[3], 200);
  /* the first frames can come before the threads set the properties */
  g_object_set (hn->element, "palette", "turbo", "alpha", 10, NULL);
  for (guint t = 0; t < 4; t++)
    threads[t] = gst_harness_stress_property_start_full (hn, props[t], &v[t],
        0);

  for (gint i = 0; i < 200; i++) {
    GstVideoFrame frame;
    push_and_map (hn, px, w, h, test_stride (w, i), &frame);
    const guint8 *p0 = frame_px (&frame, 0, 0, 4);
    const Palette pal = memcmp (p0, gray16_to_rgb_prism[px[0]], 3) == 0 ?
        gray16_to_rgb_prism : gray16_to_rgb;
    const guint alpha = p0[3];
    fail_unless (alpha == 10 || alpha == 200, "alpha %u", alpha);
    check_frame (&frame, px, w, h, &formats[2], pal, alpha);
    unmap_frame (&frame);
  }
  for (guint t = 0; t < 4; t++) {
    gst_harness_stress_thread_stop (threads[t]);
    g_value_unset (&v[t]);
  }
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
  guint16 *px = random_frame (rand, w, h, 0, 65535);

  for (guint f = 0; f < G_N_ELEMENTS (x_formats); f++) {
    gchar *launch = g_strdup_printf ("gray16color palette=viridis ! "
        "video/x-raw,format=%s ! videoconvert", x_formats[f]);
    GstHarness *hn = harness_new (launch, w, h, "RGBA");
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
gray16color_suite (void)
{
  Suite *s = suite_create ("gray16color");
  TCase *tc = tcase_create ("general");

  suite_add_tcase (s, tc);
  tcase_add_test (tc, test_formats_and_palettes);
  tcase_add_test (tc, test_property_defaults);
  tcase_add_test (tc, test_property_change_while_playing);
  tcase_add_test (tc, test_rejects_other_input);
  tcase_add_test (tc, test_caps_query);
  tcase_add_test (tc, test_palette_names);
  tcase_add_test (tc, test_stress_property_changes);
  tcase_add_test (tc, test_x_byte_opaque_after_videoconvert);
  return s;
}

GST_CHECK_MAIN (gray16color);
