// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Test vectors: run every case of tests/vectors/vectors.txt and compare
 * the output with the expected MD5 values from the reference model
 * (tests/vectors/make_vectors.py).
 *
 * test_harness: MD5 of the visible bytes of each output frame (GstHarness).
 * test_videocodectestsink: checksum of all output frames, computed by the
 *   videocodectestsink element (gst-plugins-bad). This sink takes YUV
 *   formats only; the manifest gives the method for each case:
 *   y42b: the output bytes are read as Y42B with a width of row / 2. Rows
 *     are a multiple of 16 bytes, so Y42B has no row padding.
 *   gray-y444: GRAY8 through videoconvert to Y444 (no loss).
 *   gbr-y444: RGB formats through videoconvert to planar GBR (no loss),
 *     read as Y444, which has the same layout.
 *
 * VECTORS_DIR overrides the directory (default tests/vectors).
 * GRAY16_REQUIRE_TOOLS=1 makes a missing videocodectestsink a failure.
 */

#include "common.h"

typedef struct {
  gint width, height, frames;
  guint16 *px;                  /* host byte order */
} Vector;

typedef struct {
  gchar *vector, *launch, *format, *sink_method, *sink_md5;
  gchar **frame_md5;
} Case;

typedef struct {
  GHashTable *vectors;          /* name -> Vector */
  GPtrArray *cases;             /* Case */
} Manifest;

static const gchar *
vectors_dir (void)
{
  const gchar *d = g_getenv ("VECTORS_DIR");
  return d ? d : "tests/vectors";
}

static gchar *
md5_hex (const guint8 * data, gsize len)
{
  return g_compute_checksum_for_data (G_CHECKSUM_MD5, data, len);
}

static Vector *
load_vector (gchar ** f)
{
  /* f: vector NAME WIDTH HEIGHT FRAMES MD5 */
  Vector *v = g_new0 (Vector, 1);
  gchar *path = g_strdup_printf ("%s/%s.gray16", vectors_dir (), f[1]);
  gchar *data = NULL;
  gsize len = 0;
  gchar *md5;

  v->width = atoi (f[2]);
  v->height = atoi (f[3]);
  v->frames = atoi (f[4]);
  fail_unless (g_file_get_contents (path, &data, &len, NULL), "cannot read %s",
      path);
  fail_unless_equals_uint64 (len,
      (guint64) v->width * v->height * v->frames * 2);
  md5 = md5_hex ((const guint8 *) data, len);
  fail_unless_equals_string (md5, f[5]);
  v->px = g_new (guint16, len / 2);
  for (gsize i = 0; i < len / 2; i++)
    v->px[i] = GST_READ_UINT16_LE (data + 2 * i);
  g_free (md5);
  g_free (data);
  g_free (path);
  return v;
}

static void
free_vector (gpointer p)
{
  Vector *v = p;
  g_free (v->px);
  g_free (v);
}

static void
free_case (gpointer p)
{
  Case *c = p;
  g_free (c->vector);
  g_free (c->launch);
  g_free (c->format);
  g_free (c->sink_method);
  g_free (c->sink_md5);
  g_strfreev (c->frame_md5);
  g_free (c);
}

