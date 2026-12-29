// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2020 MediaTek Inc.
 * Author: Amber Lin <Mw.lin@mediatek.com>
 *
 * Adapted for MT6983 (matisse) Linux 7.3 mainline (standard RTC + alarm wake).
 */

#include <linux/delay.h>
#include <linux/err.h>
#include <linux/interrupt.h>
#include <linux/mfd/mt6685/core.h>
#include <linux/mfd/mt6685/rtc.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_irq.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/rtc.h>
#include <linux/sched/clock.h>

#define MT6685_E3_HWID		0x30
#define MT6685_E2_HWID		0x20

struct mt6685_rtc_priv {
	struct rtc_device	*rtc_dev;
	struct regmap		*regmap;
	struct mutex		lock;
	struct mutex		clk_lock;
	int			irq;
	u32			addr_base;
	u32			wrtgr;
	int			mclk_cnt;
	int			hwid;
};

static void mt6685_mclk_on(struct mt6685_rtc_priv *rtc)
{
	mutex_lock(&rtc->clk_lock);
	regmap_write(rtc->regmap, TOP_DIG_WPK, 0x15);
	regmap_write(rtc->regmap, TOP_DIG_WPK_H, 0x63);
	regmap_write(rtc->regmap, RG_RTC_MCLK_PDN_CLR, RG_RTC_MCLK_PDN_MASK);
	rtc->mclk_cnt++;
	udelay(200);
	mutex_unlock(&rtc->clk_lock);
}

static void mt6685_mclk_off(struct mt6685_rtc_priv *rtc)
{
	mutex_lock(&rtc->clk_lock);
	if (rtc->mclk_cnt > 0)
		rtc->mclk_cnt--;
	if (rtc->mclk_cnt == 0) {
		regmap_write(rtc->regmap, TOP_DIG_WPK, 0x15);
		regmap_write(rtc->regmap, TOP_DIG_WPK_H, 0x63);
		regmap_write(rtc->regmap, RG_RTC_MCLK_PDN_SET, RG_RTC_MCLK_PDN_MASK);
	}
	mutex_unlock(&rtc->clk_lock);
}

static int mt6685_rtc_read16(struct mt6685_rtc_priv *rtc, u32 reg, u16 *val)
{
	__le16 v = 0;
	int ret = regmap_bulk_read(rtc->regmap, reg, &v, 2);

	if (!ret)
		*val = le16_to_cpu(v);
	return ret;
}

static int mt6685_rtc_write16(struct mt6685_rtc_priv *rtc, u32 reg, u16 val)
{
	__le16 v = cpu_to_le16(val);

	return regmap_bulk_write(rtc->regmap, reg, &v, 2);
}

static int mt6685_rtc_update16(struct mt6685_rtc_priv *rtc, u32 reg,
			       u16 mask, u16 val)
{
	u16 orig = 0;
	int ret;

	ret = mt6685_rtc_read16(rtc, reg, &orig);
	if (ret)
		return ret;
	return mt6685_rtc_write16(rtc, reg, (orig & ~mask) | (val & mask));
}

static int mt6685_rtc_write_trigger(struct mt6685_rtc_priv *rtc)
{
	unsigned long timeout = jiffies + HZ;
	u16 data = 0;
	int ret;

	ret = mt6685_rtc_write16(rtc, rtc->addr_base + rtc->wrtgr, 1);
	if (ret)
		return ret;

	while (1) {
		ret = mt6685_rtc_read16(rtc, rtc->addr_base + RTC_BBPU, &data);
		if (ret)
			break;
		if (!(data & RTC_BBPU_CBUSY))
			break;
		if (time_after(jiffies, timeout))
			return -ETIMEDOUT;
		cpu_relax();
	}
	return ret;
}

static int mt6685_rtc_alarm_irq_en_locked(struct mt6685_rtc_priv *rtc, bool en)
{
	u16 val = 0;

	if (en)
		val = (rtc->hwid >= MT6685_E3_HWID) ?
			RTC_IRQ_EN_AL : RTC_IRQ_EN_ONESHOT_AL;
	return mt6685_rtc_update16(rtc, rtc->addr_base + RTC_IRQ_EN,
				   RTC_IRQ_EN_ONESHOT_AL, val);
}

