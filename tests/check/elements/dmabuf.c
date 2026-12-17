// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * DMABuf tests of all elements.
 *
 * Fake DMABufs: memfd files in GstDmaBufAllocator memory. GStreamer handles
 * them as DMABufs (the CPU access is mmap), so these tests run everywhere.
 *
 * Real DMABufs: pipelines with the kernel modules vivid (camera), vicodec
 * (V4L2 encoder, v4l2fwhtenc) and vkms (display, kmssink). Frame copies
 * show in the GST_PERFORMANCE log: "slow copy" from V4L2 buffer pools,
 * "frame copy" from kmssink. These tests are skipped when the devices are
 * missing; GRAY16_REQUIRE_DMABUF=1 makes this a failure.
 */

#define _GNU_SOURCE
#include "common.h"

#include <gst/allocators/allocators.h>
#include <glob.h>
#include <sys/mman.h>
#include <unistd.h>

#define W 33
#define H 7
#define STRIDE 80

/* --- fake DMABuf allocator --- */

typedef struct {
  GstDmaBufAllocator parent;
} FakeDmaAllocator;

typedef struct {
  GstDmaBufAllocatorClass parent_class;
} FakeDmaAllocatorClass;

GType fake_dma_allocator_get_type (void);
G_DEFINE_TYPE (FakeDmaAllocator, fake_dma_allocator,
    GST_TYPE_DMABUF_ALLOCATOR);

static GstMemory *
fake_dma_alloc (GstAllocator * allocator, gsize size,
    GstAllocationParams * params)
{
  const gsize total = size + params->prefix + params->padding;
  gint fd = memfd_create ("fake-dmabuf", MFD_CLOEXEC);
  GstMemory *mem;

  fail_unless (fd >= 0);
  fail_unless (ftruncate (fd, (off_t) total) == 0);
  mem = gst_fd_allocator_alloc (allocator, fd, total, GST_FD_MEMORY_FLAG_NONE);
  gst_memory_resize (mem, params->prefix, size);
  return mem;
}

static void
fake_dma_allocator_class_init (FakeDmaAllocatorClass * klass)
{
  GST_ALLOCATOR_CLASS (klass)->alloc = fake_dma_alloc;
}

static void
fake_dma_allocator_init (FakeDmaAllocator * self)
{
}

static GstAllocator *
fake_dma_allocator_new (void)
{
  GstAllocator *a = g_object_new (fake_dma_allocator_get_type (), NULL);
  gst_object_ref_sink (a);
  return a;
}

/* --- a pool that changes the config, as the v4l2 pool does --- */

typedef struct {
  GstVideoBufferPool parent;
} ChangingPool;

typedef struct {
  GstVideoBufferPoolClass parent_class;
} ChangingPoolClass;

GType changing_pool_get_type (void);
G_DEFINE_TYPE (ChangingPool, changing_pool, GST_TYPE_VIDEO_BUFFER_POOL);

static gboolean
changing_pool_set_config (GstBufferPool * pool, GstStructure * config)
{
  GstCaps *caps;
  guint size, min, max;
  gboolean changed = FALSE;

  fail_unless (gst_buffer_pool_config_get_params (config, &caps, &size, &min,
          &max));
  if (min < 4) {
    min = 4;
    changed = TRUE;
  }
  gst_buffer_pool_config_set_params (config, caps, size, min, max);
  return GST_BUFFER_POOL_CLASS (changing_pool_parent_class)->set_config (pool,
      config) && !changed;
}

static void
changing_pool_class_init (ChangingPoolClass * klass)
{
  GST_BUFFER_POOL_CLASS (klass)->set_config = changing_pool_set_config;
}

static void
changing_pool_init (ChangingPool * self)
{
}

/* --- helpers --- */

typedef struct {
  const gchar *factory;
  const gchar *format;
} Case;

static const Case cases[] = {
  {"gray16norm", "GRAY8"},
  {"gray16norm", "RGBx"},
  {"gray16norm", "BGR"},
  {"gray16color", "BGRA"},
  {"gray16color", "RGB16"},
  {"gray16window", "GRAY8"},
};

static gboolean
require_devices (void)
{
  return g_strcmp0 (g_getenv ("GRAY16_REQUIRE_DMABUF"), "1") == 0;
}

static void
skip_or_fail (const gchar * what)
{
  fail_if (require_devices (), "%s", what);
  g_print ("SKIP: %s\n", what);
}

static guint16 *
test_frame (void)
{
  GRand *rand = g_rand_new_with_seed (7);
  guint16 *px = random_frame (rand, W, H, 1000, 60000);
  g_rand_free (rand);
  return px;
}

/* Copy timestamps, flags and the video meta. gst_buffer_copy_into does not
 * copy the video meta without the memory (the meta has the memory tag). */
static void
copy_metadata (GstBuffer * dst, GstBuffer * src)
{
  GstVideoMeta *m = gst_buffer_get_video_meta (src);

  fail_unless (gst_buffer_copy_into (dst, src, GST_BUFFER_COPY_FLAGS |
          GST_BUFFER_COPY_TIMESTAMPS, 0, -1));
  if (m != NULL)
    gst_buffer_add_video_meta_full (dst, m->flags, m->format, m->width,
        m->height, m->n_planes, m->offset, m->stride);
}

