// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * GstGray16Norm: GRAY16_LE -> GRAY8 or RGB normalization
 *
 * Maps 16-bit grayscale frames to GRAY8, or to RGB through a palette LUT,
 * with an auto (per-frame min/max) or manual input range.
 */

#include <gst/gst.h>
#include <gst/video/video.h>
#include <gst/video/gstvideofilter.h>
#include <gst/base/gstbasetransform.h>
#include <gst/gstutils.h>
#include <gst/video/gstvideometa.h>
#include <string.h>
#include <stdint.h>

/* Mandatory LUTs: generated at build time via Makefile (lut_gen.py --all) */
#include "gray16_to_rgb_lut.h"           /* gray16_to_rgb (turbo) */
#include "gray16_to_rgb_lut_viridis.h"   /* gray16_to_rgb_viridis */
#include "gray16_to_rgb_lut_magma.h"     /* gray16_to_rgb_magma */
#include "gray16_to_rgb_lut_jet.h"       /* gray16_to_rgb_jet */
#include "gray16_to_rgb_lut_prism.h"     /* gray16_to_rgb_prism */

#include "gray16kernels.h"
#include "gstgray16filter.h"

#ifndef PACKAGE
#define PACKAGE "gray16norm"
#endif

GST_DEBUG_CATEGORY_STATIC (gst_gray16norm_debug);
#define GST_CAT_DEFAULT gst_gray16norm_debug

typedef enum {
    GST_GRAY16NORM_PALETTE_TURBO = 0,
    GST_GRAY16NORM_PALETTE_VIRIDIS,
    GST_GRAY16NORM_PALETTE_MAGMA,
    GST_GRAY16NORM_PALETTE_JET,
    GST_GRAY16NORM_PALETTE_PRISM,
} GstGray16NormPalette;

typedef struct GstGray16Norm {
	GstGray16Filter parent;

	gboolean auto_range;
	guint16  black_level;
	guint16  white_level;

	/* RGB LUT palette selection (used only when output is RGB) */
	GstGray16NormPalette palette;

	GstVideoInfo in_info;
	GstVideoInfo out_info;

	/* Last computed min/max (auto_range=true), reused between scans. */
	guint16 last_min;
	guint16 last_max;
	gboolean have_minmax;
	/* Recompute min/max every Nth frame (1 = every frame). */
	guint    minmax_every_n;
	guint    frames_since_minmax;

	/* Packed per-frame LUT cache for 32-bit color outputs (size 65536). */
	guint32 *cached_frame_lut;
	gboolean lut_valid;
	guint16  lut_min;
	guint16  lut_max;
	GstGray16NormPalette lut_palette;
	GstVideoFormat      lut_format;
} GstGray16Norm;

typedef struct GstGray16NormClass {
	GstGray16FilterClass parent_class;
} GstGray16NormClass;

#define GST_TYPE_GRAY16NORM            (gst_gray16norm_get_type())
#define GST_GRAY16NORM(obj)            (G_TYPE_CHECK_INSTANCE_CAST((obj),GST_TYPE_GRAY16NORM,GstGray16Norm))
#define GST_GRAY16NORM_CLASS(klass)    (G_TYPE_CHECK_CLASS_CAST((klass),GST_TYPE_GRAY16NORM,GstGray16NormClass))
#define GST_IS_GRAY16NORM(obj)         (G_TYPE_CHECK_INSTANCE_TYPE((obj),GST_TYPE_GRAY16NORM))
#define GST_IS_GRAY16NORM_CLASS(klass) (G_TYPE_CHECK_CLASS_TYPE((klass),GST_TYPE_GRAY16NORM))

G_DEFINE_TYPE (GstGray16Norm, gst_gray16norm, GST_TYPE_GRAY16_FILTER);

/* Forward declarations for GObject vfuncs defined later */
static void gst_gray16norm_dispose (GObject *object);

