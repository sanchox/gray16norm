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
  if (!strcmp (format, "RGBA") || !strcmp (format, "BGRA"))
    fail_unless_equals_int (p[3], alpha);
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
  return s;
}

GST_CHECK_MAIN (gray16color);