static Manifest *
load_manifest (void)
{
  Manifest *m = g_new0 (Manifest, 1);
  gchar *path = g_strdup_printf ("%s/vectors.txt", vectors_dir ());
  gchar *text = NULL;
  gchar **lines;

  m->vectors = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
      free_vector);
  m->cases = g_ptr_array_new_with_free_func (free_case);
  fail_unless (g_file_get_contents (path, &text, NULL, NULL), "cannot read %s",
      path);
  lines = g_strsplit (text, "\n", -1);
  for (guint i = 0; lines[i]; i++) {
    if (g_str_has_prefix (lines[i], "vector ")) {
      gchar **f = g_strsplit (lines[i], " ", -1);
      fail_unless_equals_int (g_strv_length (f), 6);
      g_hash_table_insert (m->vectors, g_strdup (f[1]), load_vector (f));
      g_strfreev (f);
    } else if (g_str_has_prefix (lines[i], "case ")) {
      /* case VECTOR | LAUNCH | FORMAT | MD5,MD5,... | METHOD MD5 */
      gchar **f = g_strsplit (lines[i] + 5, "|", -1);
      Case *c = g_new0 (Case, 1);
      const Vector *v;

      fail_unless_equals_int (g_strv_length (f), 5);
      for (guint k = 0; k < 5; k++)
        g_strstrip (f[k]);
      c->vector = g_strdup (f[0]);
      c->launch = g_strdup (f[1]);
      c->format = g_strdup (f[2]);
      c->frame_md5 = g_strsplit (f[3], ",", -1);
      {
        gchar **ms = g_strsplit (f[4], " ", -1);
        fail_unless_equals_int (g_strv_length (ms), 2);
        c->sink_method = g_strdup (ms[0]);
        c->sink_md5 = g_strdup (ms[1]);
        g_strfreev (ms);
      }
      v = g_hash_table_lookup (m->vectors, c->vector);
      fail_unless (v != NULL, "unknown vector %s", c->vector);
      fail_unless_equals_int (g_strv_length (c->frame_md5), v->frames);
      g_ptr_array_add (m->cases, c);
      g_strfreev (f);
    }
  }
  fail_unless (m->cases->len > 0, "no cases in %s", path);
  g_strfreev (lines);
  g_free (text);
  g_free (path);
  return m;
}

static void
free_manifest (Manifest * m)
{
  g_ptr_array_unref (m->cases);
  g_hash_table_unref (m->vectors);
  g_free (m);
}

/* Run one case; append a line to "errors" for each frame that differs */
static void
run_harness (const Vector * v, const Case * c, guint variant, GString * errors)
{
  GstHarness *h = harness_new (c->launch, v->width, v->height, c->format);
  const gsize frame_px = (gsize) v->width * v->height;

  for (gint f = 0; f < v->frames; f++) {
    GstVideoFrame frame;
    GChecksum *ck = g_checksum_new (G_CHECKSUM_MD5);
    gint bpp;

    push_and_map (h, v->px + f * frame_px, v->width, v->height,
        test_stride (v->width, variant + f), &frame);
    bpp = GST_VIDEO_FORMAT_INFO_PSTRIDE (frame.info.finfo, 0);
    for (gint y = 0; y < v->height; y++)
      g_checksum_update (ck, frame_row (&frame, y), (gssize) v->width * bpp);
    if (strcmp (g_checksum_get_string (ck), c->frame_md5[f]) != 0)
      g_string_append_printf (errors, "%s | %s | %s | frame %d: got %s want %s\n",
          c->vector, c->launch, c->format, f, g_checksum_get_string (ck),
          c->frame_md5[f]);
    g_checksum_free (ck);
    unmap_frame (&frame);
  }
  gst_harness_teardown (h);
}

GST_START_TEST (test_harness)
{
  Manifest *m = load_manifest ();
  GString *errors = g_string_new (NULL);

  for (guint i = 0; i < m->cases->len; i++) {
    const Case *c = g_ptr_array_index (m->cases, i);
    run_harness (g_hash_table_lookup (m->vectors, c->vector), c, i, errors);
  }
  GST_INFO ("%u cases", m->cases->len);
  fail_unless (errors->len == 0, "frames differ from the reference:\n%s",
      errors->str);

  g_string_free (errors, TRUE);
  free_manifest (m);
}

GST_END_TEST;

/* Play the pipeline to EOS; return the checksum of the
 * "conformance/checksum" message of videocodectestsink */
static gchar *
run_pipeline (const gchar * desc)
{
  GError *err = NULL;
  GstElement *p = gst_parse_launch (desc, &err);
  GstBus *bus;
  gchar *sum = NULL;
  gboolean done = FALSE;

  fail_unless (p != NULL, "%s: %s", desc, err ? err->message : "");
  bus = gst_element_get_bus (p);
  fail_if (gst_element_set_state (p, GST_STATE_PLAYING) ==
      GST_STATE_CHANGE_FAILURE, "cannot play %s", desc);
  while (!done) {
    GstMessage *msg = gst_bus_timed_pop_filtered (bus, 30 * GST_SECOND,
        GST_MESSAGE_ELEMENT | GST_MESSAGE_EOS | GST_MESSAGE_ERROR);
    const GstStructure *s;

    fail_unless (msg != NULL, "timeout: %s", desc);
    switch (GST_MESSAGE_TYPE (msg)) {
      case GST_MESSAGE_ELEMENT:
        s = gst_message_get_structure (msg);
        if (gst_structure_has_name (s, "conformance/checksum")) {
          fail_unless_equals_string (gst_structure_get_string (s,
                  "checksum-type"), "MD5");
          g_free (sum);
          sum = g_strdup (gst_structure_get_string (s, "checksum"));
        }
        break;
      case GST_MESSAGE_ERROR:
        gst_message_parse_error (msg, &err, NULL);
        fail ("%s: %s", desc, err->message);
        break;
      default:
        done = TRUE;
        break;
    }
    gst_message_unref (msg);
  }
  fail_unless (sum != NULL, "no checksum message: %s", desc);
  gst_element_set_state (p, GST_STATE_NULL);
  gst_object_unref (bus);
  gst_object_unref (p);
  return sum;
}