/* --- output formats --- */

static const gchar *const src_formats[] = {
	"GRAY8", "RGB", "BGR", "RGBx", "BGRx", "RGBA", "BGRA"
};

/* --- GstVideoFilter::set_info --- */

static gboolean
gst_gray16norm_set_info (GstVideoFilter * video_filter,
        GstCaps * incaps, GstVideoInfo * in_info,
        GstCaps * outcaps, GstVideoInfo * out_info)
{
	GstGray16Norm *self = GST_GRAY16NORM (video_filter);

	self->in_info = *in_info;
	self->out_info = *out_info;
	self->have_minmax = FALSE;
	self->frames_since_minmax = 0;

	if (GST_VIDEO_INFO_FORMAT (in_info) != GST_VIDEO_FORMAT_GRAY16_LE) {
		GST_ERROR_OBJECT (self, "Only GRAY16_LE supported on sink");
		return FALSE;
	}
 switch (GST_VIDEO_INFO_FORMAT (out_info)) {
      case GST_VIDEO_FORMAT_GRAY8:
      case GST_VIDEO_FORMAT_RGB:
      case GST_VIDEO_FORMAT_BGR:
      case GST_VIDEO_FORMAT_RGBx:
      case GST_VIDEO_FORMAT_BGRx:
      case GST_VIDEO_FORMAT_RGBA:
      case GST_VIDEO_FORMAT_BGRA:
        break;
      default:
        GST_ERROR_OBJECT (self, "Unsupported src format (expect GRAY8 or RGB* variants)");
        return FALSE;
    }

	return TRUE;
}

/* Packed 32-bit color of each 16-bit value for the range [lo, hi].
 * The X or A byte is 0xFF: libgstvideo unpacks X as alpha. */
static inline void
build_frame_lut32 (guint32 * frame_lut, const uint8_t (*lut)[3], guint32 lo,
    guint32 hi, guint32 recip65535, gboolean bgr)
{
  for (guint32 v = 0; v <= 65535u; v++) {
    guint32 idx;
    if (v <= lo) idx = 0u;
    else if (v >= hi) idx = 65535u;
    else {
      const guint32 t = v - lo;
      idx = (guint32) ((((guint64)t * (guint64)recip65535) + (1u<<23)) >> 24);
      if (idx > 65535u) idx = 65535u;
    }
    const uint8_t *rgb = lut[idx];
    const guint32 r = rgb[bgr ? 2 : 0], g = rgb[1], b = rgb[bgr ? 0 : 2];
    frame_lut[v] = 0xFF000000u | r | (g << 8) | (b << 16);
  }
}

/* --- GstVideoFilter::transform_frame --- */

