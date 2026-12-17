// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * DMABuf tests of all elements.
 *
 * Fake DMABufs: memfd files in GstDmaBufAllocator memory. GStreamer handles
 * them as DMABufs (the CPU access is mmap), so these tests run everywhere.
 *
 * Real DMABufs: the DMA heap /dev/dma_heap/system (dma-heap property), and
 * pipelines with the kernel modules vivid (camera), vicodec (V4L2 encoder,
 * v4l2fwhtenc) and vkms (display, kmssink). Frame copies show in the
 * GST_PERFORMANCE log: "slow copy" from V4L2 buffer pools, "frame copy"
 * from kmssink. These tests are skipped when
 * the devices are missing; GRAY16_REQUIRE_DMABUF=1 makes this a failure.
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
#define HEAP "/dev/dma_heap/system"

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
  guint32 fourcc = gst_video_dma_drm_fourcc_from_format
      (gst_video_format_from_string (format));
  return fourcc ? gst_video_dma_drm_fourcc_to_string (fourcc, 0) : NULL;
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
} PoolKind;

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
    gst_clear_object (&proposed_pool);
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
    gst_clear_object (&proposed_pool);
    g_free (in_caps);
    g_free (out_caps);
  }
}

GST_END_TEST;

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

/* memory:DMABuf output caps only with the dma-heap property, and only
 * for formats with a DRM fourcc */
GST_START_TEST (test_dma_drm_output_caps)
{
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++) {
    const Case *c = &cases[i];
    GstElement *e = gst_element_factory_make (c->factory, NULL);
    gchar *in_caps = sysmem_caps ("GRAY16_LE", W, H);
    gchar *drm = drm_format (c->format);
    GstCaps *out;

    out = transform_caps (e, GST_PAD_SINK, in_caps);
    fail_if (has_dmabuf_structure (out), "%s: DMABuf caps without a heap",
        c->factory);
    gst_caps_unref (out);

    g_object_set (e, "dma-heap", HEAP, NULL);
    out = transform_caps (e, GST_PAD_SINK, in_caps);
    if (drm != NULL) {
      gchar *s = dma_caps (drm, W, H);
      GstCaps *want = gst_caps_from_string (s);
      fail_unless (gst_caps_can_intersect (out, want), "%s %s: %"
          GST_PTR_FORMAT, c->factory, c->format, out);
      gst_caps_unref (want);
      g_free (s);
    }
    gst_caps_unref (out);

    /* back to system memory */
    g_object_set (e, "dma-heap", "", NULL);
    out = transform_caps (e, GST_PAD_SINK, in_caps);
    fail_if (has_dmabuf_structure (out));
    gst_caps_unref (out);

    g_free (drm);
    g_free (in_caps);
    gst_object_unref (e);
  }
}

GST_END_TEST;

/* Negotiation of memory:DMABuf output caps. Downstream proposes a DMABuf
 * allocator, so the heap is not used. */
GST_START_TEST (test_dma_drm_output)
{
  guint run = 0;

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++) {
    const Case *c = &cases[i];
    gchar *drm = drm_format (c->format);
    gchar *in_caps, *out_caps, *launch, *want, *got;
    GstHarness *h;
    GstBuffer *in, *out;
    GstCaps *caps;
    GstAllocator *a;

    if (drm == NULL)
      continue;
    in_caps = sysmem_caps ("GRAY16_LE", W, H);
    out_caps = dma_caps (drm, W, H);
    in = input_buffer ();
    want = reference_md5 (c, in);

    /* no dma-heap: no DMABuf output caps */
    h = harness_caps (c->factory, in_caps, out_caps);
    fail_unless_equals_int (gst_harness_push (h, gst_buffer_ref (in)),
        GST_FLOW_NOT_NEGOTIATED);
    gst_harness_teardown (h);

    launch = g_strdup_printf ("%s dma-heap=/nonexistent/dma-heap",
        c->factory);
    h = harness_caps (launch, in_caps, out_caps);
    a = fake_dma_allocator_new ();
    gst_harness_set_propose_allocator (h, a, NULL);
    out = gst_harness_push_and_pull (h, in);
    fail_unless (out != NULL);
    caps = gst_pad_get_current_caps (h->sinkpad);
    fail_unless (gst_video_is_dma_drm_caps (caps), "%" GST_PTR_FORMAT, caps);
    gst_caps_unref (caps);
    fail_unless (gst_is_dmabuf_memory (gst_buffer_peek_memory (out, 0)));
    fail_unless (gst_buffer_get_video_meta (out) != NULL);
    got = frame_md5 (out, c->format, W, H);
    fail_unless_equals_string (got, want);

    g_free (got);
    g_free (want);
    gst_buffer_unref (out);
    gst_harness_teardown (h);
    g_free (launch);
    g_free (in_caps);
    g_free (out_caps);
    g_free (drm);
    run++;
  }
  /* GStreamer 1.24 has DRM fourccs for the RGB formats */
  fail_unless (run > 0);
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
  fail_unless_equals_int (has_dmabuf_structure (tmpl), drm != NULL);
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

