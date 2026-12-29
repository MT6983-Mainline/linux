// SPDX-License-Identifier: GPL-2.0
/*
 * MediaTek MT6983 PWM_V2 红外发射驱动（IR Blaster）。
 *
 * 基于 MT6983 pwm@11008000 硬件通道 3（GPIO37 FUNC6 = PWM_3）的
 * PWM_MODE_MEMORY DMA 模式输出任意载波与占空比的原始脉冲/间隔序列，
 * 对上注册标准 Linux RC / LIRC 设备节点（/dev/lirc0）。
 *
 * 空闲时切换回 GPIO37 output-low 并关闭 vio28 稳压器与时钟以保护红外 LED。
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/pinctrl/consumer.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>
#include <media/rc-core.h>

#define DRIVER_NAME		"mtk-irtx-pwm"
#define DEVICE_NAME		"MT6983 PWM IR Transmitter"

/* 26 MHz 晶振时钟源 */
#define IRTX_PWM_CLK_HZ		26000000U

/* PWM_V2 全局寄存器偏移 */
#define PWM_ENABLE		0x0000
#define PWM_INT_STATUS_V2	0x000c
#define PWM_INT_ACK_V2		0x0014
#define PWM_EN_STATUS_V2	0x001c

/* PWM_V2 通道基址与步长（PWM1..PWM6: 0x80, 0xc0, 0x100, 0x140...） */
#define PWM_V2_CH_BASE		0x0080
#define PWM_V2_CH_STRIDE	0x0040

/* 通道内寄存器偏移 */
#define PWM_CON			0x00
#define PWM_HDURATION		0x04
#define PWM_LDURATION		0x08
#define PWM_GDURATION		0x0c
#define PWM_BUF0_BASE_ADDR	0x10
#define PWM_BUF0_SIZE		0x14
#define PWM_WAVE_NUM		0x28
#define PWM_SEND_WAVENUM	0x34
#define PWM_BUF_BASE_ADDR2	0x3c

/* PWM_CON 控制位 */
#define PWM_CON_CLKDIV_SHIFT		0
#define PWM_CON_CLKSEL_BIT		BIT(3)
#define PWM_CON_CLKSEL_OLD_BIT		BIT(4)
#define PWM_CON_SRCSEL_MEMORY_BIT	BIT(5)
#define PWM_CON_MODE_RAND_BIT		BIT(6)
#define PWM_CON_IDLE_VALUE_BIT		BIT(7)
#define PWM_CON_GUARD_VALUE_BIT		BIT(8)
#define PWM_CON_STOP_BITS_SHIFT		9
#define PWM_CON_STOP_BITS_MASK		GENMASK(13, 9)
#define PWM_CON_OLD_MODE_BIT		BIT(15)

/* 硬件 BUF0_SIZE 为 16 位 word 计数上限 */
#define IRTX_MAX_WORDS			65535U
#define IRTX_MIN_CARRIER_HZ		10000U
#define IRTX_MAX_CARRIER_HZ		600000U
#define IRTX_DEFAULT_CARRIER_HZ		38000U
#define IRTX_DEFAULT_DUTY_PCT		33U

#define IRTX_NUM_CLOCKS			6

static const char *const mtk_irtx_clk_names[IRTX_NUM_CLOCKS] = {
	"hclk",
	"bclk",
	"fbclk1",
	"fbclk2",
	"fbclk3",
	"fbclk4",
};

struct mtk_irtx_pwm {
	struct device *dev;
	struct rc_dev *rcdev;
	void __iomem *base;
	struct regmap *pericfg_ao;
	struct clk *clks[IRTX_NUM_CLOCKS];
	struct regulator *vio28;
	struct pinctrl *pinctrl;
	struct pinctrl_state *pin_default;
	struct pinctrl_state *pin_active;
	struct mutex lock;

	u32 pwm_ch;
	u32 topclk_reg;
	u32 bclk_sw_off;
	u32 ch_bclk_sw_off;
	u32 pwm_data_invert;
	u32 carrier;
	u32 duty_cycle;
};

static inline void __iomem *mtk_irtx_ch_base(struct mtk_irtx_pwm *ir)
{
	return ir->base + PWM_V2_CH_BASE + (size_t)ir->pwm_ch * PWM_V2_CH_STRIDE;
}