static GstFlowReturn
gst_gray16norm_transform_frame (GstVideoFilter * video_filter,
        GstVideoFrame * inframe,
        GstVideoFrame * outframe)
{
    GstGray16Norm *self = GST_GRAY16NORM (video_filter);

    const gsize width  = GST_VIDEO_FRAME_WIDTH (inframe);
    const gsize height = GST_VIDEO_FRAME_HEIGHT (inframe);

    guint8 *out_base   = GST_VIDEO_FRAME_PLANE_DATA (outframe, 0);
    const gsize out_stride = (gsize) GST_VIDEO_FRAME_PLANE_STRIDE (outframe, 0);

    const guint8 *in_base    = GST_VIDEO_FRAME_PLANE_DATA (inframe, 0);
    const gsize in_stride  = (gsize) GST_VIDEO_FRAME_PLANE_STRIDE (inframe, 0);

    if (G_UNLIKELY (width == 0 || height == 0 || width > G_MAXSIZE / height)) {
        GST_ERROR_OBJECT (self, "invalid frame size: %" G_GSIZE_FORMAT "x%" G_GSIZE_FORMAT,
                width, height);
        return GST_FLOW_ERROR;
    }

    GST_OBJECT_LOCK (self);
    const gboolean auto_range = self->auto_range;
    const guint16 black_level = self->black_level;
    const guint16 white_level = self->white_level;
    const GstGray16NormPalette palette = self->palette;
    const guint minmax_every_n = self->minmax_every_n;
    GST_OBJECT_UNLOCK (self);

    GST_LOG_OBJECT (self, "frame %" G_GSIZE_FORMAT "x%" G_GSIZE_FORMAT
            " auto=%d black=%u white=%u",
            width, height, auto_range,
            (unsigned) black_level,
            (unsigned) white_level);

    if (G_UNLIKELY (!auto_range && white_level <= black_level)) {
        GST_WARNING_OBJECT (self, "white-level (=%u) <= black-level (=%u); output will be constant",
                (unsigned) white_level, (unsigned) black_level);
    }

    /* Determine min/max (with optional decimation via minmax-every-n) */
    guint16 minPixelValue = auto_range ? 0xffff : black_level;
    guint16 maxPixelValue = auto_range ? 0x0000 : white_level;

    gboolean recompute_minmax = FALSE;
    if (auto_range) {
      recompute_minmax = !self->have_minmax ||
          ++self->frames_since_minmax >= minmax_every_n;
    }

    if (auto_range && !recompute_minmax) {
      /* Reuse cached min/max from the last computed frame */
      minPixelValue = self->last_min;
      maxPixelValue = self->last_max;
      GST_LOG_OBJECT (self, "reuse min/max: min=%u max=%u (every-n=%u)",
                      (unsigned) minPixelValue, (unsigned) maxPixelValue,
                      (unsigned) minmax_every_n);
    } else if (auto_range) {
      /* Separate outputs keep the address of minPixelValue and maxPixelValue
       * private, so the compiler keeps them in registers in the pixel loops. */
      guint16 scan_min, scan_max;
      gray16_minmax_simd (in_base, in_stride, width, height,
          &scan_min, &scan_max);
      minPixelValue = scan_min;
      maxPixelValue = scan_max;
      GST_LOG_OBJECT (self, "auto-range: %s min=%u max=%u",
                      gray16_kernel_backend (GRAY16_KERNEL_MINMAX),
                      (unsigned) minPixelValue, (unsigned) maxPixelValue);
      self->last_min = minPixelValue;
      self->last_max = maxPixelValue;
      self->have_minmax = TRUE;
      self->frames_since_minmax = 0;
    }

    /* Degenerate range: every pixel maps to index 0 */
    const gboolean degenerate = (maxPixelValue <= minPixelValue);
    if (G_UNLIKELY (degenerate) &&
        GST_VIDEO_INFO_FORMAT (&self->out_info) == GST_VIDEO_FORMAT_GRAY8) {
      for (gsize y = 0; y < height; y++) {
        guint8 *out_line = out_base + y * out_stride;
        memset (out_line, 0, (size_t) width);
      }
      return GST_FLOW_OK;
    }

    /* If color output requested, take a dedicated path using LUT on normalized 16-bit */
    {
      const GstVideoFormat ofmt = GST_VIDEO_INFO_FORMAT (&self->out_info);
      if (ofmt == GST_VIDEO_FORMAT_RGB || ofmt == GST_VIDEO_FORMAT_BGR ||
          ofmt == GST_VIDEO_FORMAT_RGBx || ofmt == GST_VIDEO_FORMAT_BGRx ||
          ofmt == GST_VIDEO_FORMAT_RGBA || ofmt == GST_VIDEO_FORMAT_BGRA) {
      const guint32 range = degenerate ? 0u : (guint32) (maxPixelValue - minPixelValue);

      /* Pick LUT pointer based on palette */
      const uint8_t (*lut)[3] = NULL;
      switch (palette) {
        case GST_GRAY16NORM_PALETTE_TURBO:   lut = gray16_to_rgb; break;
        case GST_GRAY16NORM_PALETTE_VIRIDIS: lut = gray16_to_rgb_viridis; break;
        case GST_GRAY16NORM_PALETTE_MAGMA:   lut = gray16_to_rgb_magma; break;
        case GST_GRAY16NORM_PALETTE_JET:     lut = gray16_to_rgb_jet; break;
        case GST_GRAY16NORM_PALETTE_PRISM:   lut = gray16_to_rgb_prism; break;
        default:                              lut = gray16_to_rgb; break;
      }

      /* Pixel packing helpers */
      #define PACK_RGB(r,g,b)   do { out_line[off+0]=(r); out_line[off+1]=(g); out_line[off+2]=(b); } while(0)
      #define PACK_BGR(r,g,b)   do { out_line[off+0]=(b); out_line[off+1]=(g); out_line[off+2]=(r); } while(0)
      /* For 32-bit formats, pack values so that in LITTLE-ENDIAN memory
       * the byte layout matches GStreamer expectations:
       *   RGBx: [R][G][B][X]
       *   BGRx: [B][G][R][X]
       *   RGBA: [R][G][B][A]
       *   BGRA: [B][G][R][A]
       */
      /* X byte: 0xFF, libgstvideo unpacks it as alpha */
      #define PACK_RGBX(r,g,b)  ((guint32)(0xFF000000u | ((guint32)(r)) | ((guint32)(g) << 8) | ((guint32)(b) << 16)))
      #define PACK_BGRX(r,g,b)  ((guint32)(0xFF000000u | ((guint32)(b)) | ((guint32)(g) << 8) | ((guint32)(r) << 16)))
      #define PACK_RGBA(r,g,b)  ((guint32)(0xFF000000u | ((guint32)(r)) | ((guint32)(g) << 8) | ((guint32)(b) << 16)))
      #define PACK_BGRA(r,g,b)  ((guint32)(0xFF000000u | ((guint32)(b)) | ((guint32)(g) << 8) | ((guint32)(r) << 16)))

      /* Fast path: full range manual mapping (index == v) */
      if (G_UNLIKELY (!auto_range && minPixelValue == 0 && maxPixelValue == 65535)) {
        for (gsize y = 0; y < height; y++) {
          const guint8 *in_line = in_base + y * in_stride;
          guint8 *out_line = out_base + y * out_stride;
          if (ofmt == GST_VIDEO_FORMAT_RGB) {
            for (gsize x = 0; x < width; x++) {
              const uint8_t *rgb = lut[((const guint16*)in_line)[x]];
              const gsize off = 3 * x;
              PACK_RGB(rgb[0], rgb[1], rgb[2]);
            }
          } else if (ofmt == GST_VIDEO_FORMAT_BGR) {
            for (gsize x = 0; x < width; x++) {
              const uint8_t *rgb = lut[((const guint16*)in_line)[x]];
              const gsize off = 3 * x;
              PACK_BGR(rgb[0], rgb[1], rgb[2]);
            }
          } else if (ofmt == GST_VIDEO_FORMAT_RGBx) {
            guint32 *out32 = (guint32*) out_line;
            for (gsize x = 0; x < width; x++) {
              const uint8_t *rgb = lut[((const guint16*)in_line)[x]];
              out32[x] = PACK_RGBX(rgb[0], rgb[1], rgb[2]);
            }
          } else if (ofmt == GST_VIDEO_FORMAT_BGRx) {
            guint32 *out32 = (guint32*) out_line;
            for (gsize x = 0; x < width; x++) {
              const uint8_t *rgb = lut[((const guint16*)in_line)[x]];
              out32[x] = PACK_BGRX(rgb[0], rgb[1], rgb[2]);
            }
          } else if (ofmt == GST_VIDEO_FORMAT_RGBA) {
            guint32 *out32 = (guint32*) out_line;
            for (gsize x = 0; x < width; x++) {
              const uint8_t *rgb = lut[((const guint16*)in_line)[x]];
              out32[x] = PACK_RGBA(rgb[0], rgb[1], rgb[2]);
            }
          } else if (ofmt == GST_VIDEO_FORMAT_BGRA) {
            guint32 *out32 = (guint32*) out_line;
            for (gsize x = 0; x < width; x++) {
              const uint8_t *rgb = lut[((const guint16*)in_line)[x]];
              out32[x] = PACK_BGRA(rgb[0], rgb[1], rgb[2]);
            }
          }
        }
        return GST_FLOW_OK;
      }

      if (G_UNLIKELY (degenerate)) {
        const guint16 flat_idx = 0u;
        for (gsize y = 0; y < height; y++) {
          guint8 *out_line = out_base + y * out_stride;
          if (ofmt == GST_VIDEO_FORMAT_RGB || ofmt == GST_VIDEO_FORMAT_BGR) {
            for (gsize x = 0; x < width; x++) {
              const uint8_t *rgb = lut[flat_idx];
              const gsize off = 3 * x;
              if (ofmt == GST_VIDEO_FORMAT_RGB) PACK_RGB(rgb[0], rgb[1], rgb[2]);
              else                              PACK_BGR(rgb[0], rgb[1], rgb[2]);
            }
          } else {
            guint32 *out32 = (guint32*) out_line;
            guint32 packed = 0;
            {
              const uint8_t *rgb = lut[flat_idx];
              if (ofmt == GST_VIDEO_FORMAT_RGBx)      packed = PACK_RGBX(rgb[0], rgb[1], rgb[2]);
              else if (ofmt == GST_VIDEO_FORMAT_BGRx) packed = PACK_BGRX(rgb[0], rgb[1], rgb[2]);
              else if (ofmt == GST_VIDEO_FORMAT_RGBA) packed = PACK_RGBA(rgb[0], rgb[1], rgb[2]);
              else /* BGRA */                          packed = PACK_BGRA(rgb[0], rgb[1], rgb[2]);
            }
            for (gsize x = 0; x < width; x++) out32[x] = packed;
          }
        }
        return GST_FLOW_OK;
      }

      /* idx = round ((v - min) * 65535 / range) with a Q24 reciprocal */
      const guint32 recip65535 = (guint32) (((guint64)65535u << 24) / (guint64) range);

      /* 32-bit color formats: build or reuse packed LUT to avoid per-pixel math. */
      if (ofmt == GST_VIDEO_FORMAT_RGBx || ofmt == GST_VIDEO_FORMAT_BGRx ||
          ofmt == GST_VIDEO_FORMAT_RGBA || ofmt == GST_VIDEO_FORMAT_BGRA) {
        gboolean need_rebuild = TRUE;
        if (self->lut_valid &&
            self->lut_min == minPixelValue && self->lut_max == maxPixelValue &&
            self->lut_palette == palette && self->lut_format == ofmt) {
          need_rebuild = FALSE;
        }

        if (G_UNLIKELY (self->cached_frame_lut == NULL)) {
          self->cached_frame_lut = (guint32 *) g_malloc (65536u * sizeof (guint32));
          if (G_UNLIKELY (!self->cached_frame_lut)) return GST_FLOW_ERROR;
        }

        if (need_rebuild) {
          if (ofmt == GST_VIDEO_FORMAT_BGRx || ofmt == GST_VIDEO_FORMAT_BGRA)
            build_frame_lut32 (self->cached_frame_lut, lut, minPixelValue,
                maxPixelValue, recip65535, TRUE);
          else
            build_frame_lut32 (self->cached_frame_lut, lut, minPixelValue,
                maxPixelValue, recip65535, FALSE);
          self->lut_valid  = TRUE;
          self->lut_min    = minPixelValue;
          self->lut_max    = maxPixelValue;
          self->lut_palette= palette;
          self->lut_format = ofmt;
        }

        for (gsize y = 0; y < height; y++) {
          const guint16 * restrict in_line = (const guint16 *) (in_base + y * in_stride);
          guint32 * restrict out32 = (guint32 *) (out_base + y * out_stride);
          gsize x = 0;
          /* Unroll by 8 with prefetch */
          for (; x + 8 <= width; x += 8) {
            /* Prefetch next input chunk and a few LUT entries ahead */
            __builtin_prefetch (in_line + x + 16);
            const guint16 v0 = in_line[x + 0];
            const guint16 v1 = in_line[x + 1];
            const guint16 v2 = in_line[x + 2];
            const guint16 v3 = in_line[x + 3];
            const guint16 v4 = in_line[x + 4];
            const guint16 v5 = in_line[x + 5];
            const guint16 v6 = in_line[x + 6];
            const guint16 v7 = in_line[x + 7];
            __builtin_prefetch (self->cached_frame_lut + v4);
            __builtin_prefetch (self->cached_frame_lut + v7);
            out32[x + 0] = self->cached_frame_lut[v0];
            out32[x + 1] = self->cached_frame_lut[v1];
            out32[x + 2] = self->cached_frame_lut[v2];
            out32[x + 3] = self->cached_frame_lut[v3];
            out32[x + 4] = self->cached_frame_lut[v4];
            out32[x + 5] = self->cached_frame_lut[v5];
            out32[x + 6] = self->cached_frame_lut[v6];
            out32[x + 7] = self->cached_frame_lut[v7];
          }
          for (; x < width; x++) {
            const guint16 v = in_line[x];
            out32[x] = self->cached_frame_lut[v];
          }
        }
        return GST_FLOW_OK;
      }

      /* 24-bit RGB/BGR: keep per-pixel LUT but use fixed-point normalization (no division). */
      for (gsize y = 0; y < height; y++) {
        const guint8 *in_line = in_base + y * in_stride;
        guint8 *out_line = out_base + y * out_stride;
        for (gsize x = 0; x < width; x++) {
          const guint16 v = GST_READ_UINT16_LE (in_line + (x << 1));
          guint32 idx;
          if (G_UNLIKELY (v <= minPixelValue)) idx = 0u;
          else if (G_UNLIKELY (v >= maxPixelValue)) idx = 65535u;
          else {
            const guint32 t = (guint32) (v - minPixelValue);
            idx = (guint32) ((((guint64)t * (guint64)recip65535) + (1u<<23)) >> 24);
            if (idx > 65535u) idx = 65535u;
          }
          const uint8_t *rgb = lut[idx];
          const gsize off = 3 * x;
          if (ofmt == GST_VIDEO_FORMAT_RGB) {
            PACK_RGB(rgb[0], rgb[1], rgb[2]);
          } else {
            PACK_BGR(rgb[0], rgb[1], rgb[2]);
          }
        }
      }
      return GST_FLOW_OK;
      }
    }

    /* GRAY8 output. Fast path for the full-range manual mapping: v >> 8 */
    if (G_LIKELY (!auto_range && minPixelValue == 0 && maxPixelValue == 65535)) {
      for (gsize y = 0; y < height; y++) {
        const guint8 *in_line = in_base + y * in_stride;
        guint8 *out_line = out_base + y * out_stride;
        for (gsize x = 0; x < width; x++) {
          /* For LE 16-bit, the high byte is v >> 8 */
          out_line[x] = in_line[(x << 1) + 1];
        }
      }
      return GST_FLOW_OK;
    }

    gray16_norm8_simd (in_base, in_stride, out_base, out_stride,
        width, height, minPixelValue, maxPixelValue);
    GST_LOG_OBJECT (self, "normalize: %s",
                    gray16_kernel_backend (GRAY16_KERNEL_NORM8));

    return GST_FLOW_OK;
}

