// SPDX-License-Identifier: GPL-2.0
// Copyright (c) 2018-2019 MediaTek Inc.

/*
 * Driver for MediaTek Command-Queue DMA Controller
 *
 * Author: Shun-Chih Yu <shun-chih.yu@mediatek.com>
 *
 */

#include <linux/bitops.h>
#include <linux/clk.h>
#include <linux/dmaengine.h>
#include <linux/dma-mapping.h>
#include <linux/err.h>
#include <linux/iopoll.h>
#include <linux/interrupt.h>
#include <linux/list.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/of_dma.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/refcount.h>
#include <linux/slab.h>
#include <linux/timer.h>

#include "../virt-dma.h"

#define MTK_CQDMA_USEC_POLL		10
#define MTK_CQDMA_TIMEOUT_POLL		1000
#define MTK_CQDMA_DMA_BUSWIDTHS		BIT(DMA_SLAVE_BUSWIDTH_4_BYTES)
#define MTK_CQDMA_ALIGN_SIZE		1

/* The default number of virtual channel */
#define MTK_CQDMA_NR_VCHANS		32

/* The default number of physical channel */
#define MTK_CQDMA_NR_PCHANS		3

/* Registers for underlying dma manipulation */
#define MTK_CQDMA_INT_FLAG		0x0
#define MTK_CQDMA_INT_EN		0x4
#define MTK_CQDMA_EN			0x8
#define MTK_CQDMA_RESET			0xc
#define MTK_CQDMA_FLUSH			0x14
#define MTK_CQDMA_SRC			0x1c
#define MTK_CQDMA_DST			0x20
#define MTK_CQDMA_LEN1			0x24
#define MTK_CQDMA_LEN2			0x28
#define MTK_CQDMA_SRC2			0x60
#define MTK_CQDMA_DST2			0x64

/* Registers setting */
#define MTK_CQDMA_EN_BIT		BIT(0)
#define MTK_CQDMA_INT_FLAG_BIT		BIT(0)
#define MTK_CQDMA_INT_EN_BIT		BIT(0)
#define MTK_CQDMA_FLUSH_BIT		BIT(0)

#define MTK_CQDMA_WARM_RST_BIT		BIT(0)
#define MTK_CQDMA_HARD_RST_BIT		BIT(1)

#define MTK_CQDMA_MAX_LEN		GENMASK(27, 0)
#define MTK_CQDMA_ADDR_LIMIT		GENMASK(31, 0)
#define MTK_CQDMA_ADDR2_SHFIT		(32)

/**
 * struct mtk_cqdma_vdesc - The struct holding info describing virtual
 *                         descriptor (CVD)
 * @vd:                    An instance for struct virt_dma_desc
 * @len:                   The current hardware transfer size
 * @residue:               The remaining data size device will move
 * @dest:                  The destination address device wants to move to
 * @src:                   The source address device wants to move from
 * @ch:                    The pointer to the corresponding dma channel
 * @node:                  The lise_head struct to build link-list for VDs
 */
struct mtk_cqdma_vdesc {
	struct virt_dma_desc vd;
	size_t len;
	size_t residue;
	bool cancelled;
	dma_addr_t dest;
	dma_addr_t src;
	struct dma_chan *ch;

	struct list_head node;
};

/**
 * struct mtk_cqdma_pchan - The struct holding info describing physical
 *                         channel (PC)
 * @queue:                 Queue for the PDs issued to this PC
 * @base:                  The mapped register I/O base of this PC
 * @irq:                   The IRQ that this PC are using
 * @refcnt:                Track how many VCs are using this PC
 * @tasklet:               Tasklet for this PC
 * @lock:                  Lock protect agaisting multiple VCs access PC
 */
struct mtk_cqdma_pchan {
	struct list_head queue;
	void __iomem *base;
	u32 irq;

	refcount_t refcnt;

	struct tasklet_struct tasklet;
	struct timer_list watchdog;
	struct device *dev;
	unsigned long deadline;
	bool ready;

	/* lock to protect PC */
	spinlock_t lock;
};

/**
 * struct mtk_cqdma_vchan - The struct holding info describing virtual
 *                         channel (VC)
 * @vc:                    An instance for struct virt_dma_chan
 * @pc:                    The pointer to the underlying PC
 * @issue_completion:	   The wait for all issued descriptors completited
 * @completing:             Descriptor owned by the physical completion tasklet
 * @terminating:            Cancellation is pending synchronization
 */
struct mtk_cqdma_vchan {
	struct virt_dma_chan vc;
	struct mtk_cqdma_pchan *pc;
	struct completion issue_completion;
	struct mtk_cqdma_vdesc *completing;
	bool terminating;
};

/**
 * struct mtk_cqdma_device - The struct holding info describing CQDMA
 *                          device
 * @ddev:                   An instance for struct dma_device
 * @clk:                    The clock that device internal is using
 * @dma_requests:           The number of VCs the device supports to
 * @dma_channels:           The number of PCs the device supports to
 * @dma_mask:               A mask for DMA capability
 * @vc:                     The pointer to all available VCs
 * @pc:                     The pointer to all the underlying PCs
 */