static void mtk_irtx_clks_disable(struct mtk_irtx_pwm *ir, int enabled_cnt)
{
	int i;

	for (i = enabled_cnt - 1; i >= 0; i--) {
		if (ir->clks[i])
			clk_disable_unprepare(ir->clks[i]);
	}
}

static int mtk_irtx_clks_enable(struct mtk_irtx_pwm *ir)
{
	int i, ret;

	/* MT6983 存在 pwm-clk-all-on-off 勘误，发送前统一开启全部 6 路时钟 */
	for (i = 0; i < IRTX_NUM_CLOCKS; i++) {
		if (!ir->clks[i])
			continue;
		ret = clk_prepare_enable(ir->clks[i]);
		if (ret) {
			mtk_irtx_clks_disable(ir, i);
			return ret;
		}
	}
	return 0;
}

static void mtk_irtx_select_duty_ratio(u32 duty_pct, u32 *slots, u32 *high_slots)
{
	if (duty_pct <= 28) {
		*slots = 4;
		*high_slots = 1;
	} else if (duty_pct <= 41) {
		*slots = 3;
		*high_slots = 1;
	} else if (duty_pct <= 58) {
		*slots = 2;
		*high_slots = 1;
	} else if (duty_pct <= 71) {
		*slots = 3;
		*high_slots = 2;
	} else {
		*slots = 4;
		*high_slots = 3;
	}
}