/* Copy of a buffer in fake DMABuf memory, with the same metadata */
static GstBuffer *
to_fake_dmabuf (GstBuffer * src)
{
  GstAllocator *a = fake_dma_allocator_new ();
  GstBuffer *dst = gst_buffer_new_allocate (a, gst_buffer_get_size (src),
      NULL);
  GstMapInfo sm, dm;

  fail_unless (gst_buffer_map (src, &sm, GST_MAP_READ));
  fail_unless (gst_buffer_map (dst, &dm, GST_MAP_WRITE));
  memcpy (dm.data, sm.data, sm.size);
  gst_buffer_unmap (dst, &dm);
  gst_buffer_unmap (src, &sm);
  copy_metadata (dst, src);
  fail_unless (gst_is_dmabuf_memory (gst_buffer_peek_memory (dst, 0)));
  gst_object_unref (a);
  gst_buffer_unref (src);
  return dst;
}

/* Copy of a buffer in system memory, with the same metadata */
static GstBuffer *
to_system_memory (GstBuffer * src)
{
  GstBuffer *dst = gst_buffer_new_allocate (NULL, gst_buffer_get_size (src),
      NULL);
  GstMapInfo sm;

  fail_unless (gst_buffer_map (src, &sm, GST_MAP_READ));
  gst_buffer_fill (dst, 0, sm.data, sm.size);
  gst_buffer_unmap (src, &sm);
  copy_metadata (dst, src);
  return dst;
}

/* MD5 of the visible bytes of a frame */
static gchar *
frame_md5 (GstBuffer * buf, const gchar * format, gint width, gint height)
{
  GstVideoInfo info;
  GstVideoFrame frame;
  GChecksum *ck = g_checksum_new (G_CHECKSUM_MD5);
  gchar *md5;

  gst_video_info_set_format (&info, gst_video_format_from_string (format),
      width, height);
  fail_unless (gst_video_frame_map (&frame, &info, buf, GST_MAP_READ));
  for (gint y = 0; y < height; y++)
    g_checksum_update (ck, frame_row (&frame, y),
        (gssize) width * GST_VIDEO_FRAME_COMP_PSTRIDE (&frame, 0));
  md5 = g_strdup (g_checksum_get_string (ck));
  gst_video_frame_unmap (&frame);
  g_checksum_free (ck);
  return md5;
}

static GstHarness *
harness_caps (const gchar * launch, const gchar * in_caps,
    const gchar * out_caps)
{
  GstHarness *h = gst_harness_new_parse (launch);
  gst_harness_set_src_caps_str (h, in_caps);
  gst_harness_set_sink_caps_str (h, out_caps);
  return h;
}

static gchar *
sysmem_caps (const gchar * format, gint width, gint height)
{
  return g_strdup_printf ("video/x-raw,format=%s,width=%d,height=%d,"
      "framerate=30/1", format, width, height);
}

/* The DRM format has 4 characters, with spaces (for example "R8  "):
 * quote it in a caps string */
static gchar *
dma_caps (const gchar * drm, gint width, gint height)
{
  return g_strdup_printf ("video/x-raw(memory:DMABuf),format=DMA_DRM,"
      "drm-format=(string)\"%s\",width=%d,height=%d,framerate=30/1", drm,
      width, height);
}

/* DRM format of a linear buffer; NULL if GStreamer has no DRM fourcc */
static gchar *
drm_format (const gchar * format)
{
#if GST_CHECK_VERSION (1, 24, 0)
  guint32 fourcc = gst_video_dma_drm_fourcc_from_format
      (gst_video_format_from_string (format));
  return fourcc ? gst_video_dma_drm_fourcc_to_string (fourcc, 0) : NULL;
#else
  return NULL;
#endif
}

/* Output of the case for the test frame, in system memory */
static gchar *
reference_md5 (const Case * c, GstBuffer * in)
{
  gchar *out_caps = sysmem_caps (c->format, W, H);
  gchar *in_caps = sysmem_caps ("GRAY16_LE", W, H);
  GstHarness *h = harness_caps (c->factory, in_caps, out_caps);
  GstBuffer *out = gst_harness_push_and_pull (h, to_system_memory (in));
  gchar *md5;

  fail_unless (out != NULL);
  md5 = frame_md5 (out, c->format, W, H);
  gst_buffer_unref (out);
  gst_harness_teardown (h);
  g_free (in_caps);
  g_free (out_caps);
  return md5;
}

static GstBuffer *
input_buffer (void)
{
  guint16 *px = test_frame ();
  GstBuffer *buf = gray16_buffer_new (px, W, H, STRIDE);
  g_free (px);
  return buf;
}

/* --- downstream pools --- */

typedef enum {
  POOL_WITH_DMABUF_ALLOCATOR,
  POOL_CHANGES_CONFIG,
  /* As the NXP VPU encoders and the Rockchip MPP encoders: the pool has the
   * alignment, the query has the same allocator with no params. With row
   * padding (GstVideoAlignment), or with the address alignment only. */
  POOL_HARDWARE_ROWS,
  POOL_HARDWARE_ADDRESS,
} PoolKind;

