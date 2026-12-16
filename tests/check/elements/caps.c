// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Caps tests for all elements: accept-caps queries, the transform_caps,
 * set_caps and transform_frame virtual methods (called through the public
 * class structures, so caps that pad checks reject can reach them).
 */

#include "common.h"

typedef struct {
  const gchar *factory;
  const gchar *const *src_formats;
  guint n_src;
  /* the element removes colorimetry and chroma-site */
  gboolean drops_colorimetry;
  /* frames with zero size give GST_FLOW_ERROR */
  gboolean checks_frame_size;
} ElementCaps;

static const gchar *const norm_src[] = { "GRAY8", "RGB", "BGR", "RGBx", "BGRx",
  "RGBA", "BGRA"
};
static const gchar *const color_src[] = { "RGBx", "BGRx", "RGBA", "BGRA",
  "RGB16", "BGR16", "RGB15"
};
static const gchar *const window_src[] = { "GRAY8" };

static const ElementCaps elements[] = {
  {"gray16norm", norm_src, G_N_ELEMENTS (norm_src), TRUE, TRUE},
  {"gray16color", color_src, G_N_ELEMENTS (color_src), TRUE, FALSE},
  {"gray16window", window_src, G_N_ELEMENTS (window_src), FALSE, TRUE},
};

#define FULL_FIELDS "width=8,height=2,framerate=30/1,pixel-aspect-ratio=1/1," \
  "interlace-mode=progressive"

static GstCaps *
video_caps (const gchar * format, const gchar * extra)
{
  gchar *s = g_strdup_printf ("video/x-raw,format=%s,%s%s%s", format,
      FULL_FIELDS, extra ? "," : "", extra ? extra : "");
  GstCaps *caps = gst_caps_from_string (s);
  g_free (s);
  fail_unless (caps != NULL);
  return caps;
}

static gboolean
in_list (const gchar * f, const gchar * const *list, guint n)
{
  for (guint i = 0; i < n; i++)
    if (!g_strcmp0 (f, list[i]))
      return TRUE;
  return FALSE;
}

static GstCaps *
transform_caps (GstElement * e, GstPadDirection dir, GstCaps * caps,
    GstCaps * filter)
{
  return GST_BASE_TRANSFORM_GET_CLASS (e)->transform_caps (GST_BASE_TRANSFORM
      (e), dir, caps, filter);
}

/* System-memory structures of caps */
static GstCaps *
system_memory_only (GstCaps * caps)
{
  GstCaps *out = gst_caps_new_empty ();
  for (guint i = 0; i < gst_caps_get_size (caps); i++) {
    GstCapsFeatures *f = gst_caps_get_features (caps, i);
    if (f == NULL || gst_caps_features_is_equal (f,
            GST_CAPS_FEATURES_MEMORY_SYSTEM_MEMORY))
      gst_caps_append_structure (out,
          gst_structure_copy (gst_caps_get_structure (caps, i)));
  }
  return out;
}

static void
check_fields_kept (const GstStructure * s)
{
  gint w = 0, h = 0, n = 0, d = 0;
  fail_unless (gst_structure_get_int (s, "width", &w) && w == 8);
  fail_unless (gst_structure_get_int (s, "height", &h) && h == 2);
  fail_unless (gst_structure_get_fraction (s, "framerate", &n, &d) && n == 30
      && d == 1);
  fail_unless (gst_structure_get_fraction (s, "pixel-aspect-ratio", &n, &d)
      && n == 1 && d == 1);
  fail_unless_equals_string (gst_structure_get_string (s, "interlace-mode"),
      "progressive");
}

GST_START_TEST (test_accept_caps)
{
  for (guint i = 0; i < G_N_ELEMENTS (elements); i++) {
    const ElementCaps *ec = &elements[i];
    GstElement *e = gst_element_factory_make (ec->factory, NULL);
    GstPad *sink = gst_element_get_static_pad (e, "sink");
    GstPad *src = gst_element_get_static_pad (e, "src");
    const gchar *probes[] = { "GRAY16_LE", "GRAY16_BE", "GRAY8", "RGB",
      "RGBx", "RGB16", "I420", "NV12"
    };

    for (guint p = 0; p < G_N_ELEMENTS (probes); p++) {
      GstCaps *caps = video_caps (probes[p], NULL);
      const gboolean sink_ok = !strcmp (probes[p], "GRAY16_LE");
      const gboolean src_ok = in_list (probes[p], ec->src_formats, ec->n_src);
      fail_unless_equals_int (gst_pad_query_accept_caps (sink, caps), sink_ok);
      fail_unless_equals_int (gst_pad_query_accept_caps (src, caps), src_ok);
      gst_caps_unref (caps);
    }
    gst_object_unref (sink);
    gst_object_unref (src);
    gst_object_unref (e);
  }
}

GST_END_TEST;