struct mtk_cqdma_device {
	struct dma_device ddev;
	struct clk *clk;

	u32 dma_requests;
	u32 dma_channels;
	u32 dma_mask;
	struct mtk_cqdma_vchan *vc;
	struct mtk_cqdma_pchan **pc;
};

static struct mtk_cqdma_device *to_cqdma_dev(struct dma_chan *chan)
{
	return container_of(chan->device, struct mtk_cqdma_device, ddev);
}

static struct mtk_cqdma_vchan *to_cqdma_vchan(struct dma_chan *chan)
{
	return container_of(chan, struct mtk_cqdma_vchan, vc.chan);
}

static struct mtk_cqdma_vdesc *to_cqdma_vdesc(struct virt_dma_desc *vd)
{
	return container_of(vd, struct mtk_cqdma_vdesc, vd);
}

static struct device *cqdma2dev(struct mtk_cqdma_device *cqdma)
{
	return cqdma->ddev.dev;
}

static u32 mtk_dma_read(struct mtk_cqdma_pchan *pc, u32 reg)
{
	return readl(pc->base + reg);
}

static void mtk_dma_write(struct mtk_cqdma_pchan *pc, u32 reg, u32 val)
{
	writel_relaxed(val, pc->base + reg);
}

static void mtk_dma_rmw(struct mtk_cqdma_pchan *pc, u32 reg,
			u32 mask, u32 set)
{
	u32 val;

	val = mtk_dma_read(pc, reg);
	val &= ~mask;
	val |= set;
	mtk_dma_write(pc, reg, val);
}

static void mtk_dma_set(struct mtk_cqdma_pchan *pc, u32 reg, u32 val)
{
	mtk_dma_rmw(pc, reg, 0, val);
}

static void mtk_dma_clr(struct mtk_cqdma_pchan *pc, u32 reg, u32 val)
{
	mtk_dma_rmw(pc, reg, val, 0);
}

static void mtk_cqdma_vdesc_free(struct virt_dma_desc *vd)
{
	kfree(to_cqdma_vdesc(vd));
}

static int mtk_cqdma_poll_engine_done(struct mtk_cqdma_pchan *pc, bool atomic)
{
	u32 status = 0;

	if (!atomic)
		return readl_poll_timeout(pc->base + MTK_CQDMA_EN,
					  status,
					  !(status & MTK_CQDMA_EN_BIT),
					  MTK_CQDMA_USEC_POLL,
					  MTK_CQDMA_TIMEOUT_POLL);

	return readl_poll_timeout_atomic(pc->base + MTK_CQDMA_EN,
					 status,
					 !(status & MTK_CQDMA_EN_BIT),
					 MTK_CQDMA_USEC_POLL,
					 MTK_CQDMA_TIMEOUT_POLL);
}

static int mtk_cqdma_hard_reset(struct mtk_cqdma_pchan *pc)
{
	mtk_dma_set(pc, MTK_CQDMA_RESET, MTK_CQDMA_HARD_RST_BIT);
	mtk_dma_clr(pc, MTK_CQDMA_RESET, MTK_CQDMA_HARD_RST_BIT);

	return mtk_cqdma_poll_engine_done(pc, true);
}

static void mtk_cqdma_mark_aborted(struct mtk_cqdma_pchan *pc)
{
	struct mtk_cqdma_vdesc *cvd;

	cvd = list_first_entry(&pc->queue, struct mtk_cqdma_vdesc, node);
	cvd->vd.tx_result.result = DMA_TRANS_ABORTED;
	cvd->vd.tx_result.residue = min_t(size_t, cvd->residue, U32_MAX);
}

/* All completion sources serialize with engine programming under pc->lock. */
static void mtk_cqdma_complete_chunk(struct mtk_cqdma_pchan *pc, bool failed)
{
	if (failed)
		mtk_cqdma_mark_aborted(pc);
	pc->ready = true;
	tasklet_schedule(&pc->tasklet);
}

static void mtk_cqdma_watchdog(struct timer_list *timer)
{
	struct mtk_cqdma_pchan *pc = from_timer(pc, timer, watchdog);
	unsigned long flags;
	bool complete;

	spin_lock_irqsave(&pc->lock, flags);
	if (list_empty(&pc->queue) || pc->ready ||
	    time_before(jiffies, pc->deadline))
		goto out;

	complete = (mtk_dma_read(pc, MTK_CQDMA_INT_FLAG) & MTK_CQDMA_INT_FLAG_BIT) &&
		   !(mtk_dma_read(pc, MTK_CQDMA_EN) & MTK_CQDMA_EN_BIT);
	/* A late interrupt after a reset attempt cannot prove a full copy. */
	if (!complete)
		mtk_cqdma_mark_aborted(pc);
	if (!complete && mtk_cqdma_hard_reset(pc)) {
		/* Hardware still owns the buffers. Retry without publishing them. */
		dev_err_ratelimited(pc->dev, "CQDMA engine failed to stop\n");
		pc->deadline = jiffies + HZ;
		mod_timer(&pc->watchdog, pc->deadline);
		goto out;
	}
	mtk_dma_clr(pc, MTK_CQDMA_INT_FLAG, MTK_CQDMA_INT_FLAG_BIT);
	mtk_cqdma_complete_chunk(pc, false);
out:
	spin_unlock_irqrestore(&pc->lock, flags);
}

