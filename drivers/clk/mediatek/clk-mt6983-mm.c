// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2021 MediaTek Inc.
 * Author: Owen Chen <owen.chen@mediatek.com>
 *
 * MediaTek MT6983 MMINFRA and DISPSYS0/DISPSYS1 gate clocks driver.
 */

#include <linux/clk-provider.h>
#include <linux/mod_devicetable.h>
#include <linux/platform_device.h>

#include <dt-bindings/clock/mt6983-clk.h>

#include "clk-gate.h"
#include "clk-mtk.h"

static const struct mtk_gate_regs mm_cg0_regs = {
	.set_ofs = 0x104,
	.clr_ofs = 0x108,
	.sta_ofs = 0x100,
};

static const struct mtk_gate_regs mm_cg1_regs = {
	.set_ofs = 0x114,
	.clr_ofs = 0x118,
	.sta_ofs = 0x110,
};

static const struct mtk_gate_regs mm_cg2_regs = {
	.set_ofs = 0x1a4,
	.clr_ofs = 0x1a8,
	.sta_ofs = 0x1a0,
};

#define GATE_MMINFRA(_id, _name, _parent, _regs, _shift) \
	GATE_MTK(_id, _name, _parent, _regs, _shift, &mtk_clk_gate_ops_setclr)

#define GATE_DISP_MM(_id, _name, _parent, _regs, _shift) \
	GATE_MTK(_id, _name, _parent, _regs, _shift, &mtk_clk_gate_ops_setclr)

static const struct mtk_gate mminfra_config_clks[] = {
	GATE_MMINFRA(CLK_MMINFRA_CONFIG_GCE_D, "mminfra_config_gce_d", "fmminfra_ck", &mm_cg0_regs, 0),
	GATE_MMINFRA(CLK_MMINFRA_CONFIG_GCE_M, "mminfra_config_gce_m", "fmminfra_ck", &mm_cg0_regs, 1),
	GATE_MMINFRA(CLK_MMINFRA_CONFIG_SMI, "mminfra_config__smi", "fmminfra_ck", &mm_cg0_regs, 2),
	GATE_MMINFRA(CLK_MMINFRA_CONFIG_GCE_26M, "mminfra_config_gce_26m", "fmminfra_ck", &mm_cg1_regs, 17),
};

