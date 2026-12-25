/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __MTK_APU_MDW_RV_EXEC_V2_H__
#define __MTK_APU_MDW_RV_EXEC_V2_H__

/* RV command version 0 returns 32-byte records, independently of the host ABI. */
struct mdw_rv_cmd_exec_info {
	uint64_t sc_rets;
	int64_t ret;
	uint64_t total_us;
	uint64_t reserved;
};

struct mdw_rv_subcmd_exec_info {
	uint32_t driver_time;
	uint32_t ip_time;
	uint32_t ip_start_ts;
	uint32_t ip_end_ts;
	uint32_t bw;
	uint32_t boost;
	uint32_t tcm_usage;
	int32_t ret;
};

static inline int mdw_rv_exec_copy_v2(void *dst, size_t dst_size,
	const void *src, size_t src_size, uint32_t count)
{
	const struct mdw_rv_cmd_exec_info *cmd = src;
	size_t host_size, wire_size;
	uint32_t i;

	if (dst_size < sizeof(struct mdw_cmd_exec_info) ||
		src_size < sizeof(*cmd) ||
		count > (dst_size - sizeof(struct mdw_cmd_exec_info)) /
			sizeof(struct mdw_subcmd_exec_info) ||
		count > (src_size - sizeof(*cmd)) /
			sizeof(struct mdw_rv_subcmd_exec_info))
		return -EINVAL;
	host_size = sizeof(struct mdw_cmd_exec_info) +
		(size_t)count * sizeof(struct mdw_subcmd_exec_info);
	wire_size = sizeof(*cmd) +
		(size_t)count * sizeof(struct mdw_rv_subcmd_exec_info);
	if (dst_size != host_size || src_size != wire_size)
		return -EINVAL;
	memset(dst, 0, host_size);
	memcpy(dst, src, offsetof(struct mdw_cmd_exec_info, inference_id));
	for (i = 0; i < count; i++)
		memcpy((char *)dst + sizeof(struct mdw_cmd_exec_info) +
			(size_t)i * sizeof(struct mdw_subcmd_exec_info),
			(const char *)src + sizeof(*cmd) +
			(size_t)i * sizeof(struct mdw_rv_subcmd_exec_info),
			sizeof(struct mdw_rv_subcmd_exec_info));
	return 0;
}
#endif