static void mtk_cqdma_start(struct mtk_cqdma_pchan *pc,
			    struct mtk_cqdma_vdesc *cvd)
{
	if (mtk_cqdma_poll_engine_done(pc, true))
		goto failed;

	mtk_dma_set(pc, MTK_CQDMA_RESET, MTK_CQDMA_WARM_RST_BIT);
	if (mtk_cqdma_poll_engine_done(pc, true))
		goto failed;

	mtk_dma_clr(pc, MTK_CQDMA_INT_FLAG, MTK_CQDMA_INT_FLAG_BIT);
	mtk_dma_set(pc, MTK_CQDMA_INT_EN, MTK_CQDMA_INT_EN_BIT);
	/* setup the source */
	mtk_dma_write(pc, MTK_CQDMA_SRC, cvd->src & MTK_CQDMA_ADDR_LIMIT);
#ifdef CONFIG_ARCH_DMA_ADDR_T_64BIT
	mtk_dma_write(pc, MTK_CQDMA_SRC2, cvd->src >> MTK_CQDMA_ADDR2_SHFIT);
#else
	mtk_dma_write(pc, MTK_CQDMA_SRC2, 0);
#endif

	/* setup the destination */
	mtk_dma_write(pc, MTK_CQDMA_DST, cvd->dest & MTK_CQDMA_ADDR_LIMIT);
#ifdef CONFIG_ARCH_DMA_ADDR_T_64BIT
	mtk_dma_write(pc, MTK_CQDMA_DST2, cvd->dest >> MTK_CQDMA_ADDR2_SHFIT);
#else
	mtk_dma_write(pc, MTK_CQDMA_DST2, 0);
#endif

	/* setup the length */
	mtk_dma_write(pc, MTK_CQDMA_LEN1, cvd->len);

	/* Publish buffer and register writes before ringing the engine. */
	writel(MTK_CQDMA_EN_BIT, pc->base + MTK_CQDMA_EN);
	pc->deadline = jiffies + 5 * HZ;
	mod_timer(&pc->watchdog, pc->deadline);
	return;
failed:
	/* No buffer address from this descriptor has been programmed. */
	mtk_cqdma_complete_chunk(pc, true);
}

static void mtk_cqdma_issue_vchan_pending(struct mtk_cqdma_vchan *cvc)
{
	struct virt_dma_desc *vd, *vd2;
	struct mtk_cqdma_pchan *pc = cvc->pc;
	struct mtk_cqdma_vdesc *cvd;
	bool trigger_engine = false;

	lockdep_assert_held(&cvc->vc.lock);
	lockdep_assert_held(&pc->lock);

	list_for_each_entry_safe(vd, vd2, &cvc->vc.desc_issued, node) {
		/* need to trigger dma engine if PC's queue is empty */
		trigger_engine = list_empty(&pc->queue);

		cvd = to_cqdma_vdesc(vd);

		/* add VD into PC's queue */
		list_add_tail(&cvd->node, &pc->queue);

		/* start the dma engine */
		if (trigger_engine)
			mtk_cqdma_start(pc, cvd);

		/* remove VD from list desc_issued */
		list_del(&vd->node);
	}
}

/*
 * return true if this VC is active,
 * meaning that there are VDs under processing by the PC
 */
static bool mtk_cqdma_is_vchan_active(struct mtk_cqdma_vchan *cvc)
{
	struct mtk_cqdma_vdesc *cvd;

	list_for_each_entry(cvd, &cvc->pc->queue, node)
		if (cvc == to_cqdma_vchan(cvd->ch))
			return true;

	return false;
}

/*
 * return the pointer of the CVD that is just consumed by the PC
 */
static struct mtk_cqdma_vdesc
*mtk_cqdma_consume_work_queue(struct mtk_cqdma_pchan *pc)
{
	struct mtk_cqdma_vdesc *cvd, *ret = NULL;

	lockdep_assert_held(&pc->lock);
	cvd = list_first_entry_or_null(&pc->queue,
				       struct mtk_cqdma_vdesc, node);
	if (unlikely(!cvd))
		return NULL;

	if (cvd->vd.tx_result.result == DMA_TRANS_NOERROR)
		cvd->residue -= cvd->len;
	list_del(&cvd->node);
	if (cvd->residue && !cvd->cancelled &&
	    cvd->vd.tx_result.result == DMA_TRANS_NOERROR) {
		cvd->src += cvd->len;
		cvd->dest += cvd->len;
		cvd->len = min_t(size_t, cvd->residue, MTK_CQDMA_MAX_LEN);
		/* Give other virtual channels a turn between hardware chunks. */
		list_add_tail(&cvd->node, &pc->queue);
	} else {
		ret = cvd;
	}

	cvd = list_first_entry_or_null(&pc->queue,
				       struct mtk_cqdma_vdesc, node);
	if (cvd)
		mtk_cqdma_start(pc, cvd);

	return ret;
}

