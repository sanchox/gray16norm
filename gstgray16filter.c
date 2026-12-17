// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * GstGray16Filter: caps negotiation and output allocation of the elements.
 *
 * Memory:
 * - Input: system memory, or DMABuf memory in system-memory caps, or linear
 *   DMABufs in memory:DMABuf caps (format=DMA_DRM). The CPU maps the input;
 *   GstDmaBufAllocator synchronizes the CPU access (DMA_BUF_IOCTL_SYNC).
 * - Output: the buffers of the downstream pool, if downstream proposes one
 *   (for example kmssink, v4l2 elements, waylandsink). Else the allocator
 *   that downstream proposes. With the dma-heap property, DMABufs from a DMA
 *   heap when downstream proposes no pool (for example v4l2 elements with
 *   io-mode=dmabuf-import); this also enables memory:DMABuf output caps.
 * Only linear DMABufs (no DRM modifier) are negotiated: the CPU writes and
 * reads the pixels.
 */

#include "gstgray16filter.h"

#include <gst/allocators/allocators.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#if defined(__linux__) && defined(__has_include)
#if __has_include(<linux/dma-heap.h>)
#include <linux/dma-heap.h>
#include <sys/ioctl.h>
#define HAVE_DMA_HEAP 1
#endif
#endif

GST_DEBUG_CATEGORY_STATIC (gst_gray16_filter_debug);
#define GST_CAT_DEFAULT gst_gray16_filter_debug

enum {
  PROP_0,
  PROP_DMA_HEAP,
};

G_DEFINE_ABSTRACT_TYPE (GstGray16Filter, gst_gray16_filter,
    GST_TYPE_VIDEO_FILTER);

/* --- DMA heap allocator --- */

typedef struct {
  GstDmaBufAllocator parent;
  gint fd;
} Gray16HeapAllocator;

typedef struct {
  GstDmaBufAllocatorClass parent_class;
} Gray16HeapAllocatorClass;

GType gray16_heap_allocator_get_type (void);
G_DEFINE_TYPE (Gray16HeapAllocator, gray16_heap_allocator,
    GST_TYPE_DMABUF_ALLOCATOR);

static GstMemory *
gray16_heap_alloc (GstAllocator * allocator, gsize size,
    GstAllocationParams * params)
{
#ifdef HAVE_DMA_HEAP
  Gray16HeapAllocator *self = (Gray16HeapAllocator *) allocator;
  const gsize total = size + params->prefix + params->padding;
  struct dma_heap_allocation_data data;
  GstMemory *mem;

  memset (&data, 0, sizeof (data));
  data.len = total;
  data.fd_flags = O_RDWR | O_CLOEXEC;
  if (ioctl (self->fd, DMA_HEAP_IOCTL_ALLOC, &data) < 0) {
    GST_WARNING_OBJECT (allocator, "cannot allocate %" G_GSIZE_FORMAT
        " bytes: %s", total, g_strerror (errno));
    return NULL;
  }
  /* The DMA heap gives page-aligned buffers */
  mem = gst_fd_allocator_alloc (allocator, (gint) data.fd, total,
      GST_FD_MEMORY_FLAG_KEEP_MAPPED);
  if (mem != NULL)
    gst_memory_resize (mem, params->prefix, size);
  return mem;
#else
  return NULL;
#endif
}

static void
gray16_heap_allocator_finalize (GObject * object)
{
  Gray16HeapAllocator *self = (Gray16HeapAllocator *) object;

  if (self->fd >= 0)
    close (self->fd);
  G_OBJECT_CLASS (gray16_heap_allocator_parent_class)->finalize (object);
}

static void
gray16_heap_allocator_class_init (Gray16HeapAllocatorClass * klass)
{
  G_OBJECT_CLASS (klass)->finalize = gray16_heap_allocator_finalize;
  GST_ALLOCATOR_CLASS (klass)->alloc = gray16_heap_alloc;
}

static void
gray16_heap_allocator_init (Gray16HeapAllocator * self)
{
  self->fd = -1;
}

/* Allocator for the DMA heap device at path; NULL and error on failure */
static GstAllocator *
gray16_heap_allocator_new (const gchar * path, gchar ** error)
{
#ifdef HAVE_DMA_HEAP
  Gray16HeapAllocator *self;
  gint fd = open (path, O_RDWR | O_CLOEXEC);

  if (fd < 0) {
    *error = g_strdup (g_strerror (errno));
    return NULL;
  }
  self = g_object_new (gray16_heap_allocator_get_type (), NULL);
  gst_object_ref_sink (self);
  self->fd = fd;
  return GST_ALLOCATOR (self);
#else
  *error = g_strdup ("DMA heaps are not supported on this system");
  return NULL;
#endif
}