static int mtk_irtx_pwm_tx(struct rc_dev *rcdev, unsigned int *txbuf,
			   unsigned int count)
{
	struct mtk_irtx_pwm *ir = rcdev->priv;
	void __iomem *ch = mtk_irtx_ch_base(ir);
	u32 slots, high_slots, slot_ticks, dur;
	u64 total_bits = 0, total_us = 0;
	u32 word_cnt, last_bit;
	size_t alloc_bytes;
	u32 *wave_vir = NULL;
	dma_addr_t wave_phy = 0;
	u64 bit_pos = 0;
	u32 reg_con, en_val, send_wavenum = 0, en_status = 0, int_status = 0;
	bool reg_enabled = false;
	bool clk_enabled = false;
	bool pin_active = false;
	unsigned int i;
	int wait_loops;
	int ret;

	if (!count)
		return 0;

	mutex_lock(&ir->lock);

	mtk_irtx_select_duty_ratio(ir->duty_cycle, &slots, &high_slots);

	/* 每个时间片占用的 26 MHz 时钟周期数（硬件要求 HDURATION/LDURATION 至少 1，即 ticks >= 2） */
	slot_ticks = DIV_ROUND_CLOSEST(IRTX_PWM_CLK_HZ, ir->carrier * slots);
	if (slot_ticks < 2) {
		/* 高载波下回退到 2 分频时间片 */
		slots = 2;
		high_slots = 1;
		slot_ticks = DIV_ROUND_CLOSEST(IRTX_PWM_CLK_HZ, ir->carrier * slots);
	}
	if (slot_ticks < 2) {
		ret = -EINVAL;
		goto out_unlock;
	}
	dur = slot_ticks - 1;
	if (dur > 0xffffU)
		dur = 0xffffU;

	/* 预计算所需总 bit 数与总时长（us） */
	for (i = 0; i < count; i++) {
		u64 cycles;

		if (!txbuf[i])
			continue;
		cycles = DIV_ROUND_CLOSEST_ULL((u64)txbuf[i] * ir->carrier, 1000000ULL);
		if (!cycles)
			cycles = 1;
		total_bits += cycles * slots;
		total_us += txbuf[i];
	}

	if (!total_bits) {
		ret = count;
		goto out_unlock;
	}

	word_cnt = (u32)DIV_ROUND_UP_ULL(total_bits, 32ULL);
	if (word_cnt == 0 || word_cnt > IRTX_MAX_WORDS) {
		dev_err(ir->dev, "waveform too long: %u words (max %u)\n",
			word_cnt, IRTX_MAX_WORDS);
		ret = -EINVAL;
		goto out_unlock;
	}

	last_bit = (u32)((total_bits - 1) & 31U);
	alloc_bytes = ALIGN((size_t)word_cnt * sizeof(u32), 64);

	wave_vir = dma_alloc_coherent(ir->dev, alloc_bytes, &wave_phy, GFP_KERNEL);
	if (!wave_vir) {
		ret = -ENOMEM;
		goto out_unlock;
	}

	memset(wave_vir, ir->pwm_data_invert ? 0xff : 0x00, alloc_bytes);

	/* 完整编码全部 count 个元素：偶数下标为 pulse（载波），奇数下标为 space（间隔） */
	for (i = 0; i < count; i++) {
		u64 cycles, c;
		u32 s;
		bool is_pulse = ((i & 1U) == 0);

		if (!txbuf[i])
			continue;
		cycles = DIV_ROUND_CLOSEST_ULL((u64)txbuf[i] * ir->carrier, 1000000ULL);
		if (!cycles)
			cycles = 1;

		for (c = 0; c < cycles; c++) {
			for (s = 0; s < slots; s++) {
				bool high = is_pulse && (s < high_slots);
				u32 wi = (u32)(bit_pos >> 5);
				u32 bi = (u32)(bit_pos & 31U);

				if (ir->pwm_data_invert)
					high = !high;

				if (high)
					wave_vir[wi] |= BIT(bi);
				else
					wave_vir[wi] &= ~BIT(bi);

				bit_pos++;
			}
		}
	}

	/* 确保 DMA 缓冲数据写入对硬件可见 */
	wmb();

	if (ir->vio28) {
		ret = regulator_enable(ir->vio28);
		if (ret) {
			dev_err(ir->dev, "failed to enable vio28: %d\n", ret);
			goto out_free_dma;
		}
		reg_enabled = true;
	}

	ret = mtk_irtx_clks_enable(ir);
	if (ret) {
		dev_err(ir->dev, "failed to enable PWM clocks: %d\n", ret);
		goto out_cleanup;
	}
	clk_enabled = true;

	/* 通过 pericfg_ao 将 bclk 与当前通道 fbclk 切至 26 MHz（0x1） */
	if (ir->pericfg_ao) {
		u32 mask = (0x3U << ir->ch_bclk_sw_off) | (0x3U << ir->bclk_sw_off);
		u32 val  = (0x1U << ir->ch_bclk_sw_off) | (0x1U << ir->bclk_sw_off);

		ret = regmap_update_bits(ir->pericfg_ao, ir->topclk_reg, mask, val);
		if (ret)
			dev_warn(ir->dev, "pericfg_ao clk sel update failed: %d\n", ret);
	}

	/* 先保证该通道处于禁用态 */
	en_val = readl(ir->base + PWM_ENABLE);
	en_val &= ~BIT(ir->pwm_ch);
	writel(en_val, ir->base + PWM_ENABLE);

	/* 切换 GPIO37 为 PWM_3 功能 */
	if (ir->pinctrl && ir->pin_active) {
		ret = pinctrl_select_state(ir->pinctrl, ir->pin_active);
		if (ret) {
			dev_err(ir->dev, "failed to select active pinctrl: %d\n", ret);
			goto out_cleanup;
		}
		pin_active = true;
	}

	/* 配置 PWM_MODE_MEMORY 寄存器（26 MHz / CLK_DIV1 / WAVE_NUM = 1） */
	reg_con = PWM_CON_SRCSEL_MEMORY_BIT |
		  ((last_bit << PWM_CON_STOP_BITS_SHIFT) & PWM_CON_STOP_BITS_MASK);
	if (ir->pwm_data_invert)
		reg_con |= PWM_CON_IDLE_VALUE_BIT | PWM_CON_GUARD_VALUE_BIT;

	writel(reg_con, ch + PWM_CON);
	writel(dur, ch + PWM_HDURATION);
	writel(dur, ch + PWM_LDURATION);
	writel(0, ch + PWM_GDURATION);
	writel(lower_32_bits(wave_phy), ch + PWM_BUF0_BASE_ADDR);
	writel((upper_32_bits(wave_phy) & 0xfU), ch + PWM_BUF_BASE_ADDR2);
	writel(word_cnt, ch + PWM_BUF0_SIZE);
	writel(1, ch + PWM_WAVE_NUM);

	/* 内存屏障后再启动硬件通道 */
	wmb();
	writel(readl(ir->base + PWM_ENABLE) | BIT(ir->pwm_ch), ir->base + PWM_ENABLE);

	/* 等待硬件完成单帧波形发射 */
	if (total_us > 0) {
		unsigned long sleep_us = (total_us > 200000ULL) ? 200000UL : (unsigned long)total_us;

		usleep_range(sleep_us + 200, sleep_us + 1000);
	}

	for (wait_loops = 0; wait_loops < 20; wait_loops++) {
		send_wavenum = readl(ch + PWM_SEND_WAVENUM);
		en_status = readl(ir->base + PWM_EN_STATUS_V2);
		int_status = readl(ir->base + PWM_INT_STATUS_V2);
		if (send_wavenum >= 1 || !(en_status & BIT(ir->pwm_ch)))
			break;
		usleep_range(1000, 1500);
	}

	/* 清除可能挂起的中断标志并关闭通道 */
	if (int_status)
		writel(int_status, ir->base + PWM_INT_ACK_V2);

	writel(readl(ir->base + PWM_ENABLE) & ~BIT(ir->pwm_ch), ir->base + PWM_ENABLE);

	dev_info(ir->dev,
		 "tx done: count=%u carrier=%uHz duty=%u%% words=%u bits=%llu dur=%u total=%lluus wavenum=%u en_sta=0x%x int=0x%x con=0x%x\n",
		 count, ir->carrier, ir->duty_cycle, word_cnt, total_bits, dur,
		 total_us, send_wavenum, en_status, int_status, reg_con);

	ret = count;

out_cleanup:
	if (pin_active && ir->pinctrl && ir->pin_default)
		pinctrl_select_state(ir->pinctrl, ir->pin_default);
	if (clk_enabled)
		mtk_irtx_clks_disable(ir, IRTX_NUM_CLOCKS);
	if (reg_enabled && ir->vio28)
		regulator_disable(ir->vio28);
out_free_dma:
	dma_free_coherent(ir->dev, alloc_bytes, wave_vir, wave_phy);
out_unlock:
	mutex_unlock(&ir->lock);
	return ret;
}

