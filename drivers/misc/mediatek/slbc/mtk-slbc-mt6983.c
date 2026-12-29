// SPDX-License-Identifier: GPL-2.0
/*
 * Controlled MediaTek MT6983 SLBC (System Level Buffer Cache) driver.
 * Ported from vendor slbc_mt6983.c / slbc_ipi.c / mtk_slbc_sram.h.
 *
 * Performs the verified vendor 3-step handshake (scmi_init -> sram_clear ->
 * sspm_enable 1) in late_initcall_sync when slbc_auto_enable=1. Legacy
 * gpu_req/gpu_rel SCMI get commands are intentionally omitted because they
 * stall SSPM SLBC firmware on MT6983; use `force 2` (FR_GPU) / `force 0`
 * (dynamic) safely via /sys/devices/platform/soc/113c00.slbc/cmd.
 */

#include <linux/device.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/smp.h>
#include <linux/string.h>
#include <linux/sysfs.h>

#include "../tinysys_scmi/tinysys-scmi.h"
#include "slbc_ops.h"

/* SLBC SRAM offsets (from mtk_slbc_sram.h) */
#define SLBC_UID_USED		0x00
#define SLBC_SLOT_USED		0x10
#define SLBC_FORCE		0x14
#define SLBC_REF		0x1c
#define SLBC_CACHE_USED		0x4c
#define SLBC_PMU_0		0x50
#define SLBC_PMU_1		0x54
#define SLBC_PMU_2		0x58
#define SLBC_PMU_3		0x5c
#define SLBC_PMU_4		0x60
#define SLBC_PMU_5		0x64
#define SLBC_PMU_6		0x68
#define SLBC_SCMI_AP		0x6c
#define SLBC_SCMI_SSPM		0x70
#define SLBC_SCMI_RET1		0x74
#define SLBC_SCMI_RET2		0x78
#define SLBC_SCMI_RET3		0x7c
#define SLBC_SRAM_CON		0x80
#define SLBC_L3CTL		0x84
#define SLBC_STA		0x90
#define SLBC_ACK_C		0x94
#define SLBC_ACK_G		0x98
#define CPUQOS_MODE		0x9c

/* Safe SLBC IPI commands (from slbc_ipi.h) */
#define IPI_SLBC_ENABLE		0
#define IPI_SLBC_FORCE		18
#define IPI_SLBC_MEM_BARRIER	22
#define IPI_SLC_DISABLE		24

static bool slbc_auto_enable = true;
module_param(slbc_auto_enable, bool, 0444);
MODULE_PARM_DESC(slbc_auto_enable, "Run safe 3-step SLBC handshake in late_initcall_sync");

struct mtk_slbc_mt6983 {
	struct device *dev;
	resource_size_t phys;
	resource_size_t size;
	void __iomem *sram;
	struct mutex lock;
	struct scmi_tinysys_info_st *tinfo;
	u32 scmi_slbc_id;
	int scmi_ready;
	u32 scmi_seq;
	bool sram_remapped;
};

static struct mtk_slbc_mt6983 *g_slbc;

static u32 slbc_rd(struct mtk_slbc_mt6983 *s, u32 off)
{
	if (!s || !s->sram || off + 4 > s->size)
		return 0;
	return readl(s->sram + off);
}

static void slbc_wr(struct mtk_slbc_mt6983 *s, u32 off, u32 val)
{
	if (!s || !s->sram || off + 4 > s->size)
		return;
	writel(val, s->sram + off);
}

static void slbc_sync_mb(void *arg)
{
	dsb(sy);
	isb();
	smp_rmb();
}

static void slbc_scmi_handler(u32 r_feature_id, scmi_tinysys_report *report)
{
	struct mtk_slbc_mt6983 *s = g_slbc;

	if (!s || r_feature_id != s->scmi_slbc_id)
		return;

	if (report->p1 == IPI_SLBC_MEM_BARRIER) {
		smp_wmb();
		dsb(sy);
		isb();
		smp_call_function(slbc_sync_mb, NULL, 1);
	}
}