/* An allocator that can allocate new DMABufs */
static gboolean
allocates_dmabuf (GstAllocator * allocator)
{
  return allocator != NULL && GST_IS_DMABUF_ALLOCATOR (allocator)
      && GST_ALLOCATOR_GET_CLASS (allocator)->alloc != NULL;
}

/* --- caps --- */

/* Video info of caps; for linear DMA_DRM caps, the info of the equivalent
 * format. dma (if not NULL) tells if the caps are DMA_DRM caps. */
static gboolean
video_info_from_caps (GstVideoInfo * info, const GstCaps * caps,
    gboolean * dma)
{
  if (dma)
    *dma = FALSE;
  if (gst_video_is_dma_drm_caps (caps)) {
    GstVideoInfoDmaDrm drm;

    /* the CPU accesses the pixels: only linear buffers (modifier 0) */
    if (!gst_video_info_dma_drm_from_caps (&drm, caps)
        || drm.drm_modifier != 0
        || !gst_video_info_dma_drm_to_video_info (&drm, info))
      return FALSE;
    if (dma)
      *dma = TRUE;
    return TRUE;
  }
  return gst_video_info_from_caps (info, caps)
      && GST_VIDEO_INFO_FORMAT (info) != GST_VIDEO_FORMAT_DMA_DRM;
}

/* DRM format string of a linear buffer, or NULL if this GStreamer version
 * has no DRM fourcc for the format */
static gchar *
drm_format (const gchar * format)
{
  const guint32 fourcc =
      gst_video_dma_drm_fourcc_from_format (gst_video_format_from_string
      (format));

  return fourcc ? gst_video_dma_drm_fourcc_to_string (fourcc, 0) : NULL;
}

static void
append_string (GValue * list, const gchar * s)
{
  GValue v = G_VALUE_INIT;

  g_value_init (&v, G_TYPE_STRING);
  g_value_set_string (&v, s);
  gst_value_list_append_and_take_value (list, &v);
}

/* Template caps: the formats in system memory, and in DMABuf memory for the
 * formats that have a DRM fourcc */
static GstCaps *
template_caps (const gchar * const *formats, guint n)
{
  GstCaps *caps = gst_caps_new_empty ();
  GValue list = G_VALUE_INIT, drm_list = G_VALUE_INIT;
  GstStructure *s;

  gst_value_list_init (&list, n);
  gst_value_list_init (&drm_list, n);
  for (guint i = 0; i < n; i++) {
    gchar *drm = drm_format (formats[i]);

    append_string (&list, formats[i]);
    if (drm != NULL)
      append_string (&drm_list, drm);
    g_free (drm);
  }

  s = gst_structure_new_empty ("video/x-raw");
  if (n == 1)
    gst_structure_set (s, "format", G_TYPE_STRING, formats[0], NULL);
  else
    gst_structure_set_value (s, "format", &list);
  gst_caps_append_structure (caps, s);

  if (gst_value_list_get_size (&drm_list) > 0) {
    s = gst_structure_new ("video/x-raw", "format", G_TYPE_STRING, "DMA_DRM",
        NULL);
    if (gst_value_list_get_size (&drm_list) == 1)
      gst_structure_set_value (s, "drm-format",
          gst_value_list_get_value (&drm_list, 0));
    else
      gst_structure_set_value (s, "drm-format", &drm_list);
    gst_caps_append_structure_full (caps, s,
        gst_caps_features_new (GST_CAPS_FEATURE_MEMORY_DMABUF, NULL));
  }

  g_value_unset (&list);
  g_value_unset (&drm_list);
  return caps;
}

void
gst_gray16_filter_class_set_formats (GstGray16FilterClass * klass,
    const gchar * const *src_formats, guint n_src_formats,
    gboolean drop_colorimetry)
{
  static const gchar *const sink_formats[] = { "GRAY16_LE" };
  GstElementClass *element_class = GST_ELEMENT_CLASS (klass);
  GstCaps *caps;

  klass->src_formats = src_formats;
  klass->n_src_formats = n_src_formats;
  klass->drop_colorimetry = drop_colorimetry;

  caps = template_caps (sink_formats, 1);
  gst_element_class_add_pad_template (element_class,
      gst_pad_template_new ("sink", GST_PAD_SINK, GST_PAD_ALWAYS, caps));
  gst_caps_unref (caps);

  caps = template_caps (src_formats, n_src_formats);
  gst_element_class_add_pad_template (element_class,
      gst_pad_template_new ("src", GST_PAD_SRC, GST_PAD_ALWAYS, caps));
  gst_caps_unref (caps);
}