GST_START_TEST (test_transform_caps_sink_to_src)
{
  for (guint i = 0; i < G_N_ELEMENTS (elements); i++) {
    const ElementCaps *ec = &elements[i];
    GstElement *e = gst_element_factory_make (ec->factory, NULL);
    GstCaps *in = video_caps ("GRAY16_LE", "colorimetry=1:4:0:0,"
        "chroma-site=jpeg");
    GstCaps *all = transform_caps (e, GST_PAD_SINK, in, NULL);
    GstCaps *out = system_memory_only (all);

    fail_unless_equals_int (gst_caps_get_size (out), ec->n_src);
    for (guint k = 0; k < gst_caps_get_size (out); k++) {
      const GstStructure *s = gst_caps_get_structure (out, k);
      fail_unless_equals_string (gst_structure_get_string (s, "format"),
          ec->src_formats[k]);
      check_fields_kept (s);
      fail_unless_equals_int (gst_structure_has_field (s, "colorimetry"),
          !ec->drops_colorimetry);
      fail_unless_equals_int (gst_structure_has_field (s, "chroma-site"),
          !ec->drops_colorimetry);
    }
    gst_caps_unref (out);
    gst_caps_unref (all);
    gst_caps_unref (in);
    gst_object_unref (e);
  }
}

GST_END_TEST;

GST_START_TEST (test_transform_caps_src_to_sink)
{
  for (guint i = 0; i < G_N_ELEMENTS (elements); i++) {
    const ElementCaps *ec = &elements[i];
    GstElement *e = gst_element_factory_make (ec->factory, NULL);

    for (guint k = 0; k < ec->n_src; k++) {
      GstCaps *in = video_caps (ec->src_formats[k], NULL);
      GstCaps *all = transform_caps (e, GST_PAD_SRC, in, NULL);
      GstCaps *out = system_memory_only (all);

      fail_unless_equals_int (gst_caps_get_size (out), 1);
      fail_unless_equals_string (gst_structure_get_string
          (gst_caps_get_structure (out, 0), "format"), "GRAY16_LE");
      check_fields_kept (gst_caps_get_structure (out, 0));
      gst_caps_unref (out);
      gst_caps_unref (all);
      gst_caps_unref (in);
    }
    gst_object_unref (e);
  }
}

GST_END_TEST;

GST_START_TEST (test_transform_caps_any_empty_filter)
{
  for (guint i = 0; i < G_N_ELEMENTS (elements); i++) {
    const ElementCaps *ec = &elements[i];
    GstElement *e = gst_element_factory_make (ec->factory, NULL);
    GstCaps *any = gst_caps_new_any ();
    GstCaps *empty = gst_caps_new_empty ();
    GstPad *src = gst_element_get_static_pad (e, "src");
    GstPad *sink = gst_element_get_static_pad (e, "sink");
    GstCaps *src_tmpl = gst_pad_get_pad_template_caps (src);
    GstCaps *sink_tmpl = gst_pad_get_pad_template_caps (sink);
    gchar *last = g_strdup_printf ("video/x-raw,format=%s",
        ec->src_formats[ec->n_src - 1]);
    GstCaps *filter = gst_caps_from_string (last);
    GstCaps *r;

    /* ANY: the template caps of the other pad */
    r = transform_caps (e, GST_PAD_SINK, any, NULL);
    fail_unless (gst_caps_is_equal (r, src_tmpl), "%" GST_PTR_FORMAT, r);
    gst_caps_unref (r);
    r = transform_caps (e, GST_PAD_SRC, any, NULL);
    fail_unless (gst_caps_is_equal (r, sink_tmpl), "%" GST_PTR_FORMAT, r);
    gst_caps_unref (r);

    /* ANY with a filter: only the filtered format */
    r = transform_caps (e, GST_PAD_SINK, any, filter);
    fail_unless (gst_caps_is_equal (r, filter), "%" GST_PTR_FORMAT, r);
    gst_caps_unref (r);

    /* EMPTY gives EMPTY */
    r = transform_caps (e, GST_PAD_SINK, empty, NULL);
    fail_unless (gst_caps_is_empty (r));
    gst_caps_unref (r);
    r = transform_caps (e, GST_PAD_SRC, empty, NULL);
    fail_unless (gst_caps_is_empty (r));
    gst_caps_unref (r);

    /* concrete caps with a filter: only the filtered format */
    {
      GstCaps *in = video_caps ("GRAY16_LE", NULL);
      GstCaps *out;
      r = transform_caps (e, GST_PAD_SINK, in, filter);
      out = system_memory_only (r);
      fail_unless_equals_int (gst_caps_get_size (out), 1);
      fail_unless_equals_string (gst_structure_get_string
          (gst_caps_get_structure (out, 0), "format"),
          ec->src_formats[ec->n_src - 1]);
      gst_caps_unref (out);
      gst_caps_unref (r);
      gst_caps_unref (in);
    }

    g_free (last);
    gst_caps_unref (filter);
    gst_caps_unref (src_tmpl);
    gst_caps_unref (sink_tmpl);
    gst_object_unref (src);
    gst_object_unref (sink);
    gst_caps_unref (any);
    gst_caps_unref (empty);
    gst_object_unref (e);
  }
}