/* Address alignment and row padding of the hardware pools */
#define HW_ALIGN 4095
#define HW_ROW_ALIGN 64

static void
hardware_alignment (const GstVideoInfo * info, GstVideoAlignment * align)
{
  gst_video_alignment_reset (align);
  align->padding_right = GST_ROUND_UP_N (GST_VIDEO_INFO_WIDTH (info),
      HW_ROW_ALIGN) - GST_VIDEO_INFO_WIDTH (info);
  align->padding_bottom = 2;
}

static GstBufferPool *proposed_pool;

static GstPadProbeReturn
propose_pool (GstPad * pad, GstPadProbeInfo * info, gpointer data)
{
  GstQuery *query = GST_PAD_PROBE_INFO_QUERY (info);
  GstCaps *caps;
  GstVideoInfo vinfo;

  if (GST_QUERY_TYPE (query) != GST_QUERY_ALLOCATION)
    return GST_PAD_PROBE_OK;
  gst_query_parse_allocation (query, &caps, NULL);
  fail_unless (gst_video_info_from_caps (&vinfo, caps));
  fail_unless (proposed_pool == NULL);
  if (GPOINTER_TO_INT (data) == POOL_WITH_DMABUF_ALLOCATOR) {
    GstAllocator *a = fake_dma_allocator_new ();
    GstStructure *config;

    proposed_pool = gst_video_buffer_pool_new ();
    config = gst_buffer_pool_get_config (proposed_pool);
    gst_buffer_pool_config_set_params (config, caps, vinfo.size, 2, 0);
    gst_buffer_pool_config_set_allocator (config, a, NULL);
    fail_unless (gst_buffer_pool_set_config (proposed_pool, config));
    gst_object_unref (a);
  } else if (GPOINTER_TO_INT (data) == POOL_HARDWARE_ROWS
      || GPOINTER_TO_INT (data) == POOL_HARDWARE_ADDRESS) {
    GstAllocator *hw = fake_dma_allocator_new ();
    GstAllocationParams params;
    GstVideoAlignment align;
    GstStructure *config;
    guint size;

    gst_allocation_params_init (&params);
    params.align = HW_ALIGN;
    hardware_alignment (&vinfo, &align);
    proposed_pool = gst_video_buffer_pool_new ();
    config = gst_buffer_pool_get_config (proposed_pool);
    gst_buffer_pool_config_set_params (config, caps, vinfo.size, 3, 0);
    gst_buffer_pool_config_set_allocator (config, hw, &params);
    gst_buffer_pool_config_add_option (config,
        GST_BUFFER_POOL_OPTION_VIDEO_META);
    if (GPOINTER_TO_INT (data) == POOL_HARDWARE_ROWS) {
      gst_buffer_pool_config_add_option (config,
          GST_BUFFER_POOL_OPTION_VIDEO_ALIGNMENT);
      gst_buffer_pool_config_set_video_alignment (config, &align);
    }
    fail_unless (gst_buffer_pool_set_config (proposed_pool, config));
    config = gst_buffer_pool_get_config (proposed_pool);
    fail_unless (gst_buffer_pool_config_get_params (config, NULL, &size, NULL,
            NULL));
    gst_structure_free (config);
    gst_query_add_allocation_pool (query, proposed_pool, size, 3, 0);
    /* the hardware allocator is the only one */
    while (gst_query_get_n_allocation_params (query) > 0)
      gst_query_remove_nth_allocation_param (query, 0);
    gst_query_add_allocation_param (query, hw, NULL);
    gst_object_unref (hw);
    return GST_PAD_PROBE_OK;
  } else {
    proposed_pool = g_object_new (changing_pool_get_type (), NULL);
    gst_object_ref_sink (proposed_pool);
  }
  gst_query_add_allocation_pool (query, proposed_pool, vinfo.size, 2, 0);
  return GST_PAD_PROBE_OK;
}

static void
add_pool_probe (GstHarness * h, const gchar * factory, PoolKind kind)
{
  GstElement *e = gst_harness_find_element (h, factory);
  GstPad *src = gst_element_get_static_pad (e, "src");

  gst_pad_add_probe (src, GST_PAD_PROBE_TYPE_QUERY_DOWNSTREAM |
      GST_PAD_PROBE_TYPE_PULL, propose_pool, GINT_TO_POINTER (kind), NULL);
  gst_object_unref (src);
  gst_object_unref (e);
}

/* --- tests with fake DMABufs --- */

/* DMABuf input memory in system-memory caps (for example v4l2src with
 * io-mode=dmabuf): the element maps it and gives the same output */
GST_START_TEST (test_dmabuf_input)
{
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++) {
    const Case *c = &cases[i];
    gchar *in_caps = sysmem_caps ("GRAY16_LE", W, H);
    gchar *out_caps = sysmem_caps (c->format, W, H);
    GstBuffer *in = input_buffer ();
    gchar *want = reference_md5 (c, in);
    GstHarness *h = harness_caps (c->factory, in_caps, out_caps);
    GstBuffer *out = gst_harness_push_and_pull (h, to_fake_dmabuf (in));
    gchar *got = frame_md5 (out, c->format, W, H);

    fail_unless_equals_string (got, want);
    g_free (got);
    g_free (want);
    gst_buffer_unref (out);
    gst_harness_teardown (h);
    g_free (in_caps);
    g_free (out_caps);
  }
}

