// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Element tests for gray16window. Expected pixels come from the documented
 * algorithm, independent of the element code.
 */

#include "common.h"

static guint
expected_shift (const guint16 * px, gint n)
{
  guint16 and_mask = 0xffff, or_mask = 0;
  for (gint i = 0; i < n; i++) {
    and_mask &= px[i];
    or_mask |= px[i];
  }
  const guint change = and_mask ^ or_mask;
  if (change == 0)
    return 0;
  guint msb = 0;
  while ((change >> (msb + 1)) != 0)
    msb++;
  return msb >= 7 ? msb - 7 : 0;
}

static void
run_case (guint16 * px, gint w, gint h, guint stride_variant, guint want_shift)
{
  GstHarness *hn = harness_new ("gray16window", w, h, "GRAY8");
  GstVideoFrame frame;

  fail_unless_equals_int (expected_shift (px, w * h), want_shift);
  push_and_map (hn, px, w, h, test_stride (w, stride_variant), &frame);
  for (gint y = 0; y < h; y++)
    for (gint x = 0; x < w; x++)
      fail_unless_equals_int (frame_row (&frame, y)[x],
          (px[y * w + x] >> want_shift) & 0xff);
  unmap_frame (&frame);
  gst_harness_teardown (hn);
}

GST_START_TEST (test_bit_window)
{
  GRand *rand = g_rand_new_with_seed (21);
  const struct {
    guint16 lo, hi;
    guint shift;
  } cases[] = {
    /* changing bits 0..11 -> shift 4 */
    {0x0300, 0x0aff, 4},
    /* changing bits 0..6 -> shift 0 */
    {0x1234, 0x1240, 0},
    /* changing bits 0..15 -> shift 8 */
    {0, 0xffff, 8},
    /* changing bits 0..7 -> shift 0 */
    {0x4400, 0x44ff, 0},
    /* changing bits 0..8 -> shift 1 */
    {0x0400, 0x05ff, 1},
  };

  for (guint c = 0; c < G_N_ELEMENTS (cases); c++)
    for (guint i = 0; i < G_N_ELEMENTS (test_widths); i++) {
      const gint w = test_widths[i], h = test_heights[i];
      guint16 *px = random_frame (rand, w, h, cases[c].lo, cases[c].hi);
      if (w * h < 2) {
        g_free (px);
        continue;
      }
      run_case (px, w, h, c + i, cases[c].shift);
      g_free (px);
    }
  g_rand_free (rand);
}

GST_END_TEST;

GST_START_TEST (test_flat_frame)
{
  guint16 px[9 * 2];
  for (guint i = 0; i < G_N_ELEMENTS (px); i++)
    px[i] = 0xabcd;
  run_case (px, 9, 2, 1, 0);
}

GST_END_TEST;

GST_START_TEST (test_rejects_other_input)
{
  GstHarness *h = gst_harness_new ("gray16window");
  gst_harness_set_src_caps_str (h,
      "video/x-raw,format=GRAY8,width=4,height=2,framerate=30/1");
  fail_unless_equals_int (gst_harness_push (h, gst_buffer_new_allocate (NULL,
              8, NULL)), GST_FLOW_NOT_NEGOTIATED);
  gst_harness_teardown (h);
}

GST_END_TEST;

GST_START_TEST (test_caps_query)
{
  const gchar *const gray8[] = { "GRAY8" };
  const gchar *const gray16[] = { "GRAY16_LE" };

  check_pad_caps ("gray16window", "src", NULL, gray8, 1);
  check_pad_caps ("gray16window", "sink", NULL, gray16, 1);
}

GST_END_TEST;

static Suite *
gray16window_suite (void)
{
  Suite *s = suite_create ("gray16window");
  TCase *tc = tcase_create ("general");

  suite_add_tcase (s, tc);
  tcase_add_test (tc, test_bit_window);
  tcase_add_test (tc, test_flat_frame);
  tcase_add_test (tc, test_rejects_other_input);
  tcase_add_test (tc, test_caps_query);
  return s;
}

GST_CHECK_MAIN (gray16window);