/* --- GObject properties --- */

enum {
	PROP_0,
	PROP_AUTO_RANGE,
	PROP_BLACK_LEVEL,
	PROP_WHITE_LEVEL,
	PROP_PALETTE,
	PROP_MINMAX_EVERY_N,
};

static void
gst_gray16norm_set_property (GObject * object, const guint prop_id,
		const GValue * value, GParamSpec * pspec)
{
	GstGray16Norm *self = GST_GRAY16NORM (object);
	const gchar *unknown_palette = NULL;

		GST_OBJECT_LOCK (self);
		switch (prop_id) {
			case PROP_AUTO_RANGE:
				self->auto_range = g_value_get_boolean (value);
				break;
			case PROP_BLACK_LEVEL:
				self->black_level = (guint16) g_value_get_uint (value);
				break;
			case PROP_WHITE_LEVEL:
				self->white_level = (guint16) g_value_get_uint (value);
				break;
			case PROP_PALETTE: {
				const gchar *s = g_value_get_string (value);
				if (!s) { self->palette = GST_GRAY16NORM_PALETTE_TURBO; break; }
				if (g_ascii_strcasecmp (s, "turbo") == 0) {
					self->palette = GST_GRAY16NORM_PALETTE_TURBO;
				} else if (g_ascii_strcasecmp (s, "viridis") == 0 ||
				           g_ascii_strcasecmp (s, "virdis") == 0) {
					self->palette = GST_GRAY16NORM_PALETTE_VIRIDIS;
				} else if (g_ascii_strcasecmp (s, "magma") == 0) {
					self->palette = GST_GRAY16NORM_PALETTE_MAGMA;
				} else if (g_ascii_strcasecmp (s, "jet") == 0) {
					self->palette = GST_GRAY16NORM_PALETTE_JET;
				} else if (g_ascii_strcasecmp (s, "prism") == 0) {
					self->palette = GST_GRAY16NORM_PALETTE_PRISM;
				} else {
					unknown_palette = s;
					self->palette = GST_GRAY16NORM_PALETTE_TURBO;
				}
				break; }
			case PROP_MINMAX_EVERY_N: {
				guint n = g_value_get_uint (value);
				if (n == 0) n = 1; /* guard */
				self->minmax_every_n = n;
				break; }
			default:
				G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
				break;
	}
		GST_OBJECT_UNLOCK (self);

	if (unknown_palette)
		GST_WARNING_OBJECT (self, "Unknown palette '%s', using turbo", unknown_palette);
}