static int mt6685_rtc_read_time_once(struct mt6685_rtc_priv *rtc,
				     struct rtc_time *tm, int *sec)
{
	__le16 raw[RTC_OFFSET_COUNT] = { 0 };
	u16 reload = 0, sec16 = 0;
	int ret;

	mt6685_mclk_on(rtc);
	mutex_lock(&rtc->lock);

	ret = mt6685_rtc_read16(rtc, rtc->addr_base + RTC_BBPU, &reload);
	if (ret)
		goto out;
	ret = mt6685_rtc_write16(rtc, rtc->addr_base + RTC_BBPU,
				 reload | RTC_BBPU_KEY | RTC_BBPU_RELOAD);
	if (ret)
		goto out;
	ret = mt6685_rtc_write_trigger(rtc);
	if (ret)
		goto out;

	ret = regmap_bulk_read(rtc->regmap, rtc->addr_base + RTC_TC_SEC,
			       raw, sizeof(raw));
	if (ret)
		goto out;

	tm->tm_sec  = le16_to_cpu(raw[RTC_OFFSET_SEC])  & RTC_TC_SEC_MASK;
	tm->tm_min  = le16_to_cpu(raw[RTC_OFFSET_MIN])  & RTC_TC_MIN_MASK;
	tm->tm_hour = le16_to_cpu(raw[RTC_OFFSET_HOUR]) & RTC_TC_HOU_MASK;
	tm->tm_mday = le16_to_cpu(raw[RTC_OFFSET_DOM])  & RTC_TC_DOM_MASK;
	tm->tm_mon  = le16_to_cpu(raw[RTC_OFFSET_MTH])  & RTC_TC_MTH_MASK;
	tm->tm_year = le16_to_cpu(raw[RTC_OFFSET_YEAR]) & RTC_TC_YEA_MASK;

	ret = mt6685_rtc_read16(rtc, rtc->addr_base + RTC_TC_SEC, &sec16);
	if (!ret)
		*sec = sec16 & RTC_TC_SEC_MASK;

out:
	mutex_unlock(&rtc->lock);
	mt6685_mclk_off(rtc);
	return ret;
}

static int mt6685_rtc_read_time(struct device *dev, struct rtc_time *tm)
{
	struct mt6685_rtc_priv *rtc = dev_get_drvdata(dev);
	unsigned long long timeout = sched_clock() + 500000000ULL;
	int sec = 0, ret;
	time64_t t;

	do {
		ret = mt6685_rtc_read_time_once(rtc, tm, &sec);
		if (ret)
			return ret;
		if (sched_clock() > timeout)
			break;
	} while (sec < tm->tm_sec);

	tm->tm_year += RTC_MIN_YEAR_OFFSET;
	tm->tm_mon--;
	t = rtc_tm_to_time64(tm);
	tm->tm_wday = (div_s64(t, 86400) + 4) % 7;
	return 0;
}

static int mt6685_rtc_set_time(struct device *dev, struct rtc_time *tm)
{
	struct mt6685_rtc_priv *rtc = dev_get_drvdata(dev);
	__le16 raw[RTC_OFFSET_COUNT] = { 0 };
	int ret;

	mt6685_mclk_on(rtc);
	mutex_lock(&rtc->lock);

	raw[RTC_OFFSET_SEC]  = cpu_to_le16(tm->tm_sec);
	raw[RTC_OFFSET_MIN]  = cpu_to_le16(tm->tm_min);
	raw[RTC_OFFSET_HOUR] = cpu_to_le16(tm->tm_hour);
	raw[RTC_OFFSET_DOM]  = cpu_to_le16(tm->tm_mday);
	raw[RTC_OFFSET_MTH]  = cpu_to_le16(tm->tm_mon + 1);
	raw[RTC_OFFSET_YEAR] = cpu_to_le16(tm->tm_year - RTC_MIN_YEAR_OFFSET);

	ret = regmap_bulk_write(rtc->regmap, rtc->addr_base + RTC_TC_SEC,
				raw, sizeof(raw));
	if (!ret)
		ret = mt6685_rtc_write_trigger(rtc);

	mutex_unlock(&rtc->lock);
	mt6685_mclk_off(rtc);
	return ret;
}

