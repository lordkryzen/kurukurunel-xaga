/* SPDX-License-Identifier: GPL-2.0 */
#ifndef MTK_IMGSYS_FRAME_ABI_H
#define MTK_IMGSYS_FRAME_ABI_H

/* The newer daemon omits req_sbuf_kva from its shared completion record. */
#define MTK_IMGSYS_FRAME_V2_SIZE (sizeof(struct swfrm_info_t) - 8)

static inline int mtk_imgsys_frame_v2_decode(struct swfrm_info_t *frame,
					   const void *wire, size_t size)
{
	const unsigned char *src = wire;

	if (size < MTK_IMGSYS_FRAME_V2_SIZE)
		return -EINVAL;
	static_assert(offsetof(struct swfrm_info_t, swfrminfo_ridx) == 16);
	static_assert(offsetof(struct swfrm_info_t, frm_owner) == 32);
	static_assert(offsetof(struct swfrm_info_t, total_frmnum) == 76);
	static_assert(offsetof(struct swfrm_info_t, user_info) == 80);
	static_assert(sizeof(struct swfrm_info_t) == 10904);
	memset(frame, 0, sizeof(*frame));
	memcpy(&frame->req_sbuf_goft, src, 4);
	memcpy(&frame->swfrminfo_ridx, src + 4, 4);
	memcpy(&frame->request_fd, src + 8, 4);
	memcpy(&frame->request_no, src + 12, 4);
	memcpy(&frame->frame_no, src + 16, 4);
	memcpy((unsigned char *)frame + offsetof(struct swfrm_info_t, frm_owner), src + 24,
	       sizeof(*frame) - offsetof(struct swfrm_info_t, frm_owner));
	return 0;
}

struct mtk_imgsys_frame_copy {
	struct list_head link;
	void *wire;
	struct swfrm_info_t frame;
};

/* Publish only completion status; keep daemon pointers and layout intact. */
static inline void mtk_imgsys_frame_v2_sync(struct mtk_imgsys_frame_copy *copy)
{
	unsigned char *dst = copy->wire;
	struct swfrm_info_t *frame = &copy->frame;
#define MTK_IMGSYS_SYNC_FIELD(field) \
	memcpy(dst + offsetof(struct swfrm_info_t, field) - 8, \
	       &frame->field, sizeof(frame->field))
	MTK_IMGSYS_SYNC_FIELD(cb_frmcnt);
	MTK_IMGSYS_SYNC_FIELD(total_taskcnt);
	MTK_IMGSYS_SYNC_FIELD(is_sent);
	MTK_IMGSYS_SYNC_FIELD(fail_uinfo_idx);
	MTK_IMGSYS_SYNC_FIELD(fail_isHWhang);
#undef MTK_IMGSYS_SYNC_FIELD
}
#endif