static int mtk_irtx_set_duty_cycle(struct rc_dev *rcdev, u32 duty_cycle)
{
	struct mtk_irtx_pwm *ir = rcdev->priv;

	if (duty_cycle == 0 || duty_cycle >= 100)
		return -EINVAL;
	ir->duty_cycle = duty_cycle;
	return 0;
}

static int mtk_irtx_set_carrier(struct rc_dev *rcdev, u32 carrier)
{
	struct mtk_irtx_pwm *ir = rcdev->priv;

	if (carrier < IRTX_MIN_CARRIER_HZ || carrier > IRTX_MAX_CARRIER_HZ)
		return -EINVAL;
	ir->carrier = carrier;
	return 0;
}

static int mtk_irtx_pwm_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *np = dev->of_node;
	struct mtk_irtx_pwm *ir;
	struct rc_dev *rcdev;
	int i, ret;

	ir = devm_kzalloc(dev, sizeof(*ir), GFP_KERNEL);
	if (!ir)
		return -ENOMEM;

	ir->dev = dev;
	mutex_init(&ir->lock);

	ir->carrier = IRTX_DEFAULT_CARRIER_HZ;
	ir->duty_cycle = IRTX_DEFAULT_DUTY_PCT;
	ir->pwm_ch = 3;
	ir->topclk_reg = 0x20;
	ir->bclk_sw_off = 12;
	ir->ch_bclk_sw_off = 14;

	of_property_read_u32(np, "mediatek,pwm-ch", &ir->pwm_ch);
	of_property_read_u32(np, "mediatek,pwm-topclk-ctl-reg", &ir->topclk_reg);
	of_property_read_u32(np, "mediatek,pwm-bclk-sw-ctrl-offset", &ir->bclk_sw_off);
	of_property_read_u32(np, "mediatek,pwm-ch-bclk-sw-ctrl-offset", &ir->ch_bclk_sw_off);
	of_property_read_u32(np, "mediatek,pwm-data-invert", &ir->pwm_data_invert);

	if (ir->pwm_ch >= 6)
		return -EINVAL;

	ir->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(ir->base))
		return PTR_ERR(ir->base);

	/* MT6983 PWM_V2 通过 BUF_BASE_ADDR2 低 4 位支持 36 位 DMA 地址 */
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(36));
	if (ret) {
		ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
		if (ret)
			return ret;
	}

	ir->pericfg_ao = syscon_regmap_lookup_by_phandle(np, "mediatek,pericfg-ao");
	if (IS_ERR(ir->pericfg_ao)) {
		dev_warn(dev, "no mediatek,pericfg-ao syscon (%ld), continuing without mux\n",
			 PTR_ERR(ir->pericfg_ao));
		ir->pericfg_ao = NULL;
	}

	for (i = 0; i < IRTX_NUM_CLOCKS; i++) {
		ir->clks[i] = devm_clk_get_optional(dev, mtk_irtx_clk_names[i]);
		if (IS_ERR(ir->clks[i]))
			return dev_err_probe(dev, PTR_ERR(ir->clks[i]),
					     "failed to get clock %s\n",
					     mtk_irtx_clk_names[i]);
	}

	ir->vio28 = devm_regulator_get_optional(dev, "vio28");
	if (IS_ERR(ir->vio28)) {
		if (PTR_ERR(ir->vio28) == -ENODEV)
			ir->vio28 = NULL;
		else
			return dev_err_probe(dev, PTR_ERR(ir->vio28),
					     "failed to get vio28 regulator\n");
	}
	if (ir->vio28) {
		ret = regulator_set_voltage(ir->vio28, 2800000, 2800000);
		if (ret)
			dev_warn(dev, "failed to set vio28 to 2.8V: %d\n", ret);
	}

	ir->pinctrl = devm_pinctrl_get(dev);
	if (!IS_ERR(ir->pinctrl)) {
		ir->pin_default = pinctrl_lookup_state(ir->pinctrl, "default");
		ir->pin_active = pinctrl_lookup_state(ir->pinctrl, "active");
		if (IS_ERR(ir->pin_default))
			ir->pin_default = NULL;
		if (IS_ERR(ir->pin_active))
			ir->pin_active = NULL;
		if (ir->pin_default)
			pinctrl_select_state(ir->pinctrl, ir->pin_default);
	} else {
		dev_warn(dev, "no pinctrl handle (%ld)\n", PTR_ERR(ir->pinctrl));
		ir->pinctrl = NULL;
	}

	rcdev = devm_rc_allocate_device(dev, RC_DRIVER_IR_RAW_TX);
	if (!rcdev)
		return -ENOMEM;

	rcdev->priv = ir;
	rcdev->driver_name = DRIVER_NAME;
	rcdev->device_name = DEVICE_NAME;
	rcdev->tx_ir = mtk_irtx_pwm_tx;
	rcdev->s_tx_duty_cycle = mtk_irtx_set_duty_cycle;
	rcdev->s_tx_carrier = mtk_irtx_set_carrier;
	ir->rcdev = rcdev;

	platform_set_drvdata(pdev, ir);

	ret = devm_rc_register_device(dev, rcdev);
	if (ret)
		return dev_err_probe(dev, ret, "failed to register rc device\n");

	dev_info(dev, "probed MT6983 IR TX on pwm_ch=%u (vio28=%s, pericfg_ao=%s)\n",
		 ir->pwm_ch,
		 ir->vio28 ? "yes" : "no",
		 ir->pericfg_ao ? "yes" : "no");
	return 0;
}

static void mtk_irtx_pwm_remove(struct platform_device *pdev)
{
	struct mtk_irtx_pwm *ir = platform_get_drvdata(pdev);

	if (ir && ir->pinctrl && ir->pin_default)
		pinctrl_select_state(ir->pinctrl, ir->pin_default);
}

static const struct of_device_id mtk_irtx_pwm_of_match[] = {
	{ .compatible = "mediatek,mt6983-irtx-pwm" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mtk_irtx_pwm_of_match);

static struct platform_driver mtk_irtx_pwm_driver = {
	.probe = mtk_irtx_pwm_probe,
	.remove = mtk_irtx_pwm_remove,
	.driver = {
		.name = DRIVER_NAME,
		.of_match_table = mtk_irtx_pwm_of_match,
	},
};
module_platform_driver(mtk_irtx_pwm_driver);

MODULE_AUTHOR("MT6983 Mainline Contributors");
MODULE_DESCRIPTION("MediaTek MT6983 PWM_V2 IR Transmitter Driver");
MODULE_LICENSE("GPL");
