/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _MEDIA_MTK_CAMERA_LEGACY_H
#define _MEDIA_MTK_CAMERA_LEGACY_H

#include <linux/videodev2.h>

/* The public ID has two wire layouts. Route the embedded-format layout to
 * a distinct control before the control core checks payload length.
 */
#define V4L2_CID_MTK_RAW_RESOURCE_LEGACY (V4L2_CID_USER_BASE + 0x10e2)
#define V4L2_CID_MTK_RAW_RESOURCE_EMBEDDED (V4L2_CID_USER_BASE + 0x114f)

struct mtk_cam_resource_embedded {
	struct {
		__u32 width, height, code;
		struct v4l2_fract interval;
		__u32 hblank, vblank;
		__u64 pixel_rate, cust_pixel_rate, driver_buffered_pixel_rate;
	} sensor;
	struct {
		__s64 feature;
		__u16 strategy;
		__u8 raw_max, raw_min, raw_used, bin, path_sel, pixel_mode;
		__u64 throughput;
		__s64 hw_mode;
		__u32 img_wbuf_size, max_img_wbuf_size;
	} raw;
	__u8 status;
};

#endif