static void mtk_cqdma_tasklet_cb(struct tasklet_struct *t)
{
	struct mtk_cqdma_pchan *pc = from_tasklet(pc, t, tasklet);
	struct mtk_cqdma_vdesc *cvd;
	struct mtk_cqdma_vchan *cvc = NULL;
	bool run_dependencies = false;
	unsigned long flags;

	spin_lock_irqsave(&pc->lock, flags);
	if (!pc->ready) {
		spin_unlock_irqrestore(&pc->lock, flags);
		return;
	}
	pc->ready = false;
	del_timer(&pc->watchdog);
	cvd = mtk_cqdma_consume_work_queue(pc);
	if (cvd) {
		cvc = to_cqdma_vchan(cvd->ch);
		cvc->completing = cvd;
		run_dependencies = !cvd->cancelled &&
				   cvd->vd.tx_result.result == DMA_TRANS_NOERROR;
	}
	spin_unlock_irqrestore(&pc->lock, flags);

	/* Dependencies may submit work or cancel this channel. */
	if (run_dependencies)
		dma_run_dependencies(&cvd->vd.tx);

	if (cvd) {
		spin_lock_irqsave(&pc->lock, flags);
		spin_lock(&cvc->vc.lock);
		cvc->completing = NULL;
		if (cvd->cancelled)
			vchan_terminate_vdesc(&cvd->vd);
		else
			vchan_cookie_complete(&cvd->vd);
		/* The descriptor may be freed after publication. */
		if (cvc->terminating && !mtk_cqdma_is_vchan_active(cvc))
			complete(&cvc->issue_completion);
		spin_unlock(&cvc->vc.lock);
		spin_unlock_irqrestore(&pc->lock, flags);
	}

}

static irqreturn_t mtk_cqdma_irq(int irq, void *devid)
{
	struct mtk_cqdma_device *cqdma = devid;
	struct mtk_cqdma_pchan *pc;
	u32 i;

	for (i = 0; i < cqdma->dma_channels; i++) {
		pc = cqdma->pc[i];
		if (pc->irq != irq)
			continue;
		spin_lock(&pc->lock);
		if (!(mtk_dma_read(pc, MTK_CQDMA_INT_FLAG) & MTK_CQDMA_INT_FLAG_BIT)) {
			spin_unlock(&pc->lock);
			return IRQ_NONE;
		}
		mtk_dma_clr(pc, MTK_CQDMA_INT_FLAG, MTK_CQDMA_INT_FLAG_BIT);
		if (!pc->ready && !list_empty(&pc->queue) &&
		    !mtk_cqdma_poll_engine_done(pc, true))
			mtk_cqdma_complete_chunk(pc, false);
		spin_unlock(&pc->lock);
		return IRQ_HANDLED;
	}
	return IRQ_NONE;
}

static struct virt_dma_desc *mtk_cqdma_find_active_desc(struct dma_chan *c,
							dma_cookie_t cookie)
{
	struct mtk_cqdma_vchan *cvc = to_cqdma_vchan(c);
	struct virt_dma_desc *vd;
	struct mtk_cqdma_vdesc *cvd;

	lockdep_assert_held(&cvc->pc->lock);
	lockdep_assert_held(&cvc->vc.lock);
	list_for_each_entry(cvd, &cvc->pc->queue, node)
		if (cvd->ch == c && cvd->vd.tx.cookie == cookie)
			return &cvd->vd;

	list_for_each_entry(vd, &cvc->vc.desc_issued, node)
		if (vd->tx.cookie == cookie)
			return vd;

	return NULL;
}

static enum dma_status mtk_cqdma_tx_status(struct dma_chan *c,
					   dma_cookie_t cookie,
					   struct dma_tx_state *txstate)
{
	struct mtk_cqdma_vchan *cvc = to_cqdma_vchan(c);
	struct mtk_cqdma_vdesc *cvd;
	struct virt_dma_desc *vd;
	enum dma_status ret;
	unsigned long flags;
	size_t bytes = 0;

	ret = dma_cookie_status(c, cookie, txstate);
	if (ret == DMA_COMPLETE || !txstate)
		return ret;

	/* Same PC-before-VC lock order as issue and completion. */
	spin_lock_irqsave(&cvc->pc->lock, flags);
	spin_lock(&cvc->vc.lock);
	vd = mtk_cqdma_find_active_desc(c, cookie);
	if (vd) {
		cvd = to_cqdma_vdesc(vd);
		bytes = cvd->residue;
	}
	spin_unlock(&cvc->vc.lock);
	spin_unlock_irqrestore(&cvc->pc->lock, flags);

	dma_set_residue(txstate, bytes);

	return ret;
}