static int slbc_do_scmi_init(struct mtk_slbc_mt6983 *s)
{
	int ret;

	if (s->scmi_ready == 1)
		return 0;

	s->tinfo = get_scmi_tinysys_info();
	if (!s->tinfo || !s->tinfo->sdev || !s->tinfo->ph) {
		dev_err(s->dev, "MATISSE-SLBC: get_scmi_tinysys_info failed\n");
		return -ENODEV;
	}

	ret = of_property_read_u32(s->tinfo->sdev->dev.of_node, "scmi_slbc",
				   &s->scmi_slbc_id);
	if (ret) {
		dev_err(s->dev, "MATISSE-SLBC: missing scmi_slbc DT prop: %d\n", ret);
		s->scmi_ready = -2;
		return ret;
	}

	scmi_tinysys_register_event_notifier(s->scmi_slbc_id,
					     (f_handler_t)slbc_scmi_handler);
	ret = scmi_tinysys_event_notify(s->scmi_slbc_id, 1);
	if (ret) {
		dev_err(s->dev, "MATISSE-SLBC: event_notify(id=%u) failed: %d\n",
			s->scmi_slbc_id, ret);
		return ret;
	}

	s->scmi_ready = 1;
	dev_info(s->dev, "MATISSE-SLBC: scmi_init ok (id=%u)\n", s->scmi_slbc_id);
	return 0;
}

static void slbc_do_sram_clear(struct mtk_slbc_mt6983 *s)
{
	u32 off;

	for (off = 0; off < s->size; off += 4)
		slbc_wr(s, off, 0);
	dev_info(s->dev, "MATISSE-SLBC: SRAM cleared (%pa len=0x%zx)\n",
		 &s->phys, (size_t)s->size);
}

static int slbc_do_scmi_set(struct mtk_slbc_mt6983 *s, u32 cmd, u32 arg)
{
	int ret;

	if (s->scmi_ready != 1)
		return -ENODEV;

	slbc_wr(s, SLBC_SCMI_AP, ++s->scmi_seq);
	ret = scmi_tinysys_common_set(s->tinfo->ph, s->scmi_slbc_id,
				      cmd, arg, 0, 0, 0);
	if (ret == -ETIMEDOUT && s->scmi_seq == slbc_rd(s, SLBC_SCMI_SSPM)) {
		dev_warn(s->dev, "MATISSE-SLBC: set cmd=0x%x timed out but SSPM acked seq=%u\n",
			 cmd, s->scmi_seq);
		ret = 0;
	}
	dev_info(s->dev, "MATISSE-SLBC: set cmd=0x%x arg=0x%x seq=%u ret=%d\n",
		 cmd, arg, s->scmi_seq, ret);
	return ret;
}

static ssize_t status_show(struct device *dev,
			   struct device_attribute *attr, char *buf)
{
	struct mtk_slbc_mt6983 *s = dev_get_drvdata(dev);
	u32 cache_used, sta;
	int len;

