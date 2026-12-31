// SPDX-License-Identifier: GPL-2.0
//
// Copyright (c) 2022 MediaTek Inc.
// MediaTek MT6983 视频编解码时钟门控驱动 (VDEC1/VDEC2/VENC/VENC_CORE1)

#include <linux/clk-provider.h>
#include <linux/module.h>
#include <linux/platform_device.h>

#include <dt-bindings/clock/mt6983-clk.h>

#include "clk-gate.h"
#include "clk-mtk.h"

/* vdec_soc_gcon_base (0x1600f000) */
static const struct mtk_gate_regs vde1_0_cg_regs = {
	.set_ofs = 0x0,
	.clr_ofs = 0x4,
	.sta_ofs = 0x0,
};

static const struct mtk_gate_regs vde1_1_cg_regs = {
	.set_ofs = 0x190,
	.clr_ofs = 0x190,
	.sta_ofs = 0x190,
};

static const struct mtk_gate_regs vde1_2_cg_regs = {
	.set_ofs = 0x200,
	.clr_ofs = 0x204,
	.sta_ofs = 0x200,
};

static const struct mtk_gate_regs vde1_3_cg_regs = {
	.set_ofs = 0x8,
	.clr_ofs = 0xc,
	.sta_ofs = 0x8,
};

#define GATE_VDE1_0(_id, _name, _parent, _shift) {		\
	.id = _id,						\
	.name = _name,						\
	.parent_name = _parent,					\
	.regs = &vde1_0_cg_regs,				\
	.shift = _shift,					\
	.ops = &mtk_clk_gate_ops_setclr_inv,			\
}

#define GATE_VDE1_1(_id, _name, _parent, _shift) {		\
	.id = _id,						\
	.name = _name,						\
	.parent_name = _parent,					\
	.regs = &vde1_1_cg_regs,				\
	.shift = _shift,					\
	.ops = &mtk_clk_gate_ops_no_setclr_inv,		\
}

#define GATE_VDE1_2(_id, _name, _parent, _shift) {		\
	.id = _id,						\
	.name = _name,						\
	.parent_name = _parent,					\
	.regs = &vde1_2_cg_regs,				\
	.shift = _shift,					\
	.ops = &mtk_clk_gate_ops_setclr_inv,			\
}

#define GATE_VDE1_3(_id, _name, _parent, _shift) {		\
	.id = _id,						\
	.name = _name,						\
	.parent_name = _parent,					\
	.regs = &vde1_3_cg_regs,				\
	.shift = _shift,					\
	.ops = &mtk_clk_gate_ops_setclr_inv,			\
}

static const struct mtk_gate vde1_base_clks[] = {
	GATE_VDE1_0(CLK_VDE1_BASE_VDEC_CKEN, "vde1_base_vdec_cken", "vdec_ck", 0),
	GATE_VDE1_0(CLK_VDE1_BASE_VDEC_ACTIVE, "vde1_base_vdec_active", "vdec_ck", 4),
	GATE_VDE1_0(CLK_VDE1_BASE_VDEC_CKEN_ENG, "vde1_base_vdec_cken_eng", "vdec_ck", 8),
	GATE_VDE1_1(CLK_VDE1_BASE_MINI_MDP_CKEN, "vde1_base_mini_mdp_cken", "vdec_ck", 0),
	GATE_VDE1_2(CLK_VDE1_BASE_LAT_CKEN, "vde1_base_lat_cken", "vdec_ck", 0),
	GATE_VDE1_2(CLK_VDE1_BASE_LAT_ACTIVE, "vde1_base_lat_active", "vdec_ck", 4),
	GATE_VDE1_2(CLK_VDE1_BASE_LAT_CKEN_ENG, "vde1_base_lat_cken_eng", "vdec_ck", 8),
	GATE_VDE1_3(CLK_VDE1_BASE_LARB1_CKEN, "vde1_base_larb1_cken", "vdec_ck", 0),
};