GST_END_TEST;

/* Downstream proposes an allocator and no pool: the output is in its
 * memory */
GST_START_TEST (test_downstream_allocator)
{
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++) {
    const Case *c = &cases[i];
    gchar *in_caps = sysmem_caps ("GRAY16_LE", W, H);
    gchar *out_caps = sysmem_caps (c->format, W, H);
    GstBuffer *in = input_buffer ();
    gchar *want = reference_md5 (c, in);
    GstHarness *h = harness_caps (c->factory, in_caps, out_caps);
    GstAllocator *a = fake_dma_allocator_new ();
    GstBuffer *out;
    gchar *got;

    gst_harness_set_propose_allocator (h, a, NULL);
    out = gst_harness_push_and_pull (h, in);
    fail_unless (gst_is_dmabuf_memory (gst_buffer_peek_memory (out, 0)),
        "%s %s: output not in the proposed memory", c->factory, c->format);
    got = frame_md5 (out, c->format, W, H);
    fail_unless_equals_string (got, want);
    g_free (got);
    g_free (want);
    gst_buffer_unref (out);
    gst_harness_teardown (h);
    g_free (in_caps);
    g_free (out_caps);
  }
}

GST_END_TEST;

/* Downstream proposes a pool with a DMABuf allocator in its config and no
 * allocator in the query: the output comes from the pool, in its memory */
GST_START_TEST (test_downstream_pool)
{
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++) {
    const Case *c = &cases[i];
    gchar *in_caps = sysmem_caps ("GRAY16_LE", W, H);
    gchar *out_caps = sysmem_caps (c->format, W, H);
    GstBuffer *in = input_buffer ();
    gchar *want = reference_md5 (c, in);
    GstHarness *h = harness_caps (c->factory, in_caps, out_caps);
    GstBuffer *out;
    gchar *got;

    add_pool_probe (h, c->factory, POOL_WITH_DMABUF_ALLOCATOR);
    out = gst_harness_push_and_pull (h, in);
    fail_unless (out->pool == proposed_pool, "%s %s: not from the pool",
        c->factory, c->format);
    fail_unless (gst_is_dmabuf_memory (gst_buffer_peek_memory (out, 0)),
        "%s %s: output not in the pool memory", c->factory, c->format);
    got = frame_md5 (out, c->format, W, H);
    fail_unless_equals_string (got, want);
    g_free (got);
    g_free (want);
    gst_buffer_unref (out);
    gst_harness_teardown (h);
    gst_object_unref (proposed_pool);
    proposed_pool = NULL;
    g_free (in_caps);
    g_free (out_caps);
  }
}

GST_END_TEST;

/* The downstream pool changes the config and returns FALSE from
 * set_config: the element accepts the change and uses the pool */
GST_START_TEST (test_downstream_pool_changes_config)
{
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++) {
    const Case *c = &cases[i];
    gchar *in_caps = sysmem_caps ("GRAY16_LE", W, H);
    gchar *out_caps = sysmem_caps (c->format, W, H);
    GstBuffer *in = input_buffer ();
    gchar *want = reference_md5 (c, in);
    GstHarness *h = harness_caps (c->factory, in_caps, out_caps);
    GstBuffer *out;
    gchar *got;

    add_pool_probe (h, c->factory, POOL_CHANGES_CONFIG);
    out = gst_harness_push_and_pull (h, in);
    fail_unless (out != NULL);
    fail_unless (out->pool == proposed_pool, "%s %s: not from the pool",
        c->factory, c->format);
    got = frame_md5 (out, c->format, W, H);
    fail_unless_equals_string (got, want);
    g_free (got);
    g_free (want);
    gst_buffer_unref (out);
    gst_harness_teardown (h);
    gst_object_unref (proposed_pool);
    proposed_pool = NULL;
    g_free (in_caps);
    g_free (out_caps);
  }
}

GST_END_TEST;

/* A hardware pool (NXP VPU, Rockchip MPP): the output comes from the pool,
 * with its row padding, and the pool keeps its address alignment */