/* Copy of s with another format; drm (if not NULL) gives DMA_DRM caps */
static GstStructure *
map_structure (const GstStructure * s, const gchar * format,
    const gchar * drm, gboolean drop_colorimetry)
{
  GstStructure *out = gst_structure_copy (s);

  gst_structure_remove_field (out, "drm-format");
  if (drm != NULL)
    gst_structure_set (out, "format", G_TYPE_STRING, "DMA_DRM",
        "drm-format", G_TYPE_STRING, drm, NULL);
  else
    gst_structure_set (out, "format", G_TYPE_STRING, format, NULL);
  if (drop_colorimetry) {
    gst_structure_remove_field (out, "colorimetry");
    gst_structure_remove_field (out, "chroma-site");
    gst_structure_remove_field (out, "range");
  }
  return out;
}

static GstCaps *
gst_gray16_filter_transform_caps (GstBaseTransform * trans,
    GstPadDirection direction, GstCaps * caps, GstCaps * filter)
{
  static const gchar *const gray16[] = { "GRAY16_LE" };
  GstGray16Filter *self = GST_GRAY16_FILTER (trans);
  GstGray16FilterClass *klass = GST_GRAY16_FILTER_GET_CLASS (self);
  const gchar *const *formats =
      direction == GST_PAD_SINK ? klass->src_formats : gray16;
  const guint n_formats = direction == GST_PAD_SINK ? klass->n_src_formats : 1;
  GstCaps *result;

  if (gst_caps_is_any (caps)) {
    result = gst_pad_get_pad_template_caps (direction == GST_PAD_SINK ?
        GST_BASE_TRANSFORM_SRC_PAD (trans) :
        GST_BASE_TRANSFORM_SINK_PAD (trans));
  } else {
    const guint n = gst_caps_get_size (caps);
    gboolean dma;

    /* DMABuf input needs nothing; DMABuf output needs a DMA heap */
    GST_OBJECT_LOCK (self);
    dma = direction == GST_PAD_SRC || self->dma_heap != NULL;
    GST_OBJECT_UNLOCK (self);

    result = gst_caps_new_empty ();
    for (guint i = 0; i < n; i++)
      for (guint k = 0; k < n_formats; k++)
        gst_caps_append_structure (result,
            map_structure (gst_caps_get_structure (caps, i), formats[k], NULL,
                klass->drop_colorimetry));
    for (guint k = 0; dma && k < n_formats; k++) {
      gchar *drm = drm_format (formats[k]);

      for (guint i = 0; drm != NULL && i < n; i++)
        gst_caps_append_structure_full (result,
            map_structure (gst_caps_get_structure (caps, i), NULL, drm,
                klass->drop_colorimetry),
            gst_caps_features_new (GST_CAPS_FEATURE_MEMORY_DMABUF, NULL));
      g_free (drm);
    }
  }

  if (filter != NULL) {
    GstCaps *intersection = gst_caps_intersect_full (result, filter,
        GST_CAPS_INTERSECT_FIRST);

    gst_caps_unref (result);
    result = intersection;
  }
  return result;
}

/* GstVideoFilter::set_caps with the video info of DMA_DRM caps */
static gboolean
gst_gray16_filter_set_caps (GstBaseTransform * trans, GstCaps * incaps,
    GstCaps * outcaps)
{
  GstVideoFilter *filter = GST_VIDEO_FILTER (trans);
  GstVideoFilterClass *fclass = GST_VIDEO_FILTER_GET_CLASS (filter);
  GstVideoInfo in_info, out_info;
  gboolean res;

  res = video_info_from_caps (&in_info, incaps, NULL)
      && video_info_from_caps (&out_info, outcaps, NULL);
  if (!res)
    GST_ERROR_OBJECT (trans, "invalid caps %" GST_PTR_FORMAT " -> %"
        GST_PTR_FORMAT, incaps, outcaps);
  if (res && fclass->set_info != NULL)
    res = fclass->set_info (filter, incaps, &in_info, outcaps, &out_info);
  if (res) {
    filter->in_info = in_info;
    filter->out_info = out_info;
  }
  filter->negotiated = res;
  return res;
}

static gboolean
gst_gray16_filter_get_unit_size (GstBaseTransform * trans, GstCaps * caps,
    gsize * size)
{
  GstVideoInfo info;

  if (!video_info_from_caps (&info, caps, NULL))
    return FALSE;
  *size = GST_VIDEO_INFO_SIZE (&info);
  return TRUE;
}