static void
gst_gray16norm_get_property (GObject * object, const guint prop_id,
		GValue * value, GParamSpec * pspec)
{
	GstGray16Norm *self = GST_GRAY16NORM (object);

		GST_OBJECT_LOCK (self);
		switch (prop_id) {
			case PROP_AUTO_RANGE:
				g_value_set_boolean (value, self->auto_range);
				break;
			case PROP_BLACK_LEVEL:
				g_value_set_uint (value, self->black_level);
				break;
			case PROP_WHITE_LEVEL:
				g_value_set_uint (value, self->white_level);
				break;
			case PROP_PALETTE: {
				const gchar *name = "turbo";
				switch (self->palette) {
					case GST_GRAY16NORM_PALETTE_TURBO: name = "turbo"; break;
					case GST_GRAY16NORM_PALETTE_VIRIDIS: name = "viridis"; break;
					case GST_GRAY16NORM_PALETTE_MAGMA: name = "magma"; break;
					case GST_GRAY16NORM_PALETTE_JET: name = "jet"; break;
					case GST_GRAY16NORM_PALETTE_PRISM: name = "prism"; break;
				}
				g_value_set_string (value, name);
				break; }
			case PROP_MINMAX_EVERY_N:
				g_value_set_uint (value, self->minmax_every_n);
				break;
			default:
				G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
				break;
	}
		GST_OBJECT_UNLOCK (self);
}

