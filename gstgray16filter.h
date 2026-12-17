// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * GstGray16Filter: base class of the elements. It negotiates GRAY16_LE input
 * and the output formats of the subclass, in system memory and in linear
 * DMABuf memory (memory:DMABuf, format=DMA_DRM), and allocates the output
 * buffers: from the downstream pool, or from a DMA heap.
 */

#ifndef GST_GRAY16_FILTER_H
#define GST_GRAY16_FILTER_H

#include <gst/video/video.h>
#include <gst/video/gstvideofilter.h>

G_BEGIN_DECLS

#define GST_TYPE_GRAY16_FILTER            (gst_gray16_filter_get_type ())
#define GST_GRAY16_FILTER(obj)            (G_TYPE_CHECK_INSTANCE_CAST ((obj), GST_TYPE_GRAY16_FILTER, GstGray16Filter))
#define GST_GRAY16_FILTER_CLASS(klass)    (G_TYPE_CHECK_CLASS_CAST ((klass), GST_TYPE_GRAY16_FILTER, GstGray16FilterClass))
#define GST_GRAY16_FILTER_GET_CLASS(obj)  (G_TYPE_INSTANCE_GET_CLASS ((obj), GST_TYPE_GRAY16_FILTER, GstGray16FilterClass))
#define GST_IS_GRAY16_FILTER(obj)         (G_TYPE_CHECK_INSTANCE_TYPE ((obj), GST_TYPE_GRAY16_FILTER))

typedef struct _GstGray16Filter {
  GstVideoFilter parent;

  /* DMA heap device for output buffers; NULL: system memory */
  gchar *dma_heap;
} GstGray16Filter;

typedef struct _GstGray16FilterClass {
  GstVideoFilterClass parent_class;

  const gchar *const *src_formats;
  guint n_src_formats;
  /* remove colorimetry, chroma-site and range in the caps transform */
  gboolean drop_colorimetry;
} GstGray16FilterClass;

GType gst_gray16_filter_get_type (void);

/* Set the output formats and add the pad templates */
void gst_gray16_filter_class_set_formats (GstGray16FilterClass * klass,
    const gchar * const *src_formats, guint n_src_formats,
    gboolean drop_colorimetry);

G_END_DECLS

#endif