	mutex_lock(&s->lock);
	cache_used = slbc_rd(s, SLBC_CACHE_USED);
	sta = slbc_rd(s, SLBC_STA);
	len = sysfs_emit(buf,
		"scmi_ready=%d scmi_slbc_id=%u scmi_seq=%u memremap=%d\n"
		"uid_used=0x%08x slot_used=0x%08x force=0x%08x ref=0x%08x\n"
		"cache_used=0x%08x (used=0x%x cpu_sta=0x%x gpu_sta=0x%x)\n"
		"pmu=0x%08x 0x%08x 0x%08x 0x%08x 0x%08x 0x%08x 0x%08x\n"
		"scmi_ap=%u scmi_sspm=%u ret1=0x%08x ret2=0x%08x ret3=0x%08x\n"
		"sram_con=0x%08x l3ctl=0x%08x\n"
		"sta=0x%08x (c_mode=%u c_pd_dis=%u c_way=0x%x c_dram_opp=%u g_mode=%u g_way=0x%x)\n"
		"ack_c=0x%08x ack_g=0x%08x cpuqos_mode=0x%08x\n",
		s->scmi_ready, s->scmi_slbc_id, s->scmi_seq,
		s->sram_remapped ? 1 : 0,
		slbc_rd(s, SLBC_UID_USED), slbc_rd(s, SLBC_SLOT_USED),
		slbc_rd(s, SLBC_FORCE), slbc_rd(s, SLBC_REF),
		cache_used, cache_used & 0xffff,
		(cache_used >> 16) & 0xff, (cache_used >> 24) & 0xff,
		slbc_rd(s, SLBC_PMU_0), slbc_rd(s, SLBC_PMU_1),
		slbc_rd(s, SLBC_PMU_2), slbc_rd(s, SLBC_PMU_3),
		slbc_rd(s, SLBC_PMU_4), slbc_rd(s, SLBC_PMU_5),
		slbc_rd(s, SLBC_PMU_6),
		slbc_rd(s, SLBC_SCMI_AP), slbc_rd(s, SLBC_SCMI_SSPM),
		slbc_rd(s, SLBC_SCMI_RET1), slbc_rd(s, SLBC_SCMI_RET2),
		slbc_rd(s, SLBC_SCMI_RET3),
		slbc_rd(s, SLBC_SRAM_CON), slbc_rd(s, SLBC_L3CTL),
		sta, sta & 0x3, (sta >> 2) & 0x1, (sta >> 3) & 0xf,
		(sta >> 7) & 0xf, (sta >> 16) & 0x3, (sta >> 18) & 0xf,
		slbc_rd(s, SLBC_ACK_C), slbc_rd(s, SLBC_ACK_G),
		slbc_rd(s, CPUQOS_MODE));
	mutex_unlock(&s->lock);
	return len;
}
static DEVICE_ATTR_RO(status);

static ssize_t sram_dump_show(struct device *dev,
			      struct device_attribute *attr, char *buf)
{
	struct mtk_slbc_mt6983 *s = dev_get_drvdata(dev);
	int len = 0;
	u32 off;

	mutex_lock(&s->lock);
	for (off = 0; off < s->size; off += 16) {
		len += sysfs_emit_at(buf, len,
				     "0x%02x: %08x %08x %08x %08x\n",
				     off,
				     slbc_rd(s, off), slbc_rd(s, off + 4),
				     slbc_rd(s, off + 8), slbc_rd(s, off + 12));
	}
	mutex_unlock(&s->lock);
	return len;
}
static DEVICE_ATTR_RO(sram_dump);

static ssize_t cmd_store(struct device *dev,
			 struct device_attribute *attr,
			 const char *buf, size_t count)
{
	struct mtk_slbc_mt6983 *s = dev_get_drvdata(dev);
	char op[32];
	u32 val = 0;
	int n, ret = 0;

	n = sscanf(buf, "%31s %u", op, &val);
	if (n < 1)
		return -EINVAL;

	mutex_lock(&s->lock);
	if (!strcmp(op, "sram_clear")) {
		slbc_do_sram_clear(s);
	} else if (!strcmp(op, "scmi_init")) {
		ret = slbc_do_scmi_init(s);
	} else if (!strcmp(op, "sspm_enable")) {
		if (n < 2)
			ret = -EINVAL;
		else
			ret = slbc_do_scmi_set(s, IPI_SLBC_ENABLE, !!val);
	} else if (!strcmp(op, "force")) {
		if (n < 2 || val > 3)
			ret = -EINVAL;
		else
			ret = slbc_do_scmi_set(s, IPI_SLBC_FORCE, val);
	} else if (!strcmp(op, "slc_disable")) {
		if (n < 2)
			ret = -EINVAL;
		else
			ret = slbc_do_scmi_set(s, IPI_SLC_DISABLE, !!val);
	} else {
		ret = -EINVAL;
	}
	mutex_unlock(&s->lock);

	return ret ? ret : count;
}
static DEVICE_ATTR_WO(cmd);