/* --- class / instance init --- */

static void
gst_gray16norm_class_init (GstGray16NormClass * klass)
{
	GObjectClass         *gobject_class = G_OBJECT_CLASS (klass);
	GstElementClass      *element_class = GST_ELEMENT_CLASS (klass);
	GstVideoFilterClass  *video_filter_class = GST_VIDEO_FILTER_CLASS (klass);

	gobject_class->set_property = gst_gray16norm_set_property;
	gobject_class->get_property = gst_gray16norm_get_property;
	gobject_class->dispose      = gst_gray16norm_dispose;

	g_object_class_install_property (
			gobject_class, PROP_AUTO_RANGE,
			g_param_spec_boolean ("auto-range", "Auto range",
				"Compute black/white levels per-frame from min/max",
				TRUE,
				G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

	g_object_class_install_property (
			gobject_class, PROP_BLACK_LEVEL,
			g_param_spec_uint ("black-level", "Black level",
				"Input level mapped to 0 (used when auto-range=false)",
				0, 65535, 0,
				G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

	g_object_class_install_property (
			gobject_class, PROP_WHITE_LEVEL,
			g_param_spec_uint ("white-level", "White level",
				"Input level mapped to 255 (used when auto-range=false)",
				0, 65535, 65535,
				G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

	/* Palette for RGB output (ignored when output is GRAY8) */
	g_object_class_install_property (
			gobject_class, PROP_PALETTE,
			g_param_spec_string ("palette", "LUT palette for RGB",
				"When output is RGB, select LUT palette: turbo (default), viridis (alias: virdis), magma, jet, prism",
				"turbo",
				G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

	/* Recompute auto-range min/max every Nth frame (1 = every frame). */
	g_object_class_install_property (
			gobject_class, PROP_MINMAX_EVERY_N,
			g_param_spec_uint ("minmax-every-n", "Auto-range frequency",
				"When auto-range=true, recompute exact min/max every Nth frame (1 = each frame)",
				1, G_MAXUINT, 1,
				G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

	gst_element_class_set_static_metadata (element_class,
			"Gray16 normalizer", "Filter/Effect/Video",
			"Normalize GRAY16 to GRAY8 or map to RGB via LUT; auto or manual range",
			"GstGray16Norm Authors");

	gst_gray16_filter_class_set_formats (GST_GRAY16_FILTER_CLASS (klass),
			src_formats, G_N_ELEMENTS (src_formats), TRUE);

	video_filter_class->set_info        = gst_gray16norm_set_info;
	video_filter_class->transform_frame = gst_gray16norm_transform_frame;


	GST_DEBUG_CATEGORY_INIT (gst_gray16norm_debug, "gray16norm", 0,
			"GRAY16 normalizer to GRAY8 or RGB (LUT)");
}

static void
gst_gray16norm_init (GstGray16Norm * self)
{
	self->auto_range  = TRUE;
	self->black_level = 0;
	self->white_level = 65535;
	self->palette     = GST_GRAY16NORM_PALETTE_TURBO;

	self->last_min = 0;
	self->last_max = 65535;
	self->have_minmax = FALSE;
	self->minmax_every_n = 1;
	self->frames_since_minmax = 0;

	self->cached_frame_lut = NULL;
	self->lut_valid = FALSE;
	self->lut_min = 0;
	self->lut_max = 0;
	self->lut_palette = self->palette;
	self->lut_format = GST_VIDEO_FORMAT_UNKNOWN;
}

/* Free cached buffers */
static void
gst_gray16norm_dispose (GObject *object)
{
  GstGray16Norm *self = GST_GRAY16NORM (object);
  if (self->cached_frame_lut) {
    g_free (self->cached_frame_lut);
    self->cached_frame_lut = NULL;
  }
  self->lut_valid = FALSE;
  G_OBJECT_CLASS (gst_gray16norm_parent_class)->dispose (object);
}