static const struct mtk_clk_desc vde1_base_mcd = {
	.clks = vde1_base_clks,
	.num_clks = CLK_VDE1_BASE_NR_CLK,
	/* 已作为 scpsys 的 vde0-0 子系统时钟提供方，不再挂载 power-domains */
	.need_runtime_pm = false,
};

/* vdec_gcon_base (0x1602f000) */
static const struct mtk_gate_regs vde2_0_cg_regs = {
	.set_ofs = 0x0,
	.clr_ofs = 0x4,
	.sta_ofs = 0x0,
};

static const struct mtk_gate_regs vde2_1_cg_regs = {
	.set_ofs = 0x200,
	.clr_ofs = 0x204,
	.sta_ofs = 0x200,
};

static const struct mtk_gate_regs vde2_2_cg_regs = {
	.set_ofs = 0x8,
	.clr_ofs = 0xc,
	.sta_ofs = 0x8,
};

#define GATE_VDE2_0(_id, _name, _parent, _shift) {		\
	.id = _id,						\
	.name = _name,						\
	.parent_name = _parent,					\
	.regs = &vde2_0_cg_regs,				\
	.shift = _shift,					\
	.ops = &mtk_clk_gate_ops_setclr_inv,			\
}

#define GATE_VDE2_1(_id, _name, _parent, _shift) {		\
	.id = _id,						\
	.name = _name,						\
	.parent_name = _parent,					\
	.regs = &vde2_1_cg_regs,				\
	.shift = _shift,					\
	.ops = &mtk_clk_gate_ops_setclr_inv,			\
}

#define GATE_VDE2_2(_id, _name, _parent, _shift) {		\
	.id = _id,						\
	.name = _name,						\
	.parent_name = _parent,					\
	.regs = &vde2_2_cg_regs,				\
	.shift = _shift,					\
	.ops = &mtk_clk_gate_ops_setclr_inv,			\
}

static const struct mtk_gate vde2_base_clks[] = {
	GATE_VDE2_0(CLK_VDE2_BASE_VDEC_CKEN, "vde2_base_vdec_cken", "vdec_ck", 0),
	GATE_VDE2_0(CLK_VDE2_BASE_VDEC_ACTIVE, "vde2_base_vdec_active", "vdec_ck", 4),
	GATE_VDE2_0(CLK_VDE2_BASE_VDEC_CKEN_ENG, "vde2_base_vdec_cken_eng", "vdec_ck", 8),
	GATE_VDE2_1(CLK_VDE2_BASE_LAT_CKEN, "vde2_base_lat_cken", "vdec_ck", 0),
	GATE_VDE2_1(CLK_VDE2_BASE_LAT_ACTIVE, "vde2_base_lat_active", "vdec_ck", 4),
	GATE_VDE2_1(CLK_VDE2_BASE_LAT_CKEN_ENG, "vde2_base_lat_cken_eng", "vdec_ck", 8),
	GATE_VDE2_2(CLK_VDE2_BASE_LARB1_CKEN, "vde2_base_larb1_cken", "vdec_ck", 0),
};

static const struct mtk_clk_desc vde2_base_mcd = {
	.clks = vde2_base_clks,
	.num_clks = CLK_VDE2_BASE_NR_CLK,
	/* 已作为 scpsys 的 vde1-0 子系统时钟提供方，不再挂载 power-domains */
	.need_runtime_pm = false,
};

/* venc_gcon (0x17000000) & venc_gcon_core1 (0x17800000) */
static const struct mtk_gate_regs ven1_cg_regs = {
	.set_ofs = 0x4,
	.clr_ofs = 0x8,
	.sta_ofs = 0x0,
};

#define GATE_VEN1(_id, _name, _parent, _shift) {		\
	.id = _id,						\
	.name = _name,						\
	.parent_name = _parent,					\
	.regs = &ven1_cg_regs,				\
	.shift = _shift,					\
	.ops = &mtk_clk_gate_ops_setclr_inv,			\
}

