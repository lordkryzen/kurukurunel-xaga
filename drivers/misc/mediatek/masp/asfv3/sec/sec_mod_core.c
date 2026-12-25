// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2015 MediaTek Inc.
 */

#include <linux/module.h>
#include <linux/uaccess.h>
#include <linux/ioctl.h>

#include "sec_hal.h"
#include "sec_boot_lib.h"
#include "sec_version.h"
#include "sec_ioctl.h"

#define MOD                         "MASP"

#define CI_BLK_SIZE                 16
#define CI_BLK_ALIGN(len) (((len)+CI_BLK_SIZE-1) & ~(CI_BLK_SIZE-1))

/**************************************************************************
 *  GLOBAL VARIABLES
 **************************************************************************/
/* if sec is not enabled, this param will not be updated */
uint lks = 2;
module_param(lks, uint, 0444);	/* r--r--r-- */
MODULE_PARM_DESC(lks, "A device lks parameter under sysfs (0=NL, 1=L, 2=NA)");


/**************************************************************************
 *  SEC DRIVER EXIT
 **************************************************************************/
void sec_core_exit(void)
{
	pr_debug("[%s] version '%s%s', exit.\n", MOD, BUILD_TIME, BUILD_BRANCH);
}

/**************************************************************************
 *  SEC DRIVER IOCTL
 **************************************************************************/
long sec_core_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	unsigned int rid[4] = {0};
	int value;
	const void *result;
	size_t size;

	/* Validate the full command before running a handler. */
	switch (cmd) {
	case SEC_GET_RANDOM_ID:
		size = sizeof(rid);
		break;
	case SEC_BOOT_INIT:
	case SEC_USBDL_IS_ENABLED:
	case SEC_BOOT_IS_ENABLED:
		size = sizeof(value);
		break;
	default:
		return -ENOTTY;
	}
	if (!access_ok((void __user *)arg, size))
		return -EFAULT;

	switch (cmd) {
	case SEC_GET_RANDOM_ID:
		sec_get_random_id(rid);
		result = rid;
		break;
	case SEC_BOOT_INIT:
		value = masp_boot_init();
		result = &value;
		break;
	case SEC_USBDL_IS_ENABLED:
		value = sec_usbdl_enabled();
		result = &value;
		break;
	case SEC_BOOT_IS_ENABLED:
		value = sec_boot_enabled();
		result = &value;
		break;
	default:
		return -ENOTTY;
	}

	/* Scalar status stays in the legacy output buffer, not the return code. */
	if (osal_copy_to_user((void __user *)arg, (void *)result, size))
		return -EFAULT;
	return 0;
}
