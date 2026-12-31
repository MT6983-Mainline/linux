// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2021 MediaTek Inc.
 *
 * MT6983 (Dimensity 9000) AFE 音频子系统门控时钟驱动
 * 移植自 xiaomi-daumier-s-oss clk-mt6983-adsp_grp.c，适配 Linux 7.3 mtk_clk_simple_probe。
 */
#include <linux/clk-provider.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/platform_device.h>

#include <dt-bindings/clock/mt6983-clk.h>

#include "clk-gate.h"
#include "clk-mtk.h"

static const struct mtk_gate_regs afe0_cg_regs = {
	.set_ofs = 0x0,
	.clr_ofs = 0x0,
	.sta_ofs = 0x0,
};

static const struct mtk_gate_regs afe1_cg_regs = {
	.set_ofs = 0x4,
	.clr_ofs = 0x4,
	.sta_ofs = 0x4,
};

static const struct mtk_gate_regs afe2_cg_regs = {
	.set_ofs = 0x8,
	.clr_ofs = 0x8,
	.sta_ofs = 0x8,
};

#define GATE_AFE0(_id, _name, _parent, _shift) {	\
		.id = _id,				\
		.name = _name,				\
		.parent_name = _parent,			\
		.regs = &afe0_cg_regs,			\
		.shift = _shift,			\
		.ops = &mtk_clk_gate_ops_no_setclr,	\
	}

#define GATE_AFE1(_id, _name, _parent, _shift) {	\
		.id = _id,				\
		.name = _name,				\
		.parent_name = _parent,			\
		.regs = &afe1_cg_regs,			\
		.shift = _shift,			\
		.ops = &mtk_clk_gate_ops_no_setclr,	\
	}

#define GATE_AFE2(_id, _name, _parent, _shift) {	\
		.id = _id,				\
		.name = _name,				\
		.parent_name = _parent,			\
		.regs = &afe2_cg_regs,			\
		.shift = _shift,			\
		.ops = &mtk_clk_gate_ops_no_setclr,	\
	}