static const struct mtk_gate ven1_clks[] = {
	GATE_VEN1(CLK_VEN1_CKE0_LARB, "ven1_cke0_larb", "venc_ck", 0),
	GATE_VEN1(CLK_VEN1_CKE1_VENC, "ven1_cke1_venc", "venc_ck", 4),
	GATE_VEN1(CLK_VEN1_CKE2_JPGENC, "ven1_cke2_jpgenc", "venc_ck", 8),
	GATE_VEN1(CLK_VEN1_CKE3_JPGDEC, "ven1_cke3_jpgdec", "venc_ck", 12),
	GATE_VEN1(CLK_VEN1_CKE4_JPGDEC_C1, "ven1_cke4_jpgdec_c1", "venc_ck", 16),
	GATE_VEN1(CLK_VEN1_CKE5_GALS, "ven1_cke5_gals", "venc_ck", 28),
	GATE_VEN1(CLK_VEN1_CKE6_GALS_SRAM, "ven1_cke6_gals_sram", "venc_ck", 31),
};

static const struct mtk_clk_desc ven1_mcd = {
	.clks = ven1_clks,
	.num_clks = CLK_VEN1_NR_CLK,
	.need_runtime_pm = true,
};

static const struct mtk_gate ven1_core1_clks[] = {
	GATE_VEN1(CLK_VEN1_CORE1_CKE0_LARB, "ven1_core1_cke0_larb", "venc_ck", 0),
	GATE_VEN1(CLK_VEN1_CORE1_CKE1_VENC, "ven1_core1_cke1_venc", "venc_ck", 4),
	GATE_VEN1(CLK_VEN1_CORE1_CKE2_JPGENC, "ven1_core1_cke2_jpgenc", "venc_ck", 8),
	GATE_VEN1(CLK_VEN1_CORE1_CKE3_JPGDEC, "ven1_core1_cke3_jpgdec", "venc_ck", 12),
	GATE_VEN1(CLK_VEN1_CORE1_CKE4_JPGDEC_C1, "ven1_core1_cke4_jpgdec_c1", "venc_ck", 16),
	GATE_VEN1(CLK_VEN1_CORE1_CKE5_GALS, "ven1_core1_cke5_gals", "venc_ck", 28),
	GATE_VEN1(CLK_VEN1_CORE1_CKE6_GALS_SRAM, "ven1_core1_cke6_gals_sram", "venc_ck", 31),
};

static const struct mtk_clk_desc ven1_core1_mcd = {
	.clks = ven1_core1_clks,
	.num_clks = CLK_VEN1_CORE1_NR_CLK,
	.need_runtime_pm = true,
};

static const struct of_device_id of_match_clk_mt6983_vcodec[] = {
	{ .compatible = "mediatek,mt6983-vdec_soc_gcon_base", .data = &vde1_base_mcd },
	{ .compatible = "mediatek,mt6983-vdec_gcon_base", .data = &vde2_base_mcd },
	{ .compatible = "mediatek,mt6983-venc_gcon", .data = &ven1_mcd },
	{ .compatible = "mediatek,mt6983-venc_gcon_core1", .data = &ven1_core1_mcd },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, of_match_clk_mt6983_vcodec);

static struct platform_driver clk_mt6983_vcodec_drv = {
	.probe = mtk_clk_simple_probe,
	.remove = mtk_clk_simple_remove,
	.driver = {
		.name = "clk-mt6983-vcodec",
		.of_match_table = of_match_clk_mt6983_vcodec,
	},
};
static int __init clk_mt6983_vcodec_init(void)
{
	return platform_driver_register(&clk_mt6983_vcodec_drv);
}

static void __exit clk_mt6983_vcodec_exit(void)
{
	platform_driver_unregister(&clk_mt6983_vcodec_drv);
}

arch_initcall(clk_mt6983_vcodec_init);
module_exit(clk_mt6983_vcodec_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("MediaTek MT6983 VDEC/VENC clock controller driver");