static int mt6685_rtc_read_alarm(struct device *dev, struct rtc_wkalrm *alm)
{
	struct mt6685_rtc_priv *rtc = dev_get_drvdata(dev);
	__le16 raw[RTC_OFFSET_COUNT] = { 0 };
	u16 irqen = 0, pdn2 = 0;
	int ret;

	mutex_lock(&rtc->lock);
	ret = mt6685_rtc_read16(rtc, rtc->addr_base + RTC_IRQ_EN, &irqen);
	if (ret)
		goto out;
	ret = mt6685_rtc_read16(rtc, rtc->addr_base + RTC_PDN2, &pdn2);
	if (ret)
		goto out;
	ret = regmap_bulk_read(rtc->regmap, rtc->addr_base + RTC_AL_SEC,
			       raw, sizeof(raw));
	if (ret)
		goto out;

	alm->enabled = !!(irqen & RTC_IRQ_EN_AL);
	alm->pending = !!(pdn2 & RTC_PDN2_PWRON_ALARM);
	alm->time.tm_sec  = le16_to_cpu(raw[RTC_OFFSET_SEC])  & RTC_AL_SEC_MASK;
	alm->time.tm_min  = le16_to_cpu(raw[RTC_OFFSET_MIN])  & RTC_AL_MIN_MASK;
	alm->time.tm_hour = le16_to_cpu(raw[RTC_OFFSET_HOUR]) & RTC_AL_HOU_MASK;
	alm->time.tm_mday = le16_to_cpu(raw[RTC_OFFSET_DOM])  & RTC_AL_DOM_MASK;
	alm->time.tm_mon  = (le16_to_cpu(raw[RTC_OFFSET_MTH]) & RTC_AL_MTH_MASK) - 1;
	alm->time.tm_year = (le16_to_cpu(raw[RTC_OFFSET_YEAR]) & RTC_AL_YEA_MASK) +
			    RTC_MIN_YEAR_OFFSET;
out:
	mutex_unlock(&rtc->lock);
	return ret;
}

static int mt6685_rtc_set_alarm(struct device *dev, struct rtc_wkalrm *alm)
{
	struct mt6685_rtc_priv *rtc = dev_get_drvdata(dev);
	struct rtc_time tm = alm->time;
	__le16 raw[RTC_OFFSET_COUNT] = { 0 };
	int ret;

	if (alm->enabled) {
		ktime_t target = rtc_tm_to_ktime(tm);

		target = ktime_add_ns(target, NSEC_PER_SEC);
		tm = rtc_ktime_to_tm(target);
	}

	mt6685_mclk_on(rtc);
	mutex_lock(&rtc->lock);

	ret = mt6685_rtc_update16(rtc, rtc->addr_base + RTC_PDN2,
				  RTC_PDN2_PWRON_ALARM, 0);
	if (ret)
		goto out;
	ret = mt6685_rtc_write_trigger(rtc);
	if (ret)
		goto out;

	ret = regmap_bulk_read(rtc->regmap, rtc->addr_base + RTC_AL_SEC,
			       raw, sizeof(raw));
	if (ret)
		goto out;

	raw[RTC_OFFSET_SEC] = cpu_to_le16(
		(le16_to_cpu(raw[RTC_OFFSET_SEC]) & ~RTC_AL_SEC_MASK) |
		(tm.tm_sec & RTC_AL_SEC_MASK));
	raw[RTC_OFFSET_MIN] = cpu_to_le16(
		(le16_to_cpu(raw[RTC_OFFSET_MIN]) & ~RTC_AL_MIN_MASK) |
		(tm.tm_min & RTC_AL_MIN_MASK));
	raw[RTC_OFFSET_HOUR] = cpu_to_le16(
		(le16_to_cpu(raw[RTC_OFFSET_HOUR]) & ~RTC_AL_HOU_MASK) |
		(tm.tm_hour & RTC_AL_HOU_MASK));
	raw[RTC_OFFSET_DOM] = cpu_to_le16(
		(le16_to_cpu(raw[RTC_OFFSET_DOM]) & ~RTC_AL_DOM_MASK) |
		(tm.tm_mday & RTC_AL_DOM_MASK));
	raw[RTC_OFFSET_MTH] = cpu_to_le16(
		(le16_to_cpu(raw[RTC_OFFSET_MTH]) & ~RTC_AL_MTH_MASK) |
		((tm.tm_mon + 1) & RTC_AL_MTH_MASK));
	raw[RTC_OFFSET_YEAR] = cpu_to_le16(
		(le16_to_cpu(raw[RTC_OFFSET_YEAR]) & ~RTC_AL_YEA_MASK) |
		((tm.tm_year - RTC_MIN_YEAR_OFFSET) & RTC_AL_YEA_MASK));

	if (alm->enabled) {
		ret = regmap_bulk_write(rtc->regmap, rtc->addr_base + RTC_AL_SEC,
					raw, sizeof(raw));
		if (ret)
			goto out;
		ret = mt6685_rtc_write16(rtc, rtc->addr_base + RTC_AL_MASK,
					 RTC_AL_MASK_DOW);
		if (ret)
			goto out;
		ret = mt6685_rtc_alarm_irq_en_locked(rtc, true);
	} else {
		ret = mt6685_rtc_alarm_irq_en_locked(rtc, false);
	}
	if (!ret)
		ret = mt6685_rtc_write_trigger(rtc);

out:
	mutex_unlock(&rtc->lock);
	mt6685_mclk_off(rtc);
	return ret;
}