static void mtk_cqdma_issue_pending(struct dma_chan *c)
{
	struct mtk_cqdma_vchan *cvc = to_cqdma_vchan(c);
	unsigned long pc_flags;
	unsigned long vc_flags;

	/* acquire PC's lock before VS's lock for lock dependency in tasklet */
	spin_lock_irqsave(&cvc->pc->lock, pc_flags);
	spin_lock_irqsave(&cvc->vc.lock, vc_flags);

	if (vchan_issue_pending(&cvc->vc))
		mtk_cqdma_issue_vchan_pending(cvc);

	spin_unlock_irqrestore(&cvc->vc.lock, vc_flags);
	spin_unlock_irqrestore(&cvc->pc->lock, pc_flags);
}

static struct dma_async_tx_descriptor *
mtk_cqdma_prep_dma_memcpy(struct dma_chan *c, dma_addr_t dest,
			  dma_addr_t src, size_t len, unsigned long flags)
{
	struct mtk_cqdma_vdesc *cvd;
	struct dma_async_tx_descriptor *tx;

	if (!len || len - 1 > (dma_addr_t)~0 - src ||
	    len - 1 > (dma_addr_t)~0 - dest)
		return NULL;

	cvd = kzalloc(sizeof(*cvd), GFP_NOWAIT);
	if (!cvd)
		return NULL;

	/*
	 * Keep one virtual descriptor for the whole transaction. Hardware
	 * chunks stay on the physical queue rather than on tx.next, whose
	 * descriptors could otherwise be freed while the parent is active.
	 */
	cvd->ch = c;
	cvd->len = min_t(size_t, len, MTK_CQDMA_MAX_LEN);
	cvd->residue = len;
	cvd->src = src;
	cvd->dest = dest;
	tx = vchan_tx_prep(to_virt_chan(c), &cvd->vd, flags);
	tx->next = NULL;
	return tx;
}

static int mtk_cqdma_terminate_all(struct dma_chan *c)
{
	struct mtk_cqdma_vchan *cvc = to_cqdma_vchan(c);
	struct mtk_cqdma_pchan *pc = cvc->pc;
	struct mtk_cqdma_vdesc *cvd, *next, *running;
	unsigned long flags;
	int err = 0;

	spin_lock_irqsave(&pc->lock, flags);
	spin_lock(&cvc->vc.lock);
	if (!cvc->terminating) {
		cvc->terminating = true;
		reinit_completion(&cvc->issue_completion);
	}

	/* Keep memory owned until the sleepable synchronize operation. */
	list_splice_tail_init(&cvc->vc.desc_allocated, &cvc->vc.desc_terminated);
	list_splice_tail_init(&cvc->vc.desc_submitted, &cvc->vc.desc_terminated);
	list_splice_tail_init(&cvc->vc.desc_issued, &cvc->vc.desc_terminated);
	list_splice_tail_init(&cvc->vc.desc_completed, &cvc->vc.desc_terminated);

	running = list_first_entry_or_null(&pc->queue,
					   struct mtk_cqdma_vdesc, node);
	list_for_each_entry_safe(cvd, next, &pc->queue, node) {
		if (cvd->ch != c)
			continue;
		cvd->cancelled = true;
		/* Only the head owns hardware. Keep the next VC queued until
		 * the old completion flag has been acknowledged under this lock.
		 */
		if (cvd == running) {
			if (pc->ready)
				continue;
			if (mtk_dma_read(pc, MTK_CQDMA_EN) & MTK_CQDMA_EN_BIT) {
				mtk_dma_set(pc, MTK_CQDMA_FLUSH, MTK_CQDMA_FLUSH_BIT);
				err = mtk_cqdma_poll_engine_done(pc, true);
				mtk_dma_clr(pc, MTK_CQDMA_FLUSH, MTK_CQDMA_FLUSH_BIT);
				if (err)
					err = mtk_cqdma_hard_reset(pc);
			}
			if (!err) {
				mtk_dma_clr(pc, MTK_CQDMA_INT_FLAG, MTK_CQDMA_INT_FLAG_BIT);
				mtk_cqdma_complete_chunk(pc, true);
			}
			continue;
		}
		list_del(&cvd->node);
		vchan_terminate_vdesc(&cvd->vd);
	}
	if (cvc->completing)
		cvc->completing->cancelled = true;
	if (!cvc->completing && !mtk_cqdma_is_vchan_active(cvc))
		complete(&cvc->issue_completion);
	spin_unlock(&cvc->vc.lock);
	spin_unlock_irqrestore(&pc->lock, flags);
	return err;
}

static void mtk_cqdma_synchronize(struct dma_chan *c)
{
	struct mtk_cqdma_vchan *cvc = to_cqdma_vchan(c);
	unsigned long flags;
	bool terminating;

	spin_lock_irqsave(&cvc->pc->lock, flags);
	terminating = cvc->terminating;
	spin_unlock_irqrestore(&cvc->pc->lock, flags);
	if (terminating)
		wait_for_completion(&cvc->issue_completion);

	/* The physical tasklet also owns the VC outside its queue lock. */
	tasklet_kill(&cvc->pc->tasklet);
	vchan_synchronize(&cvc->vc);

	spin_lock_irqsave(&cvc->pc->lock, flags);
	cvc->terminating = false;
	spin_unlock_irqrestore(&cvc->pc->lock, flags);
}