GST_END_TEST;

GST_START_TEST (test_transform_caps_several_structures)
{
  for (guint i = 0; i < G_N_ELEMENTS (elements); i++) {
    const ElementCaps *ec = &elements[i];
    GstElement *e = gst_element_factory_make (ec->factory, NULL);
    GstCaps *in = gst_caps_from_string ("video/x-raw,format=GRAY16_LE,"
        "width=8,height=2; video/x-raw,format=GRAY16_LE,width=16,height=4");
    GstCaps *all = transform_caps (e, GST_PAD_SINK, in, NULL);
    GstCaps *out = system_memory_only (all);

    fail_unless_equals_int (gst_caps_get_size (out), 2 * ec->n_src);
    for (guint k = 0; k < gst_caps_get_size (out); k++) {
      gint w;
      fail_unless (gst_structure_get_int (gst_caps_get_structure (out, k),
              "width", &w));
      fail_unless_equals_int (w, k < ec->n_src ? 8 : 16);
    }
    gst_caps_unref (out);
    gst_caps_unref (all);
    gst_caps_unref (in);
    gst_object_unref (e);
  }
}

GST_END_TEST;

static gboolean
set_caps (GstElement * e, const gchar * in_format, const gchar * out_format)
{
  GstCaps *in = video_caps (in_format, NULL);
  GstCaps *out = video_caps (out_format, NULL);
  gboolean ret = GST_BASE_TRANSFORM_GET_CLASS (e)->set_caps
      (GST_BASE_TRANSFORM (e), in, out);
  gst_caps_unref (in);
  gst_caps_unref (out);
  return ret;
}

/* set_caps with caps that the pads reject: the element must refuse them */
GST_START_TEST (test_set_caps)
{
  for (guint i = 0; i < G_N_ELEMENTS (elements); i++) {
    const ElementCaps *ec = &elements[i];
    GstElement *e = gst_element_factory_make (ec->factory, NULL);

    for (guint k = 0; k < ec->n_src; k++)
      fail_unless (set_caps (e, "GRAY16_LE", ec->src_formats[k]),
          "%s: GRAY16_LE -> %s", ec->factory, ec->src_formats[k]);
    fail_if (set_caps (e, "GRAY8", ec->src_formats[0]), "%s: GRAY8 input",
        ec->factory);
    fail_if (set_caps (e, "GRAY16_BE", ec->src_formats[0]),
        "%s: GRAY16_BE input", ec->factory);
    fail_if (set_caps (e, "GRAY16_LE", "I420"), "%s: I420 output",
        ec->factory);
    fail_if (set_caps (e, "GRAY16_LE", "GRAY16_LE"), "%s: GRAY16_LE output",
        ec->factory);
    gst_object_unref (e);
  }
}

GST_END_TEST;

/* transform_frame with a zero-size frame */
GST_START_TEST (test_transform_frame_zero_size)
{
  for (guint i = 0; i < G_N_ELEMENTS (elements); i++) {
    const ElementCaps *ec = &elements[i];
    GstElement *e;
    GstVideoFrame in, out;
    guint8 data[64] = { 0 };

    if (!ec->checks_frame_size)
      continue;
    e = gst_element_factory_make (ec->factory, NULL);
    fail_unless (set_caps (e, "GRAY16_LE", "GRAY8"));
    memset (&in, 0, sizeof (in));
    memset (&out, 0, sizeof (out));
    gst_video_info_init (&in.info);
    gst_video_info_init (&out.info);
    in.info.finfo = gst_video_format_get_info (GST_VIDEO_FORMAT_GRAY16_LE);
    out.info.finfo = gst_video_format_get_info (GST_VIDEO_FORMAT_GRAY8);
    in.info.width = out.info.width = 0;
    in.info.height = out.info.height = 2;
    in.info.stride[0] = 16;
    out.info.stride[0] = 8;
    in.data[0] = out.data[0] = data;
    fail_unless_equals_int (GST_VIDEO_FILTER_GET_CLASS (e)->transform_frame
        (GST_VIDEO_FILTER (e), &in, &out), GST_FLOW_ERROR);
    gst_object_unref (e);
  }
}

GST_END_TEST;

static Suite *
caps_suite (void)
{
  Suite *s = suite_create ("caps");
  TCase *tc = tcase_create ("general");

  suite_add_tcase (s, tc);
  tcase_add_test (tc, test_accept_caps);
  tcase_add_test (tc, test_transform_caps_sink_to_src);
  tcase_add_test (tc, test_transform_caps_src_to_sink);
  tcase_add_test (tc, test_transform_caps_any_empty_filter);
  tcase_add_test (tc, test_transform_caps_several_structures);
  tcase_add_test (tc, test_set_caps);
  tcase_add_test (tc, test_transform_frame_zero_size);
  return s;
}

GST_CHECK_MAIN (caps);
