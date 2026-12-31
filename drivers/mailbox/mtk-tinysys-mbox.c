// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2021 MediaTek Inc.
 *
 * MediaTek Tinysys (SSPM) SCMI Mailbox driver adapted for Linux 7.3.
 */

#include <asm/arch_timer.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/mailbox_controller.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/platform_device.h>

#define FIXED_MBOX_SIZE		128
#define T_SEND_OFFSET_H		(FIXED_MBOX_SIZE - 16)
#define T_SEND_OFFSET_L		(FIXED_MBOX_SIZE - 12)
#define T_IRQ_OFFSET_H		(FIXED_MBOX_SIZE - 8)
#define T_IRQ_OFFSET_L		(FIXED_MBOX_SIZE - 4)

#define INTR_SET_OFS		0x0
#define INTR_CLR_OFS		0x4

#define MBOX_CHANS		2

struct tinysys_mbox_plat {
	u32 thread_nr;
	u32 bfs;
};

struct mhu_link {
	unsigned int irq;
	void __iomem *tx_reg;
	void __iomem *rx_reg;
	void __iomem *shmem;
	resource_size_t shmem_size;
};

struct mtk_mbu {
	void __iomem *base;
	struct mhu_link mlink[MBOX_CHANS];
	struct mbox_chan chan[MBOX_CHANS];
	struct mbox_controller mbox;
};

static irqreturn_t tinysys_mbox_rx_interrupt(int irq, void *p)
{
	struct mbox_chan *chan = p;
	struct mhu_link *mlink = chan->con_priv;
	u32 val;
	u64 tv;

	tv = __arch_counter_get_cntvct();
	writel_relaxed((u32)((tv >> 32) & 0xffffffffU),
		       mlink->shmem + T_IRQ_OFFSET_H);
	writel_relaxed((u32)(tv & 0xffffffffU),
		       mlink->shmem + T_IRQ_OFFSET_L);

	val = readl_relaxed(mlink->rx_reg + INTR_CLR_OFS);
	if (!val)
		return IRQ_NONE;

	writel_relaxed(1, mlink->rx_reg + INTR_CLR_OFS);
	mbox_chan_received_data(chan, (void *)&val);

	return IRQ_HANDLED;
}

static bool tinysys_mbox_last_tx_done(struct mbox_chan *chan)
{
	struct mhu_link *mlink = chan->con_priv;
	u32 val = readl_relaxed(mlink->tx_reg + INTR_SET_OFS);

	return (val == 0);
}

static int tinysys_mbox_send_data(struct mbox_chan *chan, void *data)
{
	struct mhu_link *mlink = chan->con_priv;
	u64 tv;

	smp_mb();
	tv = __arch_counter_get_cntvct();
	writel_relaxed((u32)((tv >> 32) & 0xffffffffU),
		       mlink->shmem + T_SEND_OFFSET_H);
	writel_relaxed((u32)(tv & 0xffffffffU),
		       mlink->shmem + T_SEND_OFFSET_L);
	writel_relaxed(1, mlink->tx_reg + INTR_SET_OFS);

	return 0;
}

static int tinysys_mbox_startup(struct mbox_chan *chan)
{
	struct mhu_link *mlink = chan->con_priv;
	int ret;

	ret = request_irq(mlink->irq, tinysys_mbox_rx_interrupt,
			  IRQF_NO_SUSPEND | IRQF_TRIGGER_NONE,
			  "mtk_tinysys_mbox", chan);
	if (ret) {
		dev_notice(chan->mbox->dev,
			   "Unable to acquire IRQ %d: %d\n", mlink->irq, ret);
		return ret;
	}
	return 0;
}

static void tinysys_mbox_shutdown(struct mbox_chan *chan)
{
	struct mhu_link *mlink = chan->con_priv;

	free_irq(mlink->irq, chan);
}

static const struct mbox_chan_ops tinysys_mbox_chan_ops = {
	.send_data = tinysys_mbox_send_data,
	.startup = tinysys_mbox_startup,
	.shutdown = tinysys_mbox_shutdown,
	.last_tx_done = tinysys_mbox_last_tx_done,
};