static int mtk_cqdma_alloc_chan_resources(struct dma_chan *c)
{
	struct mtk_cqdma_device *cqdma = to_cqdma_dev(c);
	struct mtk_cqdma_vchan *vc = to_cqdma_vchan(c);
	struct mtk_cqdma_pchan *pc = NULL;
	int err;
	u32 i, min_refcnt = U32_MAX, refcnt;
	unsigned long flags;

	/* allocate PC with the minimun refcount */
	for (i = 0; i < cqdma->dma_channels; ++i) {
		refcnt = refcount_read(&cqdma->pc[i]->refcnt);
		if (refcnt < min_refcnt) {
			pc = cqdma->pc[i];
			min_refcnt = refcnt;
		}
	}

	if (!pc)
		return -ENOSPC;

	spin_lock_irqsave(&pc->lock, flags);

	if (!refcount_read(&pc->refcnt)) {
		/* allocate PC when the refcount is zero */
		err = mtk_cqdma_hard_reset(pc);
		if (err) {
			spin_unlock_irqrestore(&pc->lock, flags);
			return err;
		}

		/* enable interrupt for this PC */
		mtk_dma_set(pc, MTK_CQDMA_INT_EN, MTK_CQDMA_INT_EN_BIT);

		/*
		 * refcount_inc would complain increment on 0; use-after-free.
		 * Thus, we need to explicitly set it as 1 initially.
		 */
		refcount_set(&pc->refcnt, 1);
	} else {
		refcount_inc(&pc->refcnt);
	}

	spin_unlock_irqrestore(&pc->lock, flags);

	vc->pc = pc;

	return 0;
}

static void mtk_cqdma_free_chan_resources(struct dma_chan *c)
{
	struct mtk_cqdma_vchan *cvc = to_cqdma_vchan(c);
	unsigned long flags;

	/* free all descriptors in all lists on the VC */
	mtk_cqdma_terminate_all(c);
	mtk_cqdma_synchronize(c);

	spin_lock_irqsave(&cvc->pc->lock, flags);

	/* PC is not freed until there is no VC mapped to it */
	if (refcount_dec_and_test(&cvc->pc->refcnt)) {
		/* start the flush operation and stop the engine */
		mtk_dma_set(cvc->pc, MTK_CQDMA_FLUSH, MTK_CQDMA_FLUSH_BIT);

		/* wait for the completion of flush operation */
		if (mtk_cqdma_poll_engine_done(cvc->pc, true) < 0)
			dev_err(cqdma2dev(to_cqdma_dev(c)), "cqdma flush timeout\n");

		/* clear the flush bit and interrupt flag */
		mtk_dma_clr(cvc->pc, MTK_CQDMA_FLUSH, MTK_CQDMA_FLUSH_BIT);
		mtk_dma_clr(cvc->pc, MTK_CQDMA_INT_FLAG,
			    MTK_CQDMA_INT_FLAG_BIT);

		/* disable interrupt for this PC */
		mtk_dma_clr(cvc->pc, MTK_CQDMA_INT_EN, MTK_CQDMA_INT_EN_BIT);
	}

	spin_unlock_irqrestore(&cvc->pc->lock, flags);
}

static int mtk_cqdma_hw_init(struct mtk_cqdma_device *cqdma)
{
	unsigned long flags;
	int err;
	u32 i;

	pm_runtime_enable(cqdma2dev(cqdma));
	err = pm_runtime_resume_and_get(cqdma2dev(cqdma));
	if (err < 0) {
		pm_runtime_disable(cqdma2dev(cqdma));
		return err;
	}

	err = clk_prepare_enable(cqdma->clk);

	if (err) {
		pm_runtime_put_sync(cqdma2dev(cqdma));
		pm_runtime_disable(cqdma2dev(cqdma));
		return err;
	}

	/* reset all PCs */
	for (i = 0; i < cqdma->dma_channels; ++i) {
		spin_lock_irqsave(&cqdma->pc[i]->lock, flags);
		if (mtk_cqdma_hard_reset(cqdma->pc[i]) < 0) {
			dev_err(cqdma2dev(cqdma), "cqdma hard reset timeout\n");
			spin_unlock_irqrestore(&cqdma->pc[i]->lock, flags);

			clk_disable_unprepare(cqdma->clk);
			pm_runtime_put_sync(cqdma2dev(cqdma));
			pm_runtime_disable(cqdma2dev(cqdma));
			return -EINVAL;
		}
		mtk_dma_clr(cqdma->pc[i], MTK_CQDMA_INT_EN,
			    MTK_CQDMA_INT_EN_BIT);
		mtk_dma_clr(cqdma->pc[i], MTK_CQDMA_INT_FLAG,
			    MTK_CQDMA_INT_FLAG_BIT);
		spin_unlock_irqrestore(&cqdma->pc[i]->lock, flags);
	}

	return 0;
}