static const struct mtk_gate dispsys_config_clks[] = {
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_MUTEX, "dispsys_config_disp_mutex", "disp0_ck", &mm_cg0_regs, 0),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_OVL0, "dispsys_config_disp_ovl0", "disp0_ck", &mm_cg0_regs, 1),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_MERGE0, "dispsys_config_disp_merge0", "disp0_ck", &mm_cg0_regs, 2),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_FAKE_ENG0, "dispsys_config_disp_fake_eng0", "disp0_ck", &mm_cg0_regs, 3),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_INLINEROT, "dispsys_config_inlinerot", "disp0_ck", &mm_cg0_regs, 4),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_WDMA0, "dispsys_config_disp_wdma0", "disp0_ck", &mm_cg0_regs, 5),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_FAKE_ENG1, "dispsys_config_disp_fake_eng1", "disp0_ck", &mm_cg0_regs, 6),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_DPI0, "dispsys_config_disp_dpi0", "disp0_ck", &mm_cg0_regs, 7),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_OVL0_2L_NWCG, "dispsys_config_disp_ovl0_2l_nwcg", "disp0_ck", &mm_cg0_regs, 8),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_RDMA0, "dispsys_config_disp_rdma0", "disp0_ck", &mm_cg0_regs, 9),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_RDMA1, "dispsys_config_disp_rdma1", "disp0_ck", &mm_cg0_regs, 10),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_DLI_ASYNC0, "dispsys_config_disp_dli_async0", "disp0_ck", &mm_cg0_regs, 11),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_DLI_ASYNC1, "dispsys_config_disp_dli_async1", "disp0_ck", &mm_cg0_regs, 12),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_DLI_ASYNC2, "dispsys_config_disp_dli_async2", "disp0_ck", &mm_cg0_regs, 13),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_DLO_ASYNC0, "dispsys_config_disp_dlo_async0", "disp0_ck", &mm_cg0_regs, 14),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_DLO_ASYNC1, "dispsys_config_disp_dlo_async1", "disp0_ck", &mm_cg0_regs, 15),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_DLO_ASYNC2, "dispsys_config_disp_dlo_async2", "disp0_ck", &mm_cg0_regs, 16),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_RSZ0, "dispsys_config_disp_rsz0", "disp0_ck", &mm_cg0_regs, 17),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_COLOR0, "dispsys_config_disp_color0", "disp0_ck", &mm_cg0_regs, 18),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_CCORR0, "dispsys_config_disp_ccorr0", "disp0_ck", &mm_cg0_regs, 19),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_CCORR1, "dispsys_config_disp_ccorr1", "disp0_ck", &mm_cg0_regs, 20),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_AAL0, "dispsys_config_disp_aal0", "disp0_ck", &mm_cg0_regs, 21),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_GAMMA0, "dispsys_config_disp_gamma0", "disp0_ck", &mm_cg0_regs, 22),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_POSTMASK0, "dispsys_config_disp_postmask0", "disp0_ck", &mm_cg0_regs, 23),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_DITHER0, "dispsys_config_disp_dither0", "disp0_ck", &mm_cg0_regs, 24),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_CM0, "dispsys_config_disp_cm0", "disp0_ck", &mm_cg0_regs, 25),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_SPR0, "dispsys_config_disp_spr0", "disp0_ck", &mm_cg0_regs, 26),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_DSC_WRAP0, "dispsys_config_disp_dsc_wrap0", "disp0_ck", &mm_cg0_regs, 27),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_DSI0, "dispsys_config_disp_dsi0", "disp0_ck", &mm_cg0_regs, 29),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_UFBC_WDMA0, "dispsys_config_disp_ufbc_wdma0", "disp0_ck", &mm_cg0_regs, 30),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_WDMA1, "dispsys_config_disp_wdma1", "disp0_ck", &mm_cg0_regs, 31),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_DP_INTF0, "dispsys_config_disp_dp_intf0", "disp0_ck", &mm_cg1_regs, 0),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_APB_BUS, "dispsys_config_apb_bus", "disp0_ck", &mm_cg1_regs, 1),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_TDSHP0, "dispsys_config_disp_tdshp0", "disp0_ck", &mm_cg1_regs, 2),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_C3D0, "dispsys_config_disp_c3d0", "disp0_ck", &mm_cg1_regs, 3),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_Y2R0, "dispsys_config_disp_y2r0", "disp0_ck", &mm_cg1_regs, 4),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_MDP_AAL0, "dispsys_config_disp_mdp_aal0", "disp0_ck", &mm_cg1_regs, 5),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_CHIST0, "dispsys_config_disp_chist0", "disp0_ck", &mm_cg1_regs, 6),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_CHIST1, "dispsys_config_disp_chist1", "disp0_ck", &mm_cg1_regs, 7),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_OVL0_2L, "dispsys_config_disp_ovl0_2l", "disp0_ck", &mm_cg1_regs, 8),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_DLI_ASYNC3, "dispsys_config_disp_dli_async3", "disp0_ck", &mm_cg1_regs, 9),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_DLO_ASYNC3, "dispsys_config_disp_dlo_async3", "disp0_ck", &mm_cg1_regs, 10),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_OVL1_2L, "dispsys_config_disp_ovl1_2l", "disp0_ck", &mm_cg1_regs, 12),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DISP_OVL1_2L_NWCG, "dispsys_config_disp_ovl1_2l_nwcg", "disp0_ck", &mm_cg1_regs, 16),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_SMI_SUB_COMM, "dispsys_config_smi_sub_comm", "disp0_ck", &mm_cg1_regs, 20),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DSI_CLK, "dispsys_config_dsi_clk", "disp0_ck", &mm_cg2_regs, 0),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_DP_CLK, "dispsys_config_dp_clk", "disp0_ck", &mm_cg2_regs, 1),
	GATE_DISP_MM(CLK_DISPSYS_CONFIG_26M_CLK, "dispsys_config_26m_clk", "disp0_ck", &mm_cg2_regs, 11),
};