/* The CPU cannot read or write tiled or compressed buffers */
GST_START_TEST (test_dma_drm_modifier_refused)
{
  GstElement *e = gst_element_factory_make ("gray16norm", NULL);
  GstCaps *in = gst_caps_from_string ("video/x-raw,format=GRAY16_LE,"
      "width=8,height=2,framerate=30/1");
  GstCaps *linear = gst_caps_from_string ("video/x-raw(memory:DMABuf),"
      "format=DMA_DRM,drm-format=XB24,width=8,height=2,framerate=30/1");
  GstCaps *tiled = gst_caps_from_string ("video/x-raw(memory:DMABuf),"
      "format=DMA_DRM,drm-format=XB24:0x0100000000000001,width=8,height=2,"
      "framerate=30/1");
  GstBaseTransformClass *klass = GST_BASE_TRANSFORM_GET_CLASS (e);

  fail_unless (klass->set_caps (GST_BASE_TRANSFORM (e), in, linear));
  fail_if (klass->set_caps (GST_BASE_TRANSFORM (e), in, tiled));
  gst_caps_unref (in);
  gst_caps_unref (linear);
  gst_caps_unref (tiled);
  gst_object_unref (e);
}

GST_END_TEST;

/* A dma-heap that cannot be opened: an error, not system memory */
GST_START_TEST (test_dma_heap_error)
{
  gchar *in_caps = sysmem_caps ("GRAY16_LE", W, H);
  gchar *out_caps = sysmem_caps ("GRAY8", W, H);
  GstHarness *h = harness_caps ("gray16norm dma-heap=/nonexistent/dma-heap",
      in_caps, out_caps);
  GstElement *e = gst_harness_find_element (h, "gray16norm");
  GstBus *bus = gst_bus_new ();
  GstMessage *msg;
  GError *err = NULL;
  gchar *debug = NULL;

  gst_element_set_bus (e, bus);
  fail_unless_equals_int (gst_harness_push (h, input_buffer ()),
      GST_FLOW_NOT_NEGOTIATED);
  msg = gst_bus_pop_filtered (bus, GST_MESSAGE_ERROR);
  fail_unless (msg != NULL);
  gst_message_parse_error (msg, &err, &debug);
  fail_unless (strstr (debug, "/nonexistent/dma-heap") != NULL, "%s", debug);
  g_error_free (err);
  g_free (debug);
  gst_message_unref (msg);
  gst_element_set_bus (e, NULL);
  gst_object_unref (bus);
  gst_object_unref (e);
  gst_harness_teardown (h);
  g_free (in_caps);
  g_free (out_caps);
}

GST_END_TEST;

/* --- tests with real DMABufs --- */

static gboolean
heap_available (void)
{
  return access (HEAP, R_OK | W_OK) == 0;
}

/* DMABufs from the DMA heap: in system-memory caps when downstream
 * proposes no pool, and in memory:DMABuf caps */