static int mt6685_rtc_alarm_irq_enable(struct device *dev, unsigned int enabled)
{
	struct mt6685_rtc_priv *rtc = dev_get_drvdata(dev);
	int ret;

	mt6685_mclk_on(rtc);
	mutex_lock(&rtc->lock);
	ret = mt6685_rtc_alarm_irq_en_locked(rtc, !!enabled);
	if (!ret)
		ret = mt6685_rtc_write_trigger(rtc);
	mutex_unlock(&rtc->lock);
	mt6685_mclk_off(rtc);
	return ret;
}

static irqreturn_t mt6685_rtc_irq_thread(int irq, void *data)
{
	struct mt6685_rtc_priv *rtc = data;
	u16 irqsta = 0, sck = 0, bbpu = 0;
	bool alarm_hit = false;
	int ret;

	mt6685_mclk_on(rtc);
	mutex_lock(&rtc->lock);

	ret = mt6685_rtc_read16(rtc, rtc->addr_base + RTC_IRQ_STA, &irqsta);
	if (!mt6685_rtc_read16(rtc, SCK_TOP_INT_STATUS0, &sck) && sck)
		mt6685_rtc_write16(rtc, SCK_TOP_INT_STATUS0, sck);

	if (!ret && (irqsta & RTC_IRQ_STA_AL)) {
		alarm_hit = true;
		mt6685_rtc_write16(rtc, rtc->addr_base + RTC_BBPU,
				   RTC_BBPU_KEY | RTC_BBPU_PWREN);
		mt6685_rtc_alarm_irq_en_locked(rtc, false);
		mt6685_rtc_write_trigger(rtc);

		if (!mt6685_rtc_read16(rtc, rtc->addr_base + RTC_BBPU, &bbpu) &&
		    (bbpu & RTC_BBPU_AL_STA)) {
			mt6685_rtc_write16(rtc, rtc->addr_base + RTC_BBPU,
					   bbpu | RTC_BBPU_KEY | RTC_BBPU_CLR);
			mt6685_rtc_write_trigger(rtc);
		}
	}

	mutex_unlock(&rtc->lock);
	mt6685_mclk_off(rtc);

	if (!alarm_hit)
		return IRQ_NONE;

	rtc_update_irq(rtc->rtc_dev, 1, RTC_IRQF | RTC_AF);
	return IRQ_HANDLED;
}

