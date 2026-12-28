// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Plugin registration: registers all elements of this plugin.
 */

#include <gst/gst.h>

/* GST_PLUGIN_DEFINE requires PACKAGE */
#ifndef PACKAGE
#define PACKAGE "gray16norm"
#endif

/* Elements implemented in other translation units */
extern GType gst_gray16norm_get_type (void);
extern GType gst_gray16window_get_type (void);
extern GType gst_gray16color_get_type (void);

static gboolean
plugin_init (GstPlugin * plugin)
{
  gboolean ok = TRUE;

  ok &= gst_element_register (plugin, "gray16norm", GST_RANK_NONE,
                              gst_gray16norm_get_type());
  ok &= gst_element_register (plugin, "gray16window", GST_RANK_NONE,
                              gst_gray16window_get_type());
  ok &= gst_element_register (plugin, "gray16color", GST_RANK_NONE,
                              gst_gray16color_get_type());
  return ok;
}

GST_PLUGIN_DEFINE (
    GST_VERSION_MAJOR,
    GST_VERSION_MINOR,
    gray16norm,
    "GRAY16 transformation plugin",
    plugin_init,
    "1.0.0",
    "LGPL",
    "gray16norm",
    "https://github.com/sanchox/gray16norm"
)