static gboolean
gst_gray16_filter_transform_size (GstBaseTransform * trans,
    GstPadDirection direction, GstCaps * caps, gsize size,
    GstCaps * othercaps, gsize * othersize)
{
  return gst_gray16_filter_get_unit_size (trans, othercaps, othersize);
}

/* --- allocation --- */

static gboolean
gst_gray16_filter_propose_allocation (GstBaseTransform * trans,
    GstQuery * decide_query, GstQuery * query)
{
  GstCaps *caps = NULL;

  gst_query_parse_allocation (query, &caps, NULL);
  if (caps == NULL || !gst_video_is_dma_drm_caps (caps)) {
    /* system memory: a video buffer pool for upstream */
    if (!GST_BASE_TRANSFORM_CLASS (gst_gray16_filter_parent_class)->
        propose_allocation (trans, decide_query, query))
      return FALSE;
  }
  /* DMA_DRM caps: upstream allocates the DMABufs, so no pool */
  if (!gst_query_find_allocation_meta (query, GST_VIDEO_META_API_TYPE, NULL))
    gst_query_add_allocation_meta (query, GST_VIDEO_META_API_TYPE, NULL);
  return TRUE;
}

/* Configure a pool; accept the changes of a pool that changes the config
 * (the v4l2 pool does this) if they keep caps, size and buffer counts */
static gboolean
configure_pool (GstBufferPool * pool, GstCaps * caps, guint size, guint min,
    guint max, GstAllocator * allocator, const GstAllocationParams * params)
{
  GstStructure *config = gst_buffer_pool_get_config (pool);

  gst_buffer_pool_config_set_params (config, caps, size, min, max);
  gst_buffer_pool_config_set_allocator (config, allocator, params);
  gst_buffer_pool_config_add_option (config, GST_BUFFER_POOL_OPTION_VIDEO_META);
  if (gst_buffer_pool_set_config (pool, config))
    return TRUE;

  config = gst_buffer_pool_get_config (pool);
  if (!gst_buffer_pool_config_validate_params (config, caps, size, min, max)) {
    gst_structure_free (config);
    return FALSE;
  }
  return gst_buffer_pool_set_config (pool, config);
}

static gboolean
gst_gray16_filter_decide_allocation (GstBaseTransform * trans,
    GstQuery * query)
{
  GstGray16Filter *self = GST_GRAY16_FILTER (trans);
  GstCaps *outcaps = NULL, *own_caps = NULL;
  GstVideoInfo info;
  GstBufferPool *pool = NULL;
  GstAllocator *allocator = NULL;
  GstAllocationParams params;
  guint size, min = 0, max = 0;
  gboolean dma = FALSE, have_pool, have_param, ok = FALSE;
  gchar *heap;

  gst_query_parse_allocation (query, &outcaps, NULL);
  if (outcaps == NULL || !video_info_from_caps (&info, outcaps, &dma))
    return FALSE;
  size = (guint) GST_VIDEO_INFO_SIZE (&info);

  /* As the GstBaseTransform default: the output is new memory, so no meta
   * of the downstream list applies to it */
  while (gst_query_get_n_allocation_metas (query) > 0)
    gst_query_remove_nth_allocation_meta (query, 0);

  have_param = gst_query_get_n_allocation_params (query) > 0;
  if (have_param)
    gst_query_parse_nth_allocation_param (query, 0, &allocator, &params);
  else
    gst_allocation_params_init (&params);

  have_pool = gst_query_get_n_allocation_pools (query) > 0;
  if (have_pool) {
    guint pool_size;

    gst_query_parse_nth_allocation_pool (query, 0, &pool, &pool_size, &min,
        &max);
    size = MAX (size, pool_size);
  }

  GST_OBJECT_LOCK (self);
  heap = g_strdup (self->dma_heap);
  GST_OBJECT_UNLOCK (self);

  if (pool != NULL) {
    /* Write into the downstream buffers. Keep the allocator of the pool if
     * downstream proposes no allocator. */
    if (allocator == NULL) {
      GstStructure *config = gst_buffer_pool_get_config (pool);

      gst_buffer_pool_config_get_allocator (config, &allocator, &params);
      if (allocator != NULL)
        gst_object_ref (allocator);
      gst_structure_free (config);
    }
    if (configure_pool (pool, outcaps, size, min, max, allocator, &params)) {
      GST_INFO_OBJECT (self, "output: downstream pool %" GST_PTR_FORMAT, pool);
      ok = TRUE;
    } else {
      GST_INFO_OBJECT (self, "downstream pool refuses the config");
      gst_clear_object (&pool);
    }
  }

  if (pool == NULL) {
    if ((dma || heap != NULL) && !allocates_dmabuf (allocator)) {
      gchar *error = NULL;

      gst_clear_object (&allocator);
      gst_allocation_params_init (&params);
      if (heap == NULL)
        error = g_strdup ("the dma-heap property is not set");
      else
        allocator = gray16_heap_allocator_new (heap, &error);
      if (allocator == NULL) {
        GST_ELEMENT_ERROR (self, RESOURCE, OPEN_READ_WRITE,
            ("Cannot allocate DMABuf output buffers"),
            ("DMA heap %s: %s", GST_STR_NULL (heap), error));
        g_free (error);
        goto done;
      }
    }
    /* the pool gets the caps of the memory layout */
    own_caps = gst_video_info_to_caps (&info);
    pool = gst_video_buffer_pool_new ();
    ok = configure_pool (pool, own_caps, size, min, max, allocator, &params);
    GST_INFO_OBJECT (self, "output: own pool, %s memory",
        allocates_dmabuf (allocator) ? "DMABuf" : "system");
  }

  if (ok) {
    if (have_pool)
      gst_query_set_nth_allocation_pool (query, 0, pool, size, min, max);
    else
      gst_query_add_allocation_pool (query, pool, size, min, max);
    if (have_param)
      gst_query_set_nth_allocation_param (query, 0, allocator, &params);
    else
      gst_query_add_allocation_param (query, allocator, &params);
  }

done:
  gst_clear_object (&pool);
  gst_clear_object (&allocator);
  if (own_caps != NULL)
    gst_caps_unref (own_caps);
  g_free (heap);
  return ok;
}

