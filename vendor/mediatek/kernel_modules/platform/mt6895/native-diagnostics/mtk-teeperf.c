// SPDX-License-Identifier: GPL-2.0
#include <linux/atomic.h>
#include <linux/compat.h>
#include <linux/cpufreq.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_qos.h>
#include <linux/slab.h>
#include <linux/sort.h>
#include <linux/uaccess.h>

#define TEEPERF_HIGH_FREQ _IO('T', 0)
#define TEEPERF_TARGETS 2
#define TEEPERF_MAX_OPPS 64

struct teeperf_device {
	struct miscdevice misc;
	u32 group_cpu;
	u32 group_rank;
};
struct teeperf_file {
	struct mutex lock;
	u32 group_cpu;
	u32 group_rank;
	struct cpufreq_policy *policy[TEEPERF_TARGETS];
	struct freq_qos_request request[TEEPERF_TARGETS];
	unsigned int count;
	bool boosted;
};
static atomic_t active_clients = ATOMIC_INIT(0);
static int active_get(char *buf, const struct kernel_param *kp)
{
	return scnprintf(buf, PAGE_SIZE, "%d\n", atomic_read(&active_clients));
}
static const struct kernel_param_ops active_ops = { .get = active_get };
module_param_cb(active_clients, &active_ops, NULL, 0444);

static int descending(const void *a, const void *b)
{
	unsigned int x = *(const unsigned int *)a;
	unsigned int y = *(const unsigned int *)b;
	return (x < y) - (x > y);
}
static int rank_frequency(struct cpufreq_policy *policy, unsigned int rank)
{
	struct cpufreq_frequency_table *entry;
	unsigned int values[TEEPERF_MAX_OPPS], count = 0;

	if (!policy->freq_table)
		return -ENODATA;
	cpufreq_for_each_valid_entry(entry, policy->freq_table) {
		if (!entry->frequency || entry->frequency > INT_MAX)
			return -ERANGE;
		if (count == ARRAY_SIZE(values))
			return -E2BIG;
		values[count++] = entry->frequency;
	}
	if (!count)
		return -ENODATA;
	sort(values, count, sizeof(values[0]), descending, NULL);
	return values[min(rank, count - 1)];
}
static void release_votes(struct teeperf_file *ctx)
{
	while (ctx->count) {
		unsigned int i = --ctx->count;
		freq_qos_remove_request(&ctx->request[i]);
		cpufreq_cpu_put(ctx->policy[i]);
		ctx->policy[i] = NULL;
	}
	if (ctx->boosted) {
		ctx->boosted = false;
		atomic_dec(&active_clients);
	}
}
static int add_vote(struct teeperf_file *ctx, unsigned int cpu, unsigned int rank)
{
	struct cpufreq_policy *policy = cpufreq_cpu_get(cpu);
	unsigned int i;
	int frequency, ret;

	if (!policy)
		return -ENODEV;
	for (i = 0; i < ctx->count; i++) {
		if (ctx->policy[i] == policy) {
			cpufreq_cpu_put(policy);
			return 0;
		}
	}
	if (ctx->count == ARRAY_SIZE(ctx->policy)) {
		cpufreq_cpu_put(policy);
		return -E2BIG;
	}
	down_read(&policy->rwsem);
	frequency = rank_frequency(policy, rank);
	up_read(&policy->rwsem);
	if (frequency < 0) {
		cpufreq_cpu_put(policy);
		return frequency;
	}
	i = ctx->count;
	ret = freq_qos_add_request(&policy->constraints, &ctx->request[i],
				   FREQ_QOS_MIN, frequency);
	if (ret < 0) {
		cpufreq_cpu_put(policy);
		return ret;
	}
	ctx->policy[i] = policy;
	ctx->count++;
	return 0;
}
static long teeperf_ioctl(struct file *file, unsigned int command,
			 unsigned long argument)
{
	struct teeperf_file *ctx = file->private_data;
	u32 enabled;
	int ret = 0;

	if (command != TEEPERF_HIGH_FREQ)
		return -ENOTTY;
	/* The legacy command encodes size zero but carries a u32 pointer. */
	if (copy_from_user(&enabled, (void __user *)argument, sizeof(enabled)))
		return -EFAULT;
	if (enabled > 1)
		return -EINVAL;
	mutex_lock(&ctx->lock);
	if (!enabled) {
		release_votes(ctx);
	} else if (!ctx->boosted) {
		ret = add_vote(ctx, 6, 23);
		if (!ret)
			ret = add_vote(ctx, ctx->group_cpu, ctx->group_rank);
		if (ret) {
			release_votes(ctx);
		} else {
			ctx->boosted = true;
			atomic_inc(&active_clients);
		}
	}
	mutex_unlock(&ctx->lock);
	return ret;
}
#ifdef CONFIG_COMPAT
static long teeperf_compat_ioctl(struct file *file, unsigned int command,
				unsigned long argument)
{
	return teeperf_ioctl(file, command, (unsigned long)compat_ptr(argument));
}
#endif
static int teeperf_open(struct inode *inode, struct file *file)
{
	struct miscdevice *misc = file->private_data;
	struct teeperf_device *dev = container_of(misc, struct teeperf_device, misc);
	struct teeperf_file *ctx = kzalloc(sizeof(*ctx), GFP_KERNEL);

	if (!ctx)
		return -ENOMEM;
	ctx->group_cpu = dev->group_cpu;
	ctx->group_rank = dev->group_rank;
	mutex_init(&ctx->lock);
	file->private_data = ctx;
	return 0;
}
static int teeperf_release(struct inode *inode, struct file *file)
{
	struct teeperf_file *ctx = file->private_data;

	release_votes(ctx);
	kfree(ctx);
	return 0;
}
static const struct file_operations teeperf_fops = {
	.owner = THIS_MODULE,
	.open = teeperf_open,
	.release = teeperf_release,
	.unlocked_ioctl = teeperf_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = teeperf_compat_ioctl,
#endif
	.llseek = NULL,
};
static void teeperf_unregister(void *data)
{
	misc_deregister(data);
}
static int teeperf_probe(struct platform_device *pdev)
{
	struct teeperf_device *dev;
	u32 type, map;
	int ret;

	if (of_property_read_u32(pdev->dev.of_node, "cpu-type", &type) ||
	    of_property_read_u32(pdev->dev.of_node, "cpu-map", &map) ||
	    (type != 1 && type != 2) || (map != 1 && map != 2))
		return -EINVAL;
	dev = devm_kzalloc(&pdev->dev, sizeof(*dev), GFP_KERNEL);
	if (!dev)
		return -ENOMEM;
	dev->group_cpu = type == 2 ? 0 : (map == 1 ? 4 : 6);
	dev->group_rank = type == 2 ? 0 : 23;
	dev->misc.minor = MISC_DYNAMIC_MINOR;
	dev->misc.name = "teeperf";
	dev->misc.fops = &teeperf_fops;
	dev->misc.parent = &pdev->dev;
	ret = misc_register(&dev->misc);
	if (ret)
		return ret;
	return devm_add_action_or_reset(&pdev->dev, teeperf_unregister, &dev->misc);
}
static const struct of_device_id teeperf_ids[] = {
	{ .compatible = "mediatek,teeperf" }, {}
};
MODULE_DEVICE_TABLE(of, teeperf_ids);
static struct platform_driver teeperf_driver = {
	.probe = teeperf_probe,
	.driver = { .name = "mtk-teeperf", .of_match_table = teeperf_ids },
};
module_platform_driver(teeperf_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("MediaTek legacy TEE performance requests through owned frequency QoS");