GST_START_TEST (test_downstream_hardware_pool)
{
  for (guint n = 0; n < 2 * G_N_ELEMENTS (cases); n++) {
    const Case *c = &cases[n / 2];
    const PoolKind kind = n % 2 ? POOL_HARDWARE_ADDRESS : POOL_HARDWARE_ROWS;
    gchar *in_caps = sysmem_caps ("GRAY16_LE", W, H);
    gchar *out_caps = sysmem_caps (c->format, W, H);
    GstBuffer *in = input_buffer ();
    gchar *want = reference_md5 (c, in);
    GstHarness *h = harness_caps (c->factory, in_caps, out_caps);
    GstVideoInfo info;
    GstVideoAlignment align;
    GstVideoMeta *meta;
    GstBuffer *out;
    GstStructure *config;
    GstAllocationParams params;
    gchar *got;

    add_pool_probe (h, c->factory, kind);
    out = gst_harness_push_and_pull (h, in);
    fail_unless (out->pool == proposed_pool, "%s %s: not from the pool",
        c->factory, c->format);
    gst_video_info_set_format (&info, gst_video_format_from_string
        (c->format), W, H);
    if (kind == POOL_HARDWARE_ROWS) {
      hardware_alignment (&info, &align);
      /* GstVideoBufferPool aligns the rows to the allocation alignment */
      for (guint k = 0; k < GST_VIDEO_MAX_PLANES; k++)
        align.stride_align[k] = HW_ALIGN;
      gst_video_info_align (&info, &align);
    }
    meta = gst_buffer_get_video_meta (out);
    fail_unless (meta != NULL);
    fail_unless_equals_int (meta->stride[0], GST_VIDEO_INFO_PLANE_STRIDE
        (&info, 0));
    config = gst_buffer_pool_get_config (proposed_pool);
    fail_unless (gst_buffer_pool_config_get_allocator (config, NULL,
            &params));
    fail_unless_equals_uint64 (params.align, HW_ALIGN);
    gst_structure_free (config);
    got = frame_md5 (out, c->format, W, H);
    fail_unless_equals_string (got, want);
    g_free (got);
    g_free (want);
    gst_buffer_unref (out);
    gst_harness_teardown (h);
    gst_object_unref (proposed_pool);
    proposed_pool = NULL;
    g_free (in_caps);
    g_free (out_caps);
  }
}

GST_END_TEST;

/* No downstream pool: 64-byte aligned frames */
GST_START_TEST (test_own_pool_alignment)
{
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++) {
    const Case *c = &cases[i];
    gchar *in_caps = sysmem_caps ("GRAY16_LE", W, H);
    gchar *out_caps = sysmem_caps (c->format, W, H);
    GstHarness *h = harness_caps (c->factory, in_caps, out_caps);

    for (gint k = 0; k < 4; k++) {
      GstBuffer *out = gst_harness_push_and_pull (h, input_buffer ());
      GstMapInfo map;

      fail_unless (gst_buffer_map (out, &map, GST_MAP_READ));
      fail_unless ((((guintptr) map.data) & 63) == 0, "%s %s: address %p",
          c->factory, c->format, map.data);
      gst_buffer_unmap (out, &map);
      gst_buffer_unref (out);
    }
    gst_harness_teardown (h);
    g_free (in_caps);
    g_free (out_caps);
  }
}

GST_END_TEST;

/* memory:DMABuf caps with format=GRAY16_LE: the form before GStreamer 1.24
 * and of vendor elements */
GST_START_TEST (test_legacy_dmabuf_input)
{
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++) {
    const Case *c = &cases[i];
    gchar *in_caps = g_strdup_printf ("video/x-raw(memory:DMABuf),"
        "format=GRAY16_LE,width=%d,height=%d,framerate=30/1", W, H);
    gchar *out_caps = sysmem_caps (c->format, W, H);
    GstBuffer *in = input_buffer ();
    gchar *want = reference_md5 (c, in);
    GstHarness *h = harness_caps (c->factory, in_caps, out_caps);
    GstBuffer *out = gst_harness_push_and_pull (h, to_fake_dmabuf (in));
    GstCaps *caps = gst_caps_from_string (in_caps);
    GstQuery *query = gst_query_new_allocation (caps, TRUE);
    gchar *got;

    fail_unless (out != NULL);
    got = frame_md5 (out, c->format, W, H);
    fail_unless_equals_string (got, want);

    /* upstream allocates the DMABufs: no pool, the video meta */
    fail_unless (gst_pad_peer_query (h->srcpad, query));
    fail_unless_equals_int (gst_query_get_n_allocation_pools (query), 0);
    fail_unless (gst_query_find_allocation_meta (query,
            GST_VIDEO_META_API_TYPE, NULL));

    gst_query_unref (query);
    gst_caps_unref (caps);
    g_free (got);
    g_free (want);
    gst_buffer_unref (out);
    gst_harness_teardown (h);
    g_free (in_caps);
    g_free (out_caps);
  }
}

GST_END_TEST;

static gboolean
has_dma_drm_structure (GstCaps * caps)
{
  for (guint i = 0; i < gst_caps_get_size (caps); i++)
    if (gst_caps_features_contains (gst_caps_get_features (caps, i),
            GST_CAPS_FEATURE_MEMORY_DMABUF)
        && !g_strcmp0 (gst_structure_get_string (gst_caps_get_structure (caps,
                    i), "format"), "DMA_DRM"))
      return TRUE;
  return FALSE;
}

static gboolean
has_dmabuf_structure (GstCaps * caps)
{
  for (guint i = 0; i < gst_caps_get_size (caps); i++)
    if (gst_caps_features_contains (gst_caps_get_features (caps, i),
            GST_CAPS_FEATURE_MEMORY_DMABUF))
      return TRUE;
  return FALSE;
}

static GstCaps *
transform_caps (GstElement * e, GstPadDirection dir, const gchar * caps_str)
{
  GstCaps *caps = gst_caps_from_string (caps_str);
  GstCaps *out = GST_BASE_TRANSFORM_GET_CLASS (e)->transform_caps
      (GST_BASE_TRANSFORM (e), dir, caps, NULL);
  gst_caps_unref (caps);
  return out;
}