static int tinysys_mbox_probe(struct platform_device *pdev)
{
	int err, i;
	struct mtk_mbu *mbu;
	struct device *dev = &pdev->dev;
	struct resource *res;
	const struct tinysys_mbox_plat *plat_data;
	struct device_node *shmem;
	struct resource shmem_res;
	resource_size_t size;

	mbu = devm_kzalloc(dev, sizeof(*mbu), GFP_KERNEL);
	if (!mbu)
		return -ENOMEM;

	for (i = 0; i < MBOX_CHANS; i++) {
		res = platform_get_resource(pdev, IORESOURCE_MEM, i);
		mbu->base = devm_ioremap_resource(dev, res);
		if (IS_ERR(mbu->base)) {
			dev_notice(dev, "failed to ioremap mbu ch%d\n", i);
			return PTR_ERR(mbu->base);
		}

		shmem = of_parse_phandle(dev->of_node, "shmem", i);
		if (!shmem) {
			dev_err(dev, "missing shmem phandle for ch%d\n", i);
			return -EINVAL;
		}
		err = of_address_to_resource(shmem, 0, &shmem_res);
		of_node_put(shmem);
		if (err) {
			dev_err(dev, "failed to get scmi profile memory ch%d\n", i);
			return err;
		}
		size = resource_size(&shmem_res);
		/* 仅用 devm_ioremap，避免占用 resource 与 arm_scmi shmem.c 冲突 */
		mbu->mlink[i].shmem = devm_ioremap(dev, shmem_res.start, size);
		if (!mbu->mlink[i].shmem) {
			dev_err(dev, "failed to ioremap shmem ch%d\n", i);
			return -ENOMEM;
		}
		mbu->mlink[i].shmem_size = size;
		mbu->chan[i].con_priv = &mbu->mlink[i];
		mbu->mlink[i].irq = platform_get_irq(pdev, i);
		if ((int)mbu->mlink[i].irq < 0) {
			dev_err(dev, "failed to get irq ch%d\n", i);
			return mbu->mlink[i].irq;
		}
		mbu->mlink[i].rx_reg = mbu->base;
		mbu->mlink[i].tx_reg = mbu->base;
	}

	plat_data = of_device_get_match_data(dev);
	if (!plat_data) {
		dev_notice(dev, "failed to get match data\n");
		return -EINVAL;
	}

	mbu->mbox.dev = dev;
	mbu->mbox.chans = &mbu->chan[0];
	mbu->mbox.num_chans = MBOX_CHANS;
	mbu->mbox.ops = &tinysys_mbox_chan_ops;
	mbu->mbox.txdone_irq = false;
	mbu->mbox.txdone_poll = true;
	mbu->mbox.txpoll_period = 1;

	platform_set_drvdata(pdev, mbu);

	err = devm_mbox_controller_register(dev, &mbu->mbox);
	if (err) {
		dev_notice(dev, "Failed to register mailboxes %d\n", err);
		return err;
	}

	dev_info(dev, "MTK MBOX Mailbox registered\n");
	return 0;
}

static const struct tinysys_mbox_plat tinysys_mbox_plat_v1 = {
	.thread_nr = 1,
	.bfs = 64,
};

static const struct of_device_id tinysys_mbox_of_ids[] = {
	{ .compatible = "mediatek,tinysys_mbox", .data = &tinysys_mbox_plat_v1 },
	{}
};
MODULE_DEVICE_TABLE(of, tinysys_mbox_of_ids);

static struct platform_driver tinysys_mbox_drv = {
	.probe = tinysys_mbox_probe,
	.driver = {
		.name = "mtk_tinysys_mbox",
		.of_match_table = tinysys_mbox_of_ids,
	},
};

static int __init mtk_tinysys_mbox_driver(void)
{
	int err;

	err = platform_driver_register(&tinysys_mbox_drv);
	if (err)
		pr_notice("mtk_tinysys_mbox_driver failed: %d\n", err);
	return err;
}
subsys_initcall(mtk_tinysys_mbox_driver);

MODULE_DESCRIPTION("MediaTek Tinysys SCMI Mailbox driver");
MODULE_LICENSE("GPL");
