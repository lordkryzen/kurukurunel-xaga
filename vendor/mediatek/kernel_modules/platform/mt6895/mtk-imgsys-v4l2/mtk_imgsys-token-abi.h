/* SPDX-License-Identifier: GPL-2.0 */
#ifndef MTK_IMGSYS_TOKEN_ABI_H
#define MTK_IMGSYS_TOKEN_ABI_H

#define IMGSYS_MODERN_EXTRA_TOKENS 40
#define IMGSYS_MAX_SYNC_TOKENS (IMGSYS_CMDQ_SYNC_POOL_NUM + IMGSYS_MODERN_EXTRA_TOKENS)

static inline unsigned int imgsys_token_extra(bool modern)
{
	return modern ? IMGSYS_MODERN_EXTRA_TOKENS : 0;
}

static inline void imgsys_token_table_build(struct imgsys_event_table *table,
			const struct imgsys_event_table *legacy, bool modern)
{
	unsigned int i, tail = IMGSYS_CMDQ_SYNC_TOKEN_IMGSYS_END + 1;

	memcpy(table, legacy, (IMGSYS_CMDQ_EVENT_MAX + 1) * sizeof(*table));
	if (!modern)
		return;
	memcpy(table + tail + IMGSYS_MODERN_EXTRA_TOKENS, legacy + tail,
	       (IMGSYS_CMDQ_EVENT_MAX + 1 - tail) * sizeof(*table));
	for (i = 0; i < IMGSYS_MODERN_EXTRA_TOKENS; i++) {
		table[tail + i].event = 0;
		snprintf(table[tail + i].dts_name, sizeof(table[tail + i].dts_name),
			 "sw_sync_token_pool_%u", IMGSYS_CMDQ_SYNC_POOL_NUM + i + 1);
	}
}

/* Extended MT6895 tokens are not contiguous with the first hundred. */
static inline int imgsys_token_history_index(unsigned int event, bool modern)
{
	if (event >= 514 && event <= 613)
		return event - 514;
	if (modern && event >= 720 && event <= 759)
		return 100 + event - 720;
	return -EINVAL;
}
#endif