static const struct mtk_gate afe_clks[] = {
	/* AFE0: AUDIO_TOP_CON0 */
	GATE_AFE0(CLK_AFE_AFE, "afe_afe", "audio_ck", 2),
	GATE_AFE0(CLK_AFE_22M, "afe_22m", "aud_engen1_ck", 8),
	GATE_AFE0(CLK_AFE_24M, "afe_24m", "aud_engen2_ck", 9),
	GATE_AFE0(CLK_AFE_APLL2_TUNER, "afe_apll2_tuner", "aud_engen2_ck", 18),
	GATE_AFE0(CLK_AFE_APLL_TUNER, "afe_apll_tuner", "aud_engen1_ck", 19),
	GATE_AFE0(CLK_AFE_TDM, "afe_tdm_ck", "aud_1_ck", 20),
	GATE_AFE0(CLK_AFE_ADC, "afe_adc", "audio_ck", 24),
	GATE_AFE0(CLK_AFE_DAC, "afe_dac", "audio_ck", 25),
	GATE_AFE0(CLK_AFE_DAC_PREDIS, "afe_dac_predis", "audio_ck", 26),
	GATE_AFE0(CLK_AFE_TML, "afe_tml", "audio_ck", 27),
	GATE_AFE0(CLK_AFE_NLE, "afe_nle", "audio_ck", 28),
	/* AFE1: AUDIO_TOP_CON1 */
	GATE_AFE1(CLK_AFE_GENERAL3_ASRC, "afe_general3_asrc", "audio_ck", 11),
	GATE_AFE1(CLK_AFE_CONNSYS_I2S_ASRC, "afe_connsys_i2s_asrc", "audio_ck", 12),
	GATE_AFE1(CLK_AFE_GENERAL1_ASRC, "afe_general1_asrc", "audio_ck", 13),
	GATE_AFE1(CLK_AFE_GENERAL2_ASRC, "afe_general2_asrc", "audio_ck", 14),
	GATE_AFE1(CLK_AFE_DAC_HIRES, "afe_dac_hires", "audio_h_ck", 15),
	GATE_AFE1(CLK_AFE_ADC_HIRES, "afe_adc_hires", "audio_h_ck", 16),
	GATE_AFE1(CLK_AFE_ADC_HIRES_TML, "afe_adc_hires_tml", "audio_h_ck", 17),
	GATE_AFE1(CLK_AFE_ADDA6_ADC, "afe_adda6_adc", "audio_ck", 20),
	GATE_AFE1(CLK_AFE_ADDA6_ADC_HIRES, "afe_adda6_adc_hires", "audio_h_ck", 21),
	GATE_AFE1(CLK_AFE_ADDA7_ADC, "afe_adda7_adc", "audio_ck", 22),
	GATE_AFE1(CLK_AFE_ADDA7_ADC_HIRES, "afe_adda7_adc_hires", "audio_h_ck", 23),
	GATE_AFE1(CLK_AFE_3RD_DAC, "afe_3rd_dac", "audio_ck", 28),
	GATE_AFE1(CLK_AFE_3RD_DAC_PREDIS, "afe_3rd_dac_predis", "audio_ck", 29),
	GATE_AFE1(CLK_AFE_3RD_DAC_TML, "afe_3rd_dac_tml", "audio_ck", 30),
	GATE_AFE1(CLK_AFE_3RD_DAC_HIRES, "afe_3rd_dac_hires", "audio_h_ck", 31),
	/* AFE2: AUDIO_TOP_CON2 */
	GATE_AFE2(CLK_AFE_I2S5_BCLK, "afe_i2s5_bclk", "audio_ck", 0),
	GATE_AFE2(CLK_AFE_I2S6_BCLK, "afe_i2s6_bclk", "audio_ck", 1),
	GATE_AFE2(CLK_AFE_I2S7_BCLK, "afe_i2s7_bclk", "audio_ck", 2),
	GATE_AFE2(CLK_AFE_I2S8_BCLK, "afe_i2s8_bclk", "audio_ck", 3),
	GATE_AFE2(CLK_AFE_I2S9_BCLK, "afe_i2s9_bclk", "audio_ck", 4),
	GATE_AFE2(CLK_AFE_ETDM_IN0_BCLK, "afe_etdm_in0_bclk", "audio_ck", 5),
	GATE_AFE2(CLK_AFE_ETDM_OUT0_BCLK, "afe_etdm_out0_bclk", "audio_ck", 6),
	GATE_AFE2(CLK_AFE_I2S1_BCLK, "afe_i2s1_bclk", "audio_ck", 7),
	GATE_AFE2(CLK_AFE_I2S2_BCLK, "afe_i2s2_bclk", "audio_ck", 8),
	GATE_AFE2(CLK_AFE_I2S3_BCLK, "afe_i2s3_bclk", "audio_ck", 9),
	GATE_AFE2(CLK_AFE_I2S4_BCLK, "afe_i2s4_bclk", "audio_ck", 10),
	GATE_AFE2(CLK_AFE_ETDM_IN1_BCLK, "afe_etdm_in1_bclk", "audio_ck", 23),
	GATE_AFE2(CLK_AFE_ETDM_OUT1_BCLK, "afe_etdm_out1_bclk", "audio_ck", 24),
};

static const struct mtk_clk_desc afe_desc = {
	.clks = afe_clks,
	.num_clks = CLK_AFE_NR_CLK,
	.need_runtime_pm = true,
};

static const struct of_device_id of_match_clk_mt6983_afe[] = {
	{ .compatible = "mediatek,mt6983-afe", .data = &afe_desc },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, of_match_clk_mt6983_afe);

static struct platform_driver clk_mt6983_afe_drv = {
	.probe = mtk_clk_simple_probe,
	.remove = mtk_clk_simple_remove,
	.driver = {
		.name = "clk-mt6983-afe",
		.of_match_table = of_match_clk_mt6983_afe,
	},
};
module_platform_driver(clk_mt6983_afe_drv);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("MediaTek MT6983 AFE clock controller driver");