GST_START_TEST (test_videocodectestsink)
{
  GstElementFactory *factory = gst_element_factory_find ("videocodectestsink");
  Manifest *m;
  GString *errors;
  guint run = 0;

  if (factory == NULL) {
    fail_if (g_strcmp0 (g_getenv ("GRAY16_REQUIRE_TOOLS"), "1") == 0,
        "videocodectestsink not found (gst-plugins-bad)");
    g_print ("SKIP: videocodectestsink not found (gst-plugins-bad)\n");
    return;
  }
  gst_object_unref (factory);

  m = load_manifest ();
  errors = g_string_new (NULL);
  for (guint i = 0; i < m->cases->len; i++) {
    const Case *c = g_ptr_array_index (m->cases, i);
    const Vector *v = g_hash_table_lookup (m->vectors, c->vector);
    const GstVideoFormatInfo *finfo =
        gst_video_format_get_info (gst_video_format_from_string (c->format));
    const gint row = v->width * GST_VIDEO_FORMAT_INFO_PSTRIDE (finfo, 0);
    gchar *tail, *desc, *sum;

    if (!strcmp (c->sink_method, "y42b")) {
      fail_unless (row % 16 == 0, "%s: row of %d bytes", c->vector, row);
      tail = g_strdup_printf ("rawvideoparse use-sink-caps=false format=y42b "
          "width=%d height=%d framerate=30/1", row / 2, v->height);
    } else if (!strcmp (c->sink_method, "gray-y444")) {
      tail = g_strdup ("videoconvert ! video/x-raw,format=Y444");
    } else if (!strcmp (c->sink_method, "gbr-y444")) {
      tail = g_strdup_printf ("videoconvert ! video/x-raw,format=GBR ! "
          "rawvideoparse use-sink-caps=false format=y444 width=%d height=%d "
          "framerate=30/1", v->width, v->height);
    } else {
      fail ("unknown method %s", c->sink_method);
      continue;
    }
    desc = g_strdup_printf ("filesrc location=\"%s/%s.gray16\" ! "
        "rawvideoparse format=gray16-le width=%d height=%d "
        "plane-strides=<%d> framerate=30/1 ! %s ! video/x-raw,format=%s ! "
        "%s ! videocodectestsink sync=false", vectors_dir (), c->vector,
        v->width, v->height, 2 * v->width, c->launch, c->format, tail);
    sum = run_pipeline (desc);
    if (strcmp (sum, c->sink_md5) != 0)
      g_string_append_printf (errors, "%s | %s | %s | %s: got %s want %s\n",
          c->vector, c->launch, c->format, c->sink_method, sum, c->sink_md5);
    g_free (sum);
    g_free (desc);
    g_free (tail);
    run++;
  }
  GST_INFO ("%u of %u cases", run, m->cases->len);
  fail_unless_equals_int (run, m->cases->len);
  fail_unless (errors->len == 0, "streams differ from the reference:\n%s",
      errors->str);

  g_string_free (errors, TRUE);
  free_manifest (m);
}

GST_END_TEST;

static Suite *
vectors_suite (void)
{
  Suite *s = suite_create ("vectors");
  TCase *tc = tcase_create ("general");

  suite_add_tcase (s, tc);
  tcase_set_timeout (tc, 300);
  tcase_add_test (tc, test_harness);
  tcase_add_test (tc, test_videocodectestsink);
  return s;
}

GST_CHECK_MAIN (vectors);