static void mtk_cqdma_hw_deinit(struct mtk_cqdma_device *cqdma)
{
	unsigned long flags;
	u32 i;

	/* reset all PCs */
	for (i = 0; i < cqdma->dma_channels; ++i) {
		spin_lock_irqsave(&cqdma->pc[i]->lock, flags);
		if (mtk_cqdma_hard_reset(cqdma->pc[i]) < 0)
			dev_err(cqdma2dev(cqdma), "cqdma hard reset timeout\n");
		spin_unlock_irqrestore(&cqdma->pc[i]->lock, flags);
	}

	clk_disable_unprepare(cqdma->clk);

	pm_runtime_put_sync(cqdma2dev(cqdma));
	pm_runtime_disable(cqdma2dev(cqdma));
}

static void mtk_cqdma_irq_quiesce(struct mtk_cqdma_device *cqdma)
{
	unsigned long flags;
	u32 i;

	/* Mask the device while registers are still accessible. */
	for (i = 0; i < cqdma->dma_channels; ++i) {
		spin_lock_irqsave(&cqdma->pc[i]->lock, flags);
		mtk_dma_clr(cqdma->pc[i], MTK_CQDMA_INT_EN,
			    MTK_CQDMA_INT_EN_BIT);
		spin_unlock_irqrestore(&cqdma->pc[i]->lock, flags);
	}

	/* Drain every completion source before gating the clock. */
	for (i = 0; i < cqdma->dma_channels; ++i) {
		disable_irq(cqdma->pc[i]->irq);
		timer_shutdown_sync(&cqdma->pc[i]->watchdog);
		tasklet_kill(&cqdma->pc[i]->tasklet);
	}
}