static const struct rtc_class_ops mt6685_rtc_ops = {
	.read_time		= mt6685_rtc_read_time,
	.set_time		= mt6685_rtc_set_time,
	.read_alarm		= mt6685_rtc_read_alarm,
	.set_alarm		= mt6685_rtc_set_alarm,
	.alarm_irq_enable	= mt6685_rtc_alarm_irq_enable,
};

static int mt6685_rtc_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct mt6685_rtc_priv *rtc;
	unsigned int hw_id = 0;
	int ret;

	rtc = devm_kzalloc(dev, sizeof(*rtc), GFP_KERNEL);
	if (!rtc)
		return -ENOMEM;

	rtc->regmap = dev_get_regmap(dev->parent, NULL);
	if (!rtc->regmap) {
		dev_err(dev, "failed to get parent MT6685 regmap\n");
		return -ENODEV;
	}

	if (of_property_read_u32(dev->of_node, "base", &rtc->addr_base))
		rtc->addr_base = RTC_DSN_ID;
	rtc->wrtgr = RTC_WRTGR_MT6685;

	mutex_init(&rtc->lock);
	mutex_init(&rtc->clk_lock);
	platform_set_drvdata(pdev, rtc);

	rtc->rtc_dev = devm_rtc_allocate_device(dev);
	if (IS_ERR(rtc->rtc_dev))
		return PTR_ERR(rtc->rtc_dev);

	rtc->irq = of_irq_get(dev->of_node, 0);
	if (rtc->irq < 0) {
		dev_err(dev, "failed to get irq: %d\n", rtc->irq);
		return rtc->irq;
	}

	ret = devm_request_threaded_irq(dev, rtc->irq, NULL,
					mt6685_rtc_irq_thread,
					IRQF_ONESHOT | IRQF_TRIGGER_HIGH,
					"mt6685-rtc", rtc);
	if (ret) {
		dev_err(dev, "failed to request irq %d: %d\n", rtc->irq, ret);
		return ret;
	}

	/* 使能 SCK_TOP RTC 中断 */
	mt6685_rtc_update16(rtc, SCK_TOP_INT_CON0, EN_RTC_INTERRUPT,
			    EN_RTC_INTERRUPT);

	ret = regmap_read(rtc->regmap, HWCID, &hw_id);
	rtc->hwid = ret ? MT6685_E3_HWID : (hw_id & HWCID_MASK);

	device_init_wakeup(dev, true);
	rtc->rtc_dev->ops = &mt6685_rtc_ops;
	rtc->rtc_dev->range_min = RTC_TIMESTAMP_BEGIN_2000;
	rtc->rtc_dev->range_max = mktime64(2095, 12, 31, 23, 59, 59);

	ret = devm_rtc_register_device(rtc->rtc_dev);
	if (ret)
		return ret;

	enable_irq_wake(rtc->irq);

	/* 触发一次 mclk 开关确保寄存器初态正常 */
	mt6685_mclk_on(rtc);
	mt6685_mclk_off(rtc);

	dev_info(dev, "MT6685 RTC probed base=0x%x irq=%d hwid=0x%x\n",
		 rtc->addr_base, rtc->irq, rtc->hwid);
	return 0;
}

static void mt6685_rtc_shutdown(struct platform_device *pdev)
{
	struct mt6685_rtc_priv *rtc = dev_get_drvdata(&pdev->dev);

	mt6685_rtc_write16(rtc, TOP2_ELR1, 1);
}

static const struct of_device_id mt6685_rtc_of_match[] = {
	{ .compatible = "mediatek,mt6685-rtc" },
	{ }
};
MODULE_DEVICE_TABLE(of, mt6685_rtc_of_match);

static struct platform_driver mt6685_rtc_driver = {
	.driver = {
		.name = "mt6685-rtc",
		.of_match_table = mt6685_rtc_of_match,
	},
	.probe = mt6685_rtc_probe,
	.shutdown = mt6685_rtc_shutdown,
};
module_platform_driver(mt6685_rtc_driver);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Amber Lin <Mw.lin@mediatek.com>");
MODULE_DESCRIPTION("RTC driver for MediaTek MT6685 SPMI Clock IC");