/* The output is in system-memory caps; downstream gives the memory */
GST_START_TEST (test_no_dma_output_caps)
{
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++) {
    const Case *c = &cases[i];
    GstElement *e = gst_element_factory_make (c->factory, NULL);
    gchar *in_caps = sysmem_caps ("GRAY16_LE", W, H);
    GstCaps *out = transform_caps (e, GST_PAD_SINK, in_caps);
    GstPad *src = gst_element_get_static_pad (e, "src");
    GstCaps *tmpl = gst_pad_get_pad_template_caps (src);

    fail_if (has_dmabuf_structure (out), "%" GST_PTR_FORMAT, out);
    fail_if (has_dmabuf_structure (tmpl), "%" GST_PTR_FORMAT, tmpl);
    gst_caps_unref (tmpl);
    gst_object_unref (src);
    gst_caps_unref (out);
    g_free (in_caps);
    gst_object_unref (e);
  }
}

GST_END_TEST;

/* memory:DMABuf input caps (GStreamer 1.26 and later have a DRM fourcc
 * for GRAY16_LE) */
GST_START_TEST (test_dma_drm_input)
{
  gchar *drm = drm_format ("GRAY16_LE");
  GstElement *e;
  GstPad *sink;
  GstCaps *tmpl;

  e = gst_element_factory_make ("gray16norm", NULL);
  sink = gst_element_get_static_pad (e, "sink");
  tmpl = gst_pad_get_pad_template_caps (sink);
  fail_unless (has_dmabuf_structure (tmpl));
  fail_unless_equals_int (has_dma_drm_structure (tmpl), drm != NULL);
  gst_caps_unref (tmpl);
  gst_object_unref (sink);
  gst_object_unref (e);
  if (drm == NULL) {
    g_print ("SKIP: no DRM fourcc for GRAY16_LE in %s\n",
        gst_version_string ());
    return;
  }

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++) {
    const Case *c = &cases[i];
    gchar *in_caps = dma_caps (drm, W, H);
    gchar *out_caps = sysmem_caps (c->format, W, H);
    GstBuffer *in = input_buffer ();
    gchar *want = reference_md5 (c, in);
    GstHarness *h = harness_caps (c->factory, in_caps, out_caps);
    GstBuffer *out = gst_harness_push_and_pull (h, to_fake_dmabuf (in));
    gchar *got;

    fail_unless (out != NULL);
    got = frame_md5 (out, c->format, W, H);
    fail_unless_equals_string (got, want);
    g_free (got);
    g_free (want);
    gst_buffer_unref (out);
    gst_harness_teardown (h);
    g_free (in_caps);
    g_free (out_caps);
  }
  g_free (drm);
}

GST_END_TEST;

/* The CPU cannot read tiled or compressed buffers */
GST_START_TEST (test_dma_drm_modifier_refused)
{
  gchar *drm = drm_format ("GRAY16_LE");
  GstElement *e;
  GstCaps *out, *linear, *tiled;
  gchar *s;

  if (drm == NULL) {
    g_print ("SKIP: no DRM fourcc for GRAY16_LE in %s\n",
        gst_version_string ());
    return;
  }
  e = gst_element_factory_make ("gray16norm", NULL);
  out = gst_caps_from_string ("video/x-raw,format=GRAY8,width=8,height=2,"
      "framerate=30/1");
  s = dma_caps (drm, 8, 2);
  linear = gst_caps_from_string (s);
  g_free (s);
  tiled = gst_caps_copy (linear);
  s = g_strdup_printf ("%s:0x0100000000000001", drm);
  gst_caps_set_simple (tiled, "drm-format", G_TYPE_STRING, s, NULL);
  g_free (s);

  fail_unless (GST_BASE_TRANSFORM_GET_CLASS (e)->set_caps (GST_BASE_TRANSFORM
          (e), linear, out));
  fail_if (GST_BASE_TRANSFORM_GET_CLASS (e)->set_caps (GST_BASE_TRANSFORM (e),
          tiled, out));
  gst_caps_unref (out);
  gst_caps_unref (linear);
  gst_caps_unref (tiled);
  gst_object_unref (e);
  g_free (drm);
}

GST_END_TEST;

/* --- tests with real DMABufs --- */

/* Frame copies that elements report in the GST_PERFORMANCE category */
static gint copies;

static void
count_copies (GstDebugCategory * category, GstDebugLevel level,
    const gchar * file, const gchar * function, gint line, GObject * object,
    GstDebugMessage * message, gpointer user_data)
{
  const gchar *text = gst_debug_message_get (message);

  if (!g_strcmp0 (gst_debug_category_get_name (category), "GST_PERFORMANCE")
      && text != NULL && (strstr (text, "slow copy") != NULL
          || strstr (text, "frame copy") != NULL))
    g_atomic_int_inc (&copies);
}

/* What reaches and leaves the element under test */
typedef struct {
  const gchar *format;
  gint width, height;
  gint in_buffers, in_dmabuf;
  gint out_buffers, out_dmabuf;
  gchar *out_pool_type;
  GstBuffer *first_in;          /* system-memory copy */
  gchar *first_out_md5;
} Flow;