static const struct of_device_id mtk_cqdma_match[] = {
	{ .compatible = "mediatek,cqdma" },
	{ .compatible = "mediatek,mt6853-cqdma" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mtk_cqdma_match);

static int mtk_cqdma_probe(struct platform_device *pdev)
{
	struct mtk_cqdma_device *cqdma;
	struct mtk_cqdma_vchan *vc;
	struct dma_device *dd;
	struct resource *res;
	int err;
	u32 i;

	cqdma = devm_kzalloc(&pdev->dev, sizeof(*cqdma), GFP_KERNEL);
	if (!cqdma)
		return -ENOMEM;

	dd = &cqdma->ddev;

	cqdma->clk = devm_clk_get(&pdev->dev, "cqdma");
	if (IS_ERR(cqdma->clk)) {
		dev_err(&pdev->dev, "No clock for %s\n",
			dev_name(&pdev->dev));
		return PTR_ERR(cqdma->clk);
	}

	dma_cap_set(DMA_MEMCPY, dd->cap_mask);

	dd->copy_align = MTK_CQDMA_ALIGN_SIZE;
	dd->device_alloc_chan_resources = mtk_cqdma_alloc_chan_resources;
	dd->device_free_chan_resources = mtk_cqdma_free_chan_resources;
	dd->device_tx_status = mtk_cqdma_tx_status;
	dd->device_issue_pending = mtk_cqdma_issue_pending;
	dd->device_prep_dma_memcpy = mtk_cqdma_prep_dma_memcpy;
	dd->device_terminate_all = mtk_cqdma_terminate_all;
	dd->device_synchronize = mtk_cqdma_synchronize;
	dd->src_addr_widths = MTK_CQDMA_DMA_BUSWIDTHS;
	dd->dst_addr_widths = MTK_CQDMA_DMA_BUSWIDTHS;
	dd->directions = BIT(DMA_MEM_TO_MEM);
	dd->residue_granularity = DMA_RESIDUE_GRANULARITY_SEGMENT;
	dd->dev = &pdev->dev;
	INIT_LIST_HEAD(&dd->channels);

	if (pdev->dev.of_node && of_property_read_u32(pdev->dev.of_node,
						      "dma-requests",
						      &cqdma->dma_requests)) {
		dev_info(&pdev->dev,
			 "Using %u as missing dma-requests property\n",
			 MTK_CQDMA_NR_VCHANS);

		cqdma->dma_requests = MTK_CQDMA_NR_VCHANS;
	}

	if (pdev->dev.of_node && of_property_read_u32(pdev->dev.of_node,
						      "dma-channels",
						      &cqdma->dma_channels)) {
		dev_info(&pdev->dev,
			 "Using %u as missing dma-channels property\n",
			 MTK_CQDMA_NR_PCHANS);

		cqdma->dma_channels = MTK_CQDMA_NR_PCHANS;
	}
	err = of_property_read_u32(pdev->dev.of_node, "dma-channel-mask",
				   &cqdma->dma_mask);
	if (err || !cqdma->dma_mask || cqdma->dma_mask > 64)
		return dev_err_probe(&pdev->dev, -EINVAL, "invalid DMA address width\n");
	err = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(cqdma->dma_mask));
	if (err)
		return dev_err_probe(&pdev->dev, err, "unsupported DMA address width\n");
	cqdma->pc = devm_kcalloc(&pdev->dev, cqdma->dma_channels,
				 sizeof(*cqdma->pc), GFP_KERNEL);
	if (!cqdma->pc)
		return -ENOMEM;

	/* initialization for PCs */
	for (i = 0; i < cqdma->dma_channels; ++i) {
		cqdma->pc[i] = devm_kcalloc(&pdev->dev, 1,
					    sizeof(**cqdma->pc), GFP_KERNEL);
		if (!cqdma->pc[i])
			return -ENOMEM;

		INIT_LIST_HEAD(&cqdma->pc[i]->queue);
		spin_lock_init(&cqdma->pc[i]->lock);
		refcount_set(&cqdma->pc[i]->refcnt, 0);
		res = platform_get_resource(pdev, IORESOURCE_MEM, i);
		if (!res) {
			dev_err(&pdev->dev, "No mem resource for %s\n",
				dev_name(&pdev->dev));
			return -EINVAL;
		}
		cqdma->pc[i]->base = devm_ioremap_resource(&pdev->dev, res);
		if (IS_ERR(cqdma->pc[i]->base))
			return PTR_ERR(cqdma->pc[i]->base);

		/* allocate IRQ resource */
		err = platform_get_irq(pdev, i);
		if (err < 0)
			return err;
		cqdma->pc[i]->irq = err;
		tasklet_setup(&cqdma->pc[i]->tasklet, mtk_cqdma_tasklet_cb);
		cqdma->pc[i]->dev = &pdev->dev;
		timer_setup(&cqdma->pc[i]->watchdog, mtk_cqdma_watchdog, 0);
	}

	for (i = 0; i < cqdma->dma_channels; ++i) {
		err = devm_request_irq(&pdev->dev, cqdma->pc[i]->irq,
				       mtk_cqdma_irq, IRQF_NO_AUTOEN,
				       dev_name(&pdev->dev),
				       cqdma);
		if (err) {
			dev_err(&pdev->dev,
				"request_irq failed with err %d\n", err);
			return -EINVAL;
		}
	}

	/* allocate resource for VCs */
	cqdma->vc = devm_kcalloc(&pdev->dev, cqdma->dma_requests,
				 sizeof(*cqdma->vc), GFP_KERNEL);
	if (!cqdma->vc)
		return -ENOMEM;

	for (i = 0; i < cqdma->dma_requests; i++) {
		vc = &cqdma->vc[i];
		vc->vc.desc_free = mtk_cqdma_vdesc_free;
		vchan_init(&vc->vc, dd);
		init_completion(&vc->issue_completion);
	}

	err = mtk_cqdma_hw_init(cqdma);
	if (err) {
		dev_err(&pdev->dev,
			"MediaTek CQDMA HW initialization failed %d\n", err);
		return err;
	}

	for (i = 0; i < cqdma->dma_channels; ++i)
		enable_irq(cqdma->pc[i]->irq);

	err = dma_async_device_register(dd);
	if (err)
		goto err_hw;

	err = of_dma_controller_register(pdev->dev.of_node,
					 of_dma_xlate_by_chan_id, dd);
	if (err) {
		dev_err(&pdev->dev,
			"MediaTek CQDMA OF registration failed %d\n", err);
		goto err_unregister;
	}

	platform_set_drvdata(pdev, cqdma);
	dev_info(&pdev->dev, "MediaTek CQDMA driver registered\n");
	return 0;

err_unregister:
	dma_async_device_unregister(dd);
err_hw:
	mtk_cqdma_irq_quiesce(cqdma);
	mtk_cqdma_hw_deinit(cqdma);
	return err;
}

static void mtk_cqdma_remove(struct platform_device *pdev)
{
	struct mtk_cqdma_device *cqdma = platform_get_drvdata(pdev);
	struct mtk_cqdma_vchan *vc;
	u32 i;

	of_dma_controller_free(pdev->dev.of_node);
	dma_async_device_unregister(&cqdma->ddev);
	mtk_cqdma_irq_quiesce(cqdma);

	for (i = 0; i < cqdma->dma_requests; i++) {
		vc = &cqdma->vc[i];
		tasklet_kill(&vc->vc.task);
		list_del(&vc->vc.chan.device_node);
	}

	mtk_cqdma_hw_deinit(cqdma);
	/* devres frees IRQs before physical-channel storage and register mappings. */
}

static struct platform_driver mtk_cqdma_driver = {
	.probe = mtk_cqdma_probe,
	.remove = mtk_cqdma_remove,
	.driver = {
		.name           = KBUILD_MODNAME,
		.suppress_bind_attrs = true,
		.of_match_table = mtk_cqdma_match,
	},
};
module_platform_driver(mtk_cqdma_driver);

MODULE_DESCRIPTION("MediaTek CQDMA Controller Driver");
MODULE_AUTHOR("Shun-Chih Yu <shun-chih.yu@mediatek.com>");
MODULE_LICENSE("GPL v2");