GST_START_TEST (test_dma_heap)
{
  if (!heap_available ()) {
    skip_or_fail (HEAP " is not available");
    return;
  }
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++) {
    const Case *c = &cases[i];
    gchar *drm = drm_format (c->format);
    gchar *launch = g_strdup_printf ("%s dma-heap=" HEAP, c->factory);
    gchar *in_caps = sysmem_caps ("GRAY16_LE", W, H);
    gchar *out_caps[2] = { sysmem_caps (c->format, W, H),
      drm ? dma_caps (drm, W, H) : NULL
    };

    for (guint k = 0; k < 2 && out_caps[k] != NULL; k++) {
      GstBuffer *in = input_buffer ();
      gchar *want = reference_md5 (c, in);
      GstHarness *h = harness_caps (launch, in_caps, out_caps[k]);
      GstBuffer *out = gst_harness_push_and_pull (h, in);
      gchar *got;

      fail_unless (out != NULL, "%s", out_caps[k]);
      fail_unless (gst_is_dmabuf_memory (gst_buffer_peek_memory (out, 0)));
      got = frame_md5 (out, c->format, W, H);
      fail_unless_equals_string (got, want);
      g_free (got);
      g_free (want);
      gst_buffer_unref (out);
      gst_harness_teardown (h);
      g_free (out_caps[k]);
    }
    g_free (in_caps);
    g_free (launch);
    g_free (drm);
  }
}

GST_END_TEST;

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

/* Camera (vivid) -> element -> V4L2 encoder (vicodec): no copies.
 * mmap and dmabuf: the element writes into the encoder buffers.
 * dmabuf-import: the element writes into DMABufs from the heap and the
 * encoder imports them. Without the heap, the encoder cannot import the
 * output: it copies it or fails. */
GST_START_TEST (test_v4l2_camera_to_encoder)
{
  gchar *cam = v4l2_device ("vivid-000-vid-cap");
  static const struct {
    const gchar *io_mode;
    gboolean heap;
    gboolean zero_copy;
    const gchar *pool;
  } modes[] = {
    {"mmap", FALSE, TRUE, "GstV4l2BufferPool"},
    {"dmabuf", FALSE, TRUE, "GstV4l2BufferPool"},
    {"dmabuf-import", TRUE, TRUE, "GstVideoBufferPool"},
    {"dmabuf-import", FALSE, FALSE, "GstVideoBufferPool"},
  };

  if (cam == NULL || !have_factory ("v4l2fwhtenc") || !heap_available ()) {
    skip_or_fail ("vivid, vicodec (v4l2fwhtenc) or " HEAP " not available");
    g_free (cam);
    return;
  }
  for (guint i = 0; i < G_N_ELEMENTS (modes); i++) {
    Flow flow = {.format = "GRAY8",.width = 640,.height = 480 };
    gchar *desc = g_strdup_printf ("v4l2src device=%s io-mode=dmabuf "
        "num-buffers=8 ! video/x-raw,format=GRAY16_LE,width=640,height=480 "
        "! gray16norm name=e %s ! video/x-raw,format=GRAY8 ! "
        "v4l2fwhtenc output-io-mode=%s ! fakesink", cam,
        modes[i].heap ? "dma-heap=" HEAP : "", modes[i].io_mode);

    if (!modes[i].zero_copy) {
      gboolean ok = play (desc, &flow);
      fail_unless (!ok || g_atomic_int_get (&copies) > 0, "%s", desc);
      clear_flow (&flow);
      g_free (desc);
      continue;
    }
    fail_unless (play (desc, &flow), "%s", desc);
    fail_unless_equals_int (flow.in_buffers, 8);
    fail_unless_equals_int (flow.in_dmabuf, 8);
    fail_unless_equals_int (flow.out_buffers, 8);
    fail_unless_equals_string (flow.out_pool_type, modes[i].pool);
    fail_unless_equals_int (g_atomic_int_get (&copies), 0);
    if (modes[i].heap) {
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
  tcase_add_test (fake, test_dma_drm_output_caps);
  tcase_add_test (fake, test_dma_drm_output);
  tcase_add_test (fake, test_dma_drm_input);
  tcase_add_test (fake, test_dma_drm_modifier_refused);
  tcase_add_test (fake, test_dma_heap_error);

  suite_add_tcase (s, real);
  tcase_set_timeout (real, 120);
  tcase_add_test (real, test_dma_heap);
  tcase_add_test (real, test_v4l2_camera_to_encoder);
  tcase_add_test (real, test_kmssink);
  return s;
}

GST_CHECK_MAIN (dmabuf);