static GstPadProbeReturn
record_input (GstPad * pad, GstPadProbeInfo * info, gpointer data)
{
  Flow *flow = data;
  GstBuffer *buf = GST_PAD_PROBE_INFO_BUFFER (info);

  flow->in_buffers++;
  if (gst_is_dmabuf_memory (gst_buffer_peek_memory (buf, 0)))
    flow->in_dmabuf++;
  if (flow->first_in == NULL)
    flow->first_in = to_system_memory (buf);
  return GST_PAD_PROBE_OK;
}

static GstPadProbeReturn
record_output (GstPad * pad, GstPadProbeInfo * info, gpointer data)
{
  Flow *flow = data;
  GstBuffer *buf = GST_PAD_PROBE_INFO_BUFFER (info);

  flow->out_buffers++;
  if (gst_is_dmabuf_memory (gst_buffer_peek_memory (buf, 0)))
    flow->out_dmabuf++;
  if (flow->out_pool_type == NULL)
    flow->out_pool_type = g_strdup (buf->pool ?
        G_OBJECT_TYPE_NAME (buf->pool) : "none");
  if (flow->first_out_md5 == NULL)
    flow->first_out_md5 = frame_md5 (buf, flow->format, flow->width,
        flow->height);
  return GST_PAD_PROBE_OK;
}

/* Play the pipeline to EOS; FALSE on an error. The element under test has
 * the name "e". */
static gboolean
play (const gchar * desc, Flow * flow)
{
  GError *err = NULL;
  GstElement *p = gst_parse_launch (desc, &err);
  GstElement *e;
  GstPad *pad;
  GstBus *bus;
  GstMessage *msg;
  gboolean ok = TRUE;

  fail_unless (p != NULL, "%s: %s", desc, err ? err->message : "");
  e = gst_bin_get_by_name (GST_BIN (p), "e");
  pad = gst_element_get_static_pad (e, "sink");
  gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, record_input, flow, NULL);
  gst_object_unref (pad);
  pad = gst_element_get_static_pad (e, "src");
  gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, record_output, flow,
      NULL);
  gst_object_unref (pad);
  gst_object_unref (e);

  g_atomic_int_set (&copies, 0);
  bus = gst_element_get_bus (p);
  fail_if (gst_element_set_state (p, GST_STATE_PLAYING) ==
      GST_STATE_CHANGE_FAILURE, "%s", desc);
  msg = gst_bus_timed_pop_filtered (bus, 60 * GST_SECOND,
      GST_MESSAGE_EOS | GST_MESSAGE_ERROR);
  fail_unless (msg != NULL, "timeout: %s", desc);
  if (GST_MESSAGE_TYPE (msg) == GST_MESSAGE_ERROR) {
    gchar *debug = NULL;
    gst_message_parse_error (msg, &err, &debug);
    g_print ("%s\n  error: %s (%s)\n", desc, err->message, debug);
    g_error_free (err);
    g_free (debug);
    ok = FALSE;
  }
  gst_message_unref (msg);
  gst_element_set_state (p, GST_STATE_NULL);
  gst_object_unref (bus);
  gst_object_unref (p);
  g_print ("%s\n  input %d (DMABuf %d), output %d (DMABuf %d) from %s, "
      "copies %d\n", desc, flow->in_buffers, flow->in_dmabuf,
      flow->out_buffers, flow->out_dmabuf, GST_STR_NULL (flow->out_pool_type),
      g_atomic_int_get (&copies));
  return ok;
}

/* The first output frame must be the output of the element for the first
 * input frame in system memory */
static void
check_first_frame (Flow * flow, const gchar * factory)
{
  Case c = { factory, flow->format };
  gchar *in_caps = sysmem_caps ("GRAY16_LE", flow->width, flow->height);
  gchar *out_caps = sysmem_caps (flow->format, flow->width, flow->height);
  GstHarness *h = harness_caps (c.factory, in_caps, out_caps);
  GstBuffer *out = gst_harness_push_and_pull (h, flow->first_in);
  gchar *want = frame_md5 (out, flow->format, flow->width, flow->height);

  flow->first_in = NULL;
  fail_unless_equals_string (flow->first_out_md5, want);
  g_free (want);
  gst_buffer_unref (out);
  gst_harness_teardown (h);
  g_free (in_caps);
  g_free (out_caps);
}

static void
clear_flow (Flow * flow)
{
  g_free (flow->out_pool_type);
  g_free (flow->first_out_md5);
  if (flow->first_in)
    gst_buffer_unref (flow->first_in);
}

/* /dev/videoN of the V4L2 device with this name, or NULL */
static gchar *
v4l2_device (const gchar * name)
{
  glob_t g;
  gchar *dev = NULL;

  if (glob ("/sys/class/video4linux/video*/name", 0, NULL, &g) != 0)
    return NULL;
  for (gsize i = 0; i < g.gl_pathc && dev == NULL; i++) {
    gchar *text = NULL;
    if (g_file_get_contents (g.gl_pathv[i], &text, NULL, NULL)
        && !strcmp (g_strstrip (text), name)) {
      gchar *dir = g_path_get_dirname (g.gl_pathv[i]);
      gchar *base = g_path_get_basename (dir);
      dev = g_strdup_printf ("/dev/%s", base);
      g_free (base);
      g_free (dir);
    }
    g_free (text);
  }
  globfree (&g);
  return dev;
}

