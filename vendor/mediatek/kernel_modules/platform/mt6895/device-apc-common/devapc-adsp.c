// SPDX-License-Identifier: GPL-2.0
#include <linux/module.h>
#include <linux/soc/mediatek/devapc_public.h>

extern bool is_adsp_feature_in_active(void);

static struct devapc_power_callbacks adsp_power = {
	.type = DEVAPC_TYPE_ADSP,
	.query_power = is_adsp_feature_in_active,
};

static int __init devapc_adsp_init(void)
{
	register_devapc_power_callback(&adsp_power);
	return 0;
}
module_init(devapc_adsp_init);
/* The registered callback has permanent module lifetime. */
MODULE_DESCRIPTION("MediaTek DEVAPC native ADSP activity callback");
MODULE_LICENSE("GPL");
