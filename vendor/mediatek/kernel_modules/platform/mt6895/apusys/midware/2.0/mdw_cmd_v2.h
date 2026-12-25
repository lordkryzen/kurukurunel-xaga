/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __MTK_APU_MDW_CMD_V2_H__
#define __MTK_APU_MDW_CMD_V2_H__
#include "mdw_ioctl.h"

/* Version-0 RV firmware accepts only the v2 adjacency-matrix command graph. */
static inline int mdw_cmd_v2_validate(const union mdw_cmd_args *args)
{
	if (args->in.op != MDW_CMD_IOCTL_RUN)
		return -EOPNOTSUPP;
	if (args->in.reserved || args->in.exec.fastmem_ms ||
		    args->in.exec.power_etime || args->in.exec.flags ||
		    args->in.exec.num_links || args->in.exec.links ||
		    args->in.exec.inference_ms || args->in.exec.tolerance_ms ||
		    args->in.exec.is_dtime_set || args->in.exec.hse_num ||
		    args->in.exec.function_bitmask || args->in.exec.auto_dvfs_target_time ||
		    args->in.exec.prev_exec_ms || args->in.exec.prev_mem_transactions ||
		    args->in.exec.execute_orders || args->in.exec.predecessors ||
		    args->in.exec.predecessors_num || args->in.exec.pack_friends ||
		    args->in.exec.pack_friends_num || args->in.exec.end_vertices ||
		    args->in.exec.end_vertices_num)
		return -EOPNOTSUPP;
	return 0;
}
#endif
