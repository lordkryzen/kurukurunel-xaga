/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __MTK_APU_MDW_MEM_RANGE_H__
#define __MTK_APU_MDW_MEM_RANGE_H__
static inline bool mdw_mem_range_contains(uint64_t base, uint64_t length,
	uint64_t address, uint64_t size)
{
	return size && length && base <= (~(uint64_t)0) - (length - 1) &&
		address >= base && address - base < length &&
		size <= length - (address - base);
}
#endif
