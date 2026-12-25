/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __MTK_APU_MDW_MEM_V2_H__
#define __MTK_APU_MDW_MEM_V2_H__

#include "mdw_ioctl.h"

struct mdw_mem_in_v2 {
	uint32_t op;
	uint64_t flags;
	union {
		struct { uint32_t type; uint64_t size, align, flags; } alloc;
		struct { uint64_t handle; } free;
		struct { uint64_t handle, size, flags, reserved; } map;
		struct { uint64_t handle, device_va; } unmap;
		struct { uint64_t handle; uint32_t offset, size; } flush;
		struct { uint64_t handle; uint32_t offset, size; } invalidate;
		struct { uint32_t total_vlm_size, num_subcmds; uint64_t reserved; } alloc_fb;
	};
};
union mdw_mem_args_v2 {
	struct mdw_mem_in_v2 in;
	struct mdw_mem_out out;
};
#define APU_MDW_IOCTL_MEM_V2 _IOWR(APUSYS_MAGICNO, 33, union mdw_mem_args_v2)

static inline int mdw_mem_v2_translate(const union mdw_mem_args_v2 *src,
	union mdw_mem_args *dst)
{
	*dst = (union mdw_mem_args){};
	if (src->in.flags)
		return -EOPNOTSUPP;
	dst->in.op = src->in.op;
	switch (src->in.op) {
	case MDW_MEM_IOCTL_ALLOC:
		if (!src->in.alloc.size || src->in.alloc.type >= MDW_MEM_TYPE_MAX)
			return -EINVAL;
		if (src->in.alloc.size > 0xffffe000ULL || src->in.alloc.align > 0x80000000ULL)
			return -EOVERFLOW;
		if (src->in.alloc.align && (src->in.alloc.align & (src->in.alloc.align - 1)))
			return -EINVAL;
		if (src->in.alloc.flags & ~(F_MDW_MEM_CACHEABLE | F_MDW_MEM_32BIT | F_MDW_MEM_HIGHADDR))
			return -EOPNOTSUPP;
		dst->in.alloc.type = src->in.alloc.type;
		dst->in.alloc.size = src->in.alloc.size;
		dst->in.alloc.align = src->in.alloc.align;
		dst->in.alloc.flags = src->in.alloc.flags;
		break;
	case MDW_MEM_IOCTL_MAP:
		if (src->in.map.handle > 0x7fffffffULL || src->in.map.size > 0xffffffffULL)
			return -EOVERFLOW;
		if (!src->in.map.size || src->in.map.reserved)
			return -EINVAL;
		if (src->in.map.flags & ~(F_MDW_MEM_CACHEABLE | F_MDW_MEM_32BIT | F_MDW_MEM_HIGHADDR))
			return -EOPNOTSUPP;
		if ((src->in.map.flags & F_MDW_MEM_32BIT) && (src->in.map.flags & F_MDW_MEM_HIGHADDR))
			return -EINVAL;
		dst->in.map.handle = src->in.map.handle;
		dst->in.map.size = src->in.map.size;
		break;
	case MDW_MEM_IOCTL_UNMAP:
		if (src->in.unmap.handle > 0x7fffffffULL)
			return -EOVERFLOW;
		dst->in.unmap.handle = src->in.unmap.handle;
		break;
	default:
		return -EOPNOTSUPP;
	}
	return 0;
}
#endif