static gboolean
have_factory (const gchar * name)
{
  GstElementFactory *f = gst_element_factory_find (name);
  if (f)
    gst_object_unref (f);
  return f != NULL;
}

/* Camera (vivid) -> element -> V4L2 encoder (vicodec): no copies. With
 * io-mode mmap or dmabuf, the encoder proposes its buffer pool and the
 * element writes into the encoder buffers. */
GST_START_TEST (test_v4l2_camera_to_encoder)
{
  static const gchar *const io_modes[] = { "mmap", "dmabuf" };
  gchar *cam = v4l2_device ("vivid-000-vid-cap");

  if (cam == NULL || !have_factory ("v4l2fwhtenc")) {
    skip_or_fail ("vivid or vicodec (v4l2fwhtenc) not available");
    g_free (cam);
    return;
  }
  for (guint i = 0; i < G_N_ELEMENTS (io_modes); i++) {
    Flow flow = {.format = "GRAY8",.width = 640,.height = 480 };
    gchar *desc = g_strdup_printf ("v4l2src device=%s io-mode=dmabuf "
        "num-buffers=8 ! video/x-raw,format=GRAY16_LE,width=640,height=480 "
        "! gray16norm name=e ! video/x-raw,format=GRAY8 ! "
        "v4l2fwhtenc output-io-mode=%s ! fakesink", cam, io_modes[i]);

    fail_unless (play (desc, &flow), "%s", desc);
    fail_unless_equals_int (flow.in_buffers, 8);
    fail_unless_equals_int (flow.in_dmabuf, 8);
    fail_unless_equals_int (flow.out_buffers, 8);
    fail_unless_equals_string (flow.out_pool_type, "GstV4l2BufferPool");
    fail_unless_equals_int (g_atomic_int_get (&copies), 0);
    if (!strcmp (io_modes[i], "dmabuf")) {
      fail_unless_equals_int (flow.out_dmabuf, 8);
    }
    check_first_frame (&flow, "gray16norm");
    clear_flow (&flow);
    g_free (desc);
  }
  g_free (cam);
}

GST_END_TEST;

/* Element -> display (vkms): the element writes into the kmssink buffers */
GST_START_TEST (test_kmssink)
{
  static const struct {
    const gchar *factory;
    const gchar *format;
  } outs[] = {
    {"gray16color", "BGRx"},
    {"gray16norm", "BGRx"},
  };

  if (!g_file_test ("/sys/module/vkms", G_FILE_TEST_IS_DIR)
      || !have_factory ("kmssink")) {
    skip_or_fail ("vkms or kmssink not available");
    return;
  }
  for (guint i = 0; i < G_N_ELEMENTS (outs); i++) {
    Flow flow = {.format = outs[i].format,.width = 640,.height = 480 };
    gchar *desc = g_strdup_printf ("videotestsrc num-buffers=8 pattern=ball ! "
        "video/x-raw,format=GRAY16_LE,width=640,height=480,framerate=30/1 ! "
        "%s name=e ! video/x-raw,format=%s ! kmssink driver-name=vkms "
        "sync=false", outs[i].factory, outs[i].format);

    fail_unless (play (desc, &flow), "%s", desc);
    fail_unless_equals_int (flow.out_buffers, 8);
    fail_unless_equals_string (flow.out_pool_type, "GstKMSBufferPool");
    fail_unless_equals_int (g_atomic_int_get (&copies), 0);
    check_first_frame (&flow, outs[i].factory);
    clear_flow (&flow);
    g_free (desc);
  }
}

GST_END_TEST;

static Suite *
dmabuf_suite (void)
{
  Suite *s = suite_create ("dmabuf");
  TCase *fake = tcase_create ("fake");
  TCase *real = tcase_create ("real");

  /* GStreamer 1.16 makes the debug category of GstDmaBufAllocator only in
   * gst_dmabuf_allocator_new (); the fake allocator logs to it */
  gst_object_unref (gst_dmabuf_allocator_new ());

  gst_debug_set_active (TRUE);
  gst_debug_set_threshold_for_name ("GST_PERFORMANCE", GST_LEVEL_LOG);
  gst_debug_add_log_function (count_copies, NULL, NULL);
  if (g_getenv ("GST_DEBUG") == NULL)
    gst_debug_remove_log_function (gst_debug_log_default);

  suite_add_tcase (s, fake);
  tcase_add_test (fake, test_dmabuf_input);
  tcase_add_test (fake, test_downstream_allocator);
  tcase_add_test (fake, test_downstream_pool);
  tcase_add_test (fake, test_downstream_pool_changes_config);
  tcase_add_test (fake, test_downstream_hardware_pool);
  tcase_add_test (fake, test_own_pool_alignment);
  tcase_add_test (fake, test_legacy_dmabuf_input);
  tcase_add_test (fake, test_no_dma_output_caps);
  tcase_add_test (fake, test_dma_drm_input);
  tcase_add_test (fake, test_dma_drm_modifier_refused);

  suite_add_tcase (s, real);
  tcase_set_timeout (real, 120);
  tcase_add_test (real, test_v4l2_camera_to_encoder);
  tcase_add_test (real, test_kmssink);
  return s;
}

GST_CHECK_MAIN (dmabuf);