static const struct mtk_gate dispsys1_config_clks[] = {
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_MUTEX, "dispsys1_config_disp_mutex", "disp1_ck", &mm_cg0_regs, 0),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_OVL0, "dispsys1_config_disp_ovl0", "disp1_ck", &mm_cg0_regs, 1),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_MERGE0, "dispsys1_config_disp_merge0", "disp1_ck", &mm_cg0_regs, 2),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_FAKE_ENG0, "dispsys1_config_disp_fake_eng0", "disp1_ck", &mm_cg0_regs, 3),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_INLINEROT, "dispsys1_config_inlinerot", "disp1_ck", &mm_cg0_regs, 4),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_WDMA0, "dispsys1_config_disp_wdma0", "disp1_ck", &mm_cg0_regs, 5),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_FAKE_ENG1, "dispsys1_config_disp_fake_eng1", "disp1_ck", &mm_cg0_regs, 6),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_DPI0, "dispsys1_config_disp_dpi0", "disp1_ck", &mm_cg0_regs, 7),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_OVL0_2L_NWCG, "dispsys1_config_disp_ovl0_2l_nwcg", "disp1_ck", &mm_cg0_regs, 8),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_RDMA0, "dispsys1_config_disp_rdma0", "disp1_ck", &mm_cg0_regs, 9),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_RDMA1, "dispsys1_config_disp_rdma1", "disp1_ck", &mm_cg0_regs, 10),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_DLI_ASYNC0, "dispsys1_config_disp_dli_async0", "disp1_ck", &mm_cg0_regs, 11),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_DLI_ASYNC1, "dispsys1_config_disp_dli_async1", "disp1_ck", &mm_cg0_regs, 12),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_DLI_ASYNC2, "dispsys1_config_disp_dli_async2", "disp1_ck", &mm_cg0_regs, 13),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_DLO_ASYNC0, "dispsys1_config_disp_dlo_async0", "disp1_ck", &mm_cg0_regs, 14),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_DLO_ASYNC1, "dispsys1_config_disp_dlo_async1", "disp1_ck", &mm_cg0_regs, 15),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_DLO_ASYNC2, "dispsys1_config_disp_dlo_async2", "disp1_ck", &mm_cg0_regs, 16),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_RSZ0, "dispsys1_config_disp_rsz0", "disp1_ck", &mm_cg0_regs, 17),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_COLOR0, "dispsys1_config_disp_color0", "disp1_ck", &mm_cg0_regs, 18),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_CCORR0, "dispsys1_config_disp_ccorr0", "disp1_ck", &mm_cg0_regs, 19),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_CCORR1, "dispsys1_config_disp_ccorr1", "disp1_ck", &mm_cg0_regs, 20),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_AAL0, "dispsys1_config_disp_aal0", "disp1_ck", &mm_cg0_regs, 21),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_GAMMA0, "dispsys1_config_disp_gamma0", "disp1_ck", &mm_cg0_regs, 22),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_POSTMASK0, "dispsys1_config_disp_postmask0", "disp1_ck", &mm_cg0_regs, 23),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_DITHER0, "dispsys1_config_disp_dither0", "disp1_ck", &mm_cg0_regs, 24),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_CM0, "dispsys1_config_disp_cm0", "disp1_ck", &mm_cg0_regs, 25),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_SPR0, "dispsys1_config_disp_spr0", "disp1_ck", &mm_cg0_regs, 26),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_DSC_WRAP0, "dispsys1_config_disp_dsc_wrap0", "disp1_ck", &mm_cg0_regs, 27),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_DSI0, "dispsys1_config_disp_dsi0", "disp1_ck", &mm_cg0_regs, 29),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_UFBC_WDMA0, "dispsys1_config_disp_ufbc_wdma0", "disp1_ck", &mm_cg0_regs, 30),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_WDMA1, "dispsys1_config_disp_wdma1", "disp1_ck", &mm_cg0_regs, 31),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_DP_INTF0, "dispsys1_config_disp_dp_intf0", "disp1_ck", &mm_cg1_regs, 0),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_APB_BUS, "dispsys1_config_apb_bus", "disp1_ck", &mm_cg1_regs, 1),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_TDSHP0, "dispsys1_config_disp_tdshp0", "disp1_ck", &mm_cg1_regs, 2),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_C3D0, "dispsys1_config_disp_c3d0", "disp1_ck", &mm_cg1_regs, 3),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_Y2R0, "dispsys1_config_disp_y2r0", "disp1_ck", &mm_cg1_regs, 4),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_MDP_AAL0, "dispsys1_config_disp_mdp_aal0", "disp1_ck", &mm_cg1_regs, 5),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_CHIST0, "dispsys1_config_disp_chist0", "disp1_ck", &mm_cg1_regs, 6),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_CHIST1, "dispsys1_config_disp_chist1", "disp1_ck", &mm_cg1_regs, 7),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_OVL0_2L, "dispsys1_config_disp_ovl0_2l", "disp1_ck", &mm_cg1_regs, 8),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_DLI_ASYNC3, "dispsys1_config_disp_dli_async3", "disp1_ck", &mm_cg1_regs, 9),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_DLO_ASYNC3, "dispsys1_config_disp_dlo_async3", "disp1_ck", &mm_cg1_regs, 10),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_OVL1_2L, "dispsys1_config_disp_ovl1_2l", "disp1_ck", &mm_cg1_regs, 12),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DISP_OVL1_2L_NWCG, "dispsys1_config_disp_ovl1_2l_nwcg", "disp1_ck", &mm_cg1_regs, 16),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_SMI_SUB_COMM, "dispsys1_config_smi_sub_comm", "disp1_ck", &mm_cg1_regs, 20),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DSI_CLK, "dispsys1_config_dsi_clk", "disp1_ck", &mm_cg2_regs, 0),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_DP_CLK, "dispsys1_config_dp_clk", "disp1_ck", &mm_cg2_regs, 1),
	GATE_DISP_MM(CLK_DISPSYS1_CONFIG_26M_CLK, "dispsys1_config_26m_clk", "disp1_ck", &mm_cg2_regs, 11),
};

