// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Test vectors: run every case of tests/vectors/vectors.txt and compare
 * the MD5 of the visible bytes of each output frame with the expected
 * value from the reference model (tests/vectors/make_vectors.py).
 * VECTORS_DIR overrides the directory (default tests/vectors).
 */

#include "common.h"

typedef struct {
  gint width, height, frames;
  guint16 *px;                  /* host byte order */
} Vector;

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

/* Run one case; append a line to "errors" for each frame that differs */
static void
run_case (const Vector * v, const gchar * name, const gchar * launch,
    const gchar * format, gchar ** want, guint variant, GString * errors)
{
  GstHarness *h = harness_new (launch, v->width, v->height, format);
  const gsize frame_px = (gsize) v->width * v->height;

  fail_unless_equals_int (g_strv_length (want), v->frames);
  for (gint f = 0; f < v->frames; f++) {
    GstVideoFrame frame;
    GChecksum *ck = g_checksum_new (G_CHECKSUM_MD5);
    gint bpp;

    push_and_map (h, v->px + f * frame_px, v->width, v->height,
        test_stride (v->width, variant + f), &frame);
    bpp = GST_VIDEO_FORMAT_INFO_PSTRIDE (frame.info.finfo, 0);
    for (gint y = 0; y < v->height; y++)
      g_checksum_update (ck, frame_row (&frame, y), (gssize) v->width * bpp);
    if (strcmp (g_checksum_get_string (ck), want[f]) != 0)
      g_string_append_printf (errors, "%s | %s | %s | frame %d: got %s want %s\n",
          name, launch, format, f, g_checksum_get_string (ck), want[f]);
    g_checksum_free (ck);
    unmap_frame (&frame);
  }
  gst_harness_teardown (h);
}

GST_START_TEST (test_vectors)
{
  gchar *path = g_strdup_printf ("%s/vectors.txt", vectors_dir ());
  gchar *text = NULL;
  gchar **lines;
  GHashTable *vectors = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
      free_vector);
  GString *errors = g_string_new (NULL);
  guint cases = 0;

  fail_unless (g_file_get_contents (path, &text, NULL, NULL), "cannot read %s",
      path);
  lines = g_strsplit (text, "\n", -1);
  for (guint i = 0; lines[i]; i++) {
    if (g_str_has_prefix (lines[i], "vector ")) {
      gchar **f = g_strsplit (lines[i], " ", -1);
      fail_unless_equals_int (g_strv_length (f), 6);
      g_hash_table_insert (vectors, g_strdup (f[1]), load_vector (f));
      g_strfreev (f);
    } else if (g_str_has_prefix (lines[i], "case ")) {
      /* case VECTOR | LAUNCH | FORMAT | MD5,MD5,... */
      gchar **f = g_strsplit (lines[i] + 5, "|", -1);
      fail_unless_equals_int (g_strv_length (f), 4);
      for (guint k = 0; k < 4; k++)
        g_strstrip (f[k]);
      const Vector *v = g_hash_table_lookup (vectors, f[0]);
      fail_unless (v != NULL, "unknown vector %s", f[0]);
      gchar **want = g_strsplit (f[3], ",", -1);
      run_case (v, f[0], f[1], f[2], want, cases, errors);
      g_strfreev (want);
      g_strfreev (f);
      cases++;
    }
  }
  GST_INFO ("%u cases", cases);
  fail_unless (cases > 0, "no cases in %s", path);
  fail_unless (errors->len == 0, "frames differ from the reference:\n%s",
      errors->str);

  g_string_free (errors, TRUE);
  g_hash_table_unref (vectors);
  g_strfreev (lines);
  g_free (text);
  g_free (path);
}

GST_END_TEST;

static Suite *
vectors_suite (void)
{
  Suite *s = suite_create ("vectors");
  TCase *tc = tcase_create ("general");

  suite_add_tcase (s, tc);
  tcase_set_timeout (tc, 300);
  tcase_add_test (tc, test_vectors);
  return s;
}

GST_CHECK_MAIN (vectors);