static struct attribute *mtk_slbc_attrs[] = {
	&dev_attr_status.attr,
	&dev_attr_sram_dump.attr,
	&dev_attr_cmd.attr,
	NULL,
};
ATTRIBUTE_GROUPS(mtk_slbc);

static int mtk_slbc_mt6983_probe(struct platform_device *pdev)
{
	struct mtk_slbc_mt6983 *s;
	struct resource *res;
	int ret;

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res)
		return -ENODEV;

	s = devm_kzalloc(&pdev->dev, sizeof(*s), GFP_KERNEL);
	if (!s)
		return -ENOMEM;

	s->dev = &pdev->dev;
	s->phys = res->start;
	s->size = resource_size(res);
	mutex_init(&s->lock);

	s->sram = (void __iomem *)devm_memremap(&pdev->dev, res->start,
						s->size, MEMREMAP_WT);
	if (IS_ERR(s->sram)) {
		s->sram_remapped = false;
		s->sram = devm_ioremap(&pdev->dev, res->start, s->size);
		if (!s->sram)
			return -ENOMEM;
	} else {
		s->sram_remapped = true;
	}

	platform_set_drvdata(pdev, s);
	g_slbc = s;

	ret = devm_device_add_group(&pdev->dev, mtk_slbc_groups[0]);
	if (ret)
		dev_warn(&pdev->dev, "MATISSE-SLBC: sysfs failed: %d\n", ret);

	dev_info(&pdev->dev,
		 "MATISSE-SLBC: mapped %pa len=0x%zx (%s)\n",
		 &s->phys, (size_t)s->size,
		 s->sram_remapped ? "memremap-wt" : "ioremap");
	return 0;
}

static void mtk_slbc_mt6983_shutdown(struct platform_device *pdev)
{
	struct mtk_slbc_mt6983 *s = platform_get_drvdata(pdev);

	if (!s)
		return;

	mutex_lock(&s->lock);
	if (s->scmi_ready == 1) {
		slbc_do_scmi_set(s, IPI_SLBC_ENABLE, 0);
		slbc_do_sram_clear(s);
	}
	mutex_unlock(&s->lock);
	dev_info(s->dev, "MATISSE-SLBC: shutdown disabled SLBC\n");
}

static const struct of_device_id mtk_slbc_of_match[] = {
	{ .compatible = "mediatek,mtk-slbc" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mtk_slbc_of_match);

static struct platform_driver mtk_slbc_driver = {
	.probe = mtk_slbc_mt6983_probe,
	.shutdown = mtk_slbc_mt6983_shutdown,
	.driver = {
		.name = "mtk-slbc-mt6983",
		.of_match_table = mtk_slbc_of_match,
	},
};
module_platform_driver(mtk_slbc_driver);

static int __init mtk_slbc_late_init(void)
{
	struct mtk_slbc_mt6983 *s = g_slbc;
	int ret;

	if (!s || !slbc_auto_enable)
		return 0;

	mutex_lock(&s->lock);
	ret = slbc_do_scmi_init(s);
	if (!ret) {
		slbc_do_sram_clear(s);
		ret = slbc_do_scmi_set(s, IPI_SLBC_ENABLE, 1);
	}
	mutex_unlock(&s->lock);
	if (ret)
		dev_warn(s->dev, "MATISSE-SLBC: auto init failed: %d\n", ret);
	return 0;
}
late_initcall_sync(mtk_slbc_late_init);

MODULE_DESCRIPTION("Controlled MediaTek MT6983 SLBC SRAM/SCMI Driver");
MODULE_LICENSE("GPL");