static const struct mtk_clk_desc mminfra_config_desc = {
	.clks = mminfra_config_clks,
	.num_clks = ARRAY_SIZE(mminfra_config_clks),
};

static const struct mtk_clk_desc dispsys_config_desc = {
	.clks = dispsys_config_clks,
	.num_clks = ARRAY_SIZE(dispsys_config_clks),
};

static const struct mtk_clk_desc dispsys1_config_desc = {
	.clks = dispsys1_config_clks,
	.num_clks = ARRAY_SIZE(dispsys1_config_clks),
};

static const struct of_device_id of_match_clk_mt6983_mm[] = {
	{ .compatible = "mediatek,mt6983-mminfra_config", .data = &mminfra_config_desc },
	{ .compatible = "mediatek,mt6983-dispsys_config", .data = &dispsys_config_desc },
	{ .compatible = "mediatek,mt6983-dispsys1_config", .data = &dispsys1_config_desc },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, of_match_clk_mt6983_mm);

static struct platform_driver clk_mt6983_mm_drv = {
	.probe = mtk_clk_simple_probe,
	.remove = mtk_clk_simple_remove,
	.driver = {
		.name = "clk-mt6983-mm",
		.of_match_table = of_match_clk_mt6983_mm,
	},
};

static int __init clk_mt6983_mm_init(void)
{
	return platform_driver_register(&clk_mt6983_mm_drv);
}

static void __exit clk_mt6983_mm_exit(void)
{
	platform_driver_unregister(&clk_mt6983_mm_drv);
}

arch_initcall(clk_mt6983_mm_init);
module_exit(clk_mt6983_mm_exit);

MODULE_DESCRIPTION("MediaTek MT6983 MMINFRA and DISPSYS clocks driver");
MODULE_LICENSE("GPL");
