// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2011 MediaTek Inc.
 */

#include <linux/of_fdt.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/mutex.h>
#include <linux/io.h>

#include "sec_ao.h"
#include "sec_boot_lib.h"

#define MOD                         "MASP"

static void __iomem *sec_ao_base;
static DEFINE_MUTEX(sec_ao_lock);
#define BOOT_MISC2       (sec_ao_base + 0x088)
#define MISC_LOCK_KEY    (sec_ao_base + 0x100)
#define RST_CON          (sec_ao_base + 0x108)

#define mt_reg_sync_writel(v, a) \
	do {    \
		__raw_writel((v), (void __force __iomem *)((a)));   \
		mb();  /*make sure register access in order */ \
	} while (0)

static const struct of_device_id security_ao_ids[] = {
	{.compatible = "mediatek,security_ao"},
	{}
};

int masp_hal_set_dm_verity_error(void)
{
	// LCOV_EXCL_START
	int ret = 0;
	struct device_node *np_secao = NULL;
	unsigned int rst_con = 0;
	unsigned int reg_val = 0;
	struct resource res;
	const char *compatible = security_ao_ids[0].compatible;

	mutex_lock(&sec_ao_lock);
	/* get security ao base address */
	if (!sec_ao_base) {
		np_secao = of_find_compatible_node(NULL,
						   NULL,
						   compatible);
		if (!np_secao) {
			pr_notice("[%s] security ao node not found\n", MOD);
			ret = -ENXIO;
			goto out;
		}

		ret = of_address_to_resource(np_secao, 0, &res);
		if (ret || resource_size(&res) < 0x10c) {
			of_node_put(np_secao);
			ret = ret ? ret : -EINVAL;
			goto out;
		}
		sec_ao_base = of_iomap(np_secao, 0);
		of_node_put(np_secao);
		if (!sec_ao_base) {
			pr_notice("[%s] security ao register remapping failed\n", MOD);
			ret = -ENXIO;
			goto out;
		}
	}

	/* configure to make misc register live after system reset */
	mt_reg_sync_writel(MISC_LOCK_KEY_MAGIC, (void *)MISC_LOCK_KEY);
	rst_con = __raw_readl((const void *)RST_CON);
	pr_notice("[%s] rst_con reg = 0x%x\n", MOD, rst_con);
	rst_con |= RST_CON_BIT(BOOT_MISC2_IDX);
	mt_reg_sync_writel(rst_con, (void *)RST_CON);
	mt_reg_sync_writel(0, (void *)MISC_LOCK_KEY);

	/* set dm-verity error flag to misc2 */
	reg_val = __raw_readl((const void *)BOOT_MISC2);
	pr_notice("[%s] boot_misc2 reg = 0x%x\n", MOD, reg_val);
	mt_reg_sync_writel(BOOT_MISC2_DM_VERITY_ERR_MAGIC, (void *)BOOT_MISC2);

	pr_notice("[%s] boot_misc2 after set dm-verity error flag = 0x%x\n", MOD, __raw_readl((const void *)BOOT_MISC2));


out:
	mutex_unlock(&sec_ao_lock);
	return ret;
	// LCOV_EXCL_STOP
}


void masp_hal_release_dm_verity_mapping(void)
{
	mutex_lock(&sec_ao_lock);
	if (sec_ao_base) {
		iounmap(sec_ao_base);
		sec_ao_base = NULL;
	}
	mutex_unlock(&sec_ao_lock);
}