/* --- properties --- */

static void
gst_gray16_filter_set_property (GObject * object, guint prop_id,
    const GValue * value, GParamSpec * pspec)
{
  GstGray16Filter *self = GST_GRAY16_FILTER (object);

  switch (prop_id) {
    case PROP_DMA_HEAP:{
      const gchar *s = g_value_get_string (value);

      GST_OBJECT_LOCK (self);
      g_free (self->dma_heap);
      self->dma_heap = (s != NULL && *s != '\0') ? g_strdup (s) : NULL;
      GST_OBJECT_UNLOCK (self);
      /* new caps and a new allocation apply the change */
      gst_base_transform_reconfigure_src (GST_BASE_TRANSFORM (self));
      break;
    }
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
      break;
  }
}

static void
gst_gray16_filter_get_property (GObject * object, guint prop_id,
    GValue * value, GParamSpec * pspec)
{
  GstGray16Filter *self = GST_GRAY16_FILTER (object);

  switch (prop_id) {
    case PROP_DMA_HEAP:
      GST_OBJECT_LOCK (self);
      g_value_set_string (value, self->dma_heap);
      GST_OBJECT_UNLOCK (self);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
      break;
  }
}

static void
gst_gray16_filter_finalize (GObject * object)
{
  GstGray16Filter *self = GST_GRAY16_FILTER (object);

  g_free (self->dma_heap);
  G_OBJECT_CLASS (gst_gray16_filter_parent_class)->finalize (object);
}

static void
gst_gray16_filter_class_init (GstGray16FilterClass * klass)
{
  GObjectClass *gobject_class = G_OBJECT_CLASS (klass);
  GstBaseTransformClass *bt_class = GST_BASE_TRANSFORM_CLASS (klass);

  gobject_class->set_property = gst_gray16_filter_set_property;
  gobject_class->get_property = gst_gray16_filter_get_property;
  gobject_class->finalize = gst_gray16_filter_finalize;

  g_object_class_install_property (gobject_class, PROP_DMA_HEAP,
      g_param_spec_string ("dma-heap", "DMA heap",
          "DMA heap device for DMABuf output, for example "
          "/dev/dma_heap/system or /dev/dma_heap/linux,cma. When set, the "
          "element offers memory:DMABuf output caps and allocates DMABufs "
          "from the heap if downstream proposes no buffer pool. "
          "Empty: system memory", NULL,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

  bt_class->transform_caps = gst_gray16_filter_transform_caps;
  bt_class->set_caps = gst_gray16_filter_set_caps;
  bt_class->get_unit_size = gst_gray16_filter_get_unit_size;
  bt_class->transform_size = gst_gray16_filter_transform_size;
  bt_class->propose_allocation = gst_gray16_filter_propose_allocation;
  bt_class->decide_allocation = gst_gray16_filter_decide_allocation;

  GST_DEBUG_CATEGORY_INIT (gst_gray16_filter_debug, "gray16filter", 0,
      "GRAY16 elements: caps and allocation");
}

static void
gst_gray16_filter_init (GstGray16Filter * self)
{
  self->dma_heap = NULL;
}
