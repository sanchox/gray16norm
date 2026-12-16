#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <stdio.h>
#include <stdlib.h>

/* usage: bench "<element ! caps>" frames width height
 * Prints the mean time per frame in ms. */
int main (int argc, char **argv)
{
  gst_init (&argc, &argv);
  if (argc < 5) return 2;
  const int n = atoi (argv[2]), w = atoi (argv[3]), h = atoi (argv[4]);
  const gsize stride = ((gsize) w * 2 + 3) & ~(gsize) 3, size = stride * h;
  enum { K = 8 };
  guint8 *frames[K];
  guint32 seed = 12345;
  for (int k = 0; k < K; k++) {
    frames[k] = g_malloc (size);
    guint16 lo = (guint16) (500 + 900 * k), hi = (guint16) (30000 + 3000 * k);
    for (int y = 0; y < h; y++) {
      guint16 *row = (guint16 *) (frames[k] + y * stride);
      for (int x = 0; x < w; x++) {
        seed = seed * 1664525u + 1013904223u;
        row[x] = (guint16) (lo + (seed >> 8) % (guint32) (hi - lo + 1));
      }
    }
  }
  gchar *desc = g_strdup_printf ("appsrc name=src format=time is-live=false "
      "block=true max-buffers=4 caps=video/x-raw,format=GRAY16_LE,width=%d,"
      "height=%d,framerate=30/1 ! %s ! fakesink sync=false", w, h, argv[1]);
  GError *err = NULL;
  GstElement *p = gst_parse_launch (desc, &err);
  if (!p) { fprintf (stderr, "parse: %s\n", err->message); return 2; }
  GstElement *src = gst_bin_get_by_name (GST_BIN (p), "src");
  gst_element_set_state (p, GST_STATE_PLAYING);
  gint64 t0 = g_get_monotonic_time ();
  for (int i = 0; i < n; i++) {
    GstBuffer *b = gst_buffer_new_wrapped_full (GST_MEMORY_FLAG_READONLY,
        frames[i % K], size, 0, size, NULL, NULL);
    GST_BUFFER_PTS (b) = (GstClockTime) i * GST_SECOND / 30;
    GST_BUFFER_DURATION (b) = GST_SECOND / 30;
    if (gst_app_src_push_buffer (GST_APP_SRC (src), b) != GST_FLOW_OK) break;
  }
  gst_app_src_end_of_stream (GST_APP_SRC (src));
  GstBus *bus = gst_element_get_bus (p);
  GstMessage *m = gst_bus_timed_pop_filtered (bus, GST_CLOCK_TIME_NONE,
      GST_MESSAGE_EOS | GST_MESSAGE_ERROR);
  gint64 t1 = g_get_monotonic_time ();
  int rc = 0;
  if (GST_MESSAGE_TYPE (m) == GST_MESSAGE_ERROR) {
    gst_message_parse_error (m, &err, NULL);
    fprintf (stderr, "error: %s\n", err->message);
    rc = 1;
  }
  printf ("%.3f\n", (double) (t1 - t0) / 1000.0 / n);
  gst_message_unref (m);
  gst_object_unref (bus);
  gst_element_set_state (p, GST_STATE_NULL);
  return rc;
}
