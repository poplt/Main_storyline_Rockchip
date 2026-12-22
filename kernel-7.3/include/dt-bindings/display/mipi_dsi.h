/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _DT_BINDINGS_DISPLAY_MIPI_DSI_H
#define _DT_BINDINGS_DISPLAY_MIPI_DSI_H

/* MIPI DSI mode flags (matching include/drm/drm_mipi_dsi.h) */
#define MIPI_DSI_MODE_VIDEO			(1 << 0)
#define MIPI_DSI_MODE_VIDEO_BURST		(1 << 1)
#define MIPI_DSI_MODE_VIDEO_SYNC_PULSE		(1 << 2)
#define MIPI_DSI_MODE_VIDEO_AUTO_VERT		(1 << 3)
#define MIPI_DSI_MODE_VIDEO_HSE			(1 << 4)
#define MIPI_DSI_MODE_VIDEO_NO_HFP		(1 << 5)
#define MIPI_DSI_MODE_VIDEO_NO_HBP		(1 << 6)
#define MIPI_DSI_MODE_VIDEO_NO_HSA		(1 << 7)
#define MIPI_DSI_MODE_VSYNC_FLUSH		(1 << 8)
#define MIPI_DSI_MODE_NO_EOT_PACKET		(1 << 9)
#define MIPI_DSI_CLOCK_NON_CONTINUOUS		(1 << 10)
#define MIPI_DSI_MODE_LPM			(1 << 11)
#define MIPI_DSI_HS_PKT_END_ALIGNED		(1 << 12)

/* MIPI DSI pixel formats (matching enum mipi_dsi_pixel_format) */
#define MIPI_DSI_FMT_RGB888			0
#define MIPI_DSI_FMT_RGB666			1
#define MIPI_DSI_FMT_RGB666_PACKED		2
#define MIPI_DSI_FMT_RGB565			3
#define MIPI_DSI_FMT_RGB101010			4

#endif /* _DT_BINDINGS_DISPLAY_MIPI_DSI_H */
