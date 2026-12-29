// SPDX-License-Identifier: GPL-2.0 or MIT
/* Copyright 2019 Collabora ltd. */

#include <linux/clk.h>
#include <linux/devfreq.h>
#include <linux/devfreq_cooling.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/pm_opp.h>
#include <linux/regulator/consumer.h>

#include <linux/soc/mediatek/mt6895_gpueb.h>
#include <linux/soc/mediatek/dvfsrc.h>

#include <drm/drm_managed.h>
#include <drm/drm_print.h>

#include "panthor_devfreq.h"
#include "panthor_device.h"

/*
 * MT6983 (matisse): GPUEB-backed DVFS with CCF fallback.
 * Working tables from gpufreq_mt6983.h (g_default_gpu / g_default_stack).
 */
static unsigned int stack_max_rate = 848000000;
module_param(stack_max_rate, uint, 0644);
MODULE_PARM_DESC(stack_max_rate,
		 "Max shader-complex (stacks) clock rate in Hz");

static bool gpu_dram_bw_vote = true;
module_param(gpu_dram_bw_vote, bool, 0644);
MODULE_PARM_DESC(gpu_dram_bw_vote,
		 "Vote MT6983 DVFSRC DRAM floor based on GPU frequency (default true)");

static unsigned int devfreq_upthreshold = 30;
module_param(devfreq_upthreshold, uint, 0644);
MODULE_PARM_DESC(devfreq_upthreshold,
		 "simple_ondemand scale-up threshold in percent (default 30)");

static unsigned int devfreq_downdifferential = 10;
module_param(devfreq_downdifferential, uint, 0644);
MODULE_PARM_DESC(devfreq_downdifferential,
		 "simple_ondemand scale-down hysteresis in percent (default 10)");

static const struct xaga_stack_opp {
	unsigned long rate;
	unsigned int volt_uv;
} xaga_stack_table[] = {
	{ 214000000UL, 500000 },
	{ 226000000UL, 506250 },
	{ 239000000UL, 512500 },
	{ 252000000UL, 518750 },
	{ 265000000UL, 525000 },
	{ 277000000UL, 531250 },
	{ 290000000UL, 537500 },
	{ 303000000UL, 543750 },
	{ 316000000UL, 550000 },
	{ 332000000UL, 556250 },
	{ 349000000UL, 562500 },
	{ 366000000UL, 568750 },
	{ 383000000UL, 575000 },
	{ 400000000UL, 581250 },
	{ 417000000UL, 587500 },
	{ 434000000UL, 593750 },
	{ 451000000UL, 600000 },
	{ 467000000UL, 606250 },
	{ 484000000UL, 612500 },
	{ 501000000UL, 618750 },
	{ 518000000UL, 625000 },
	{ 535000000UL, 631250 },
	{ 552000000UL, 637500 },
	{ 569000000UL, 643750 },
	{ 586000000UL, 650000 },
	{ 612000000UL, 656250 },
	{ 638000000UL, 662500 },
	{ 665000000UL, 668750 },
	{ 691000000UL, 675000 },
	{ 717000000UL, 681250 },
	{ 744000000UL, 687500 },
	{ 770000000UL, 693750 },
	{ 797000000UL, 700000 },
	{ 803000000UL, 706250 },
	{ 809000000UL, 712500 },
	{ 816000000UL, 718750 },
	{ 822000000UL, 725000 },
	{ 828000000UL, 731250 },
	{ 835000000UL, 737500 },
	{ 841000000UL, 743750 },
	{ 848000000UL, 750000 },
};

static unsigned int xaga_stack_volt(unsigned long rate)
{
	unsigned int i, uv = xaga_stack_table[0].volt_uv;

	for (i = 0; i < ARRAY_SIZE(xaga_stack_table); i++) {
		if (xaga_stack_table[i].rate <= rate)
			uv = xaga_stack_table[i].volt_uv;
		else
			break;
	}

	return uv;
}

static const unsigned int matisse_eb_gpu_freq[] = {
	880000000, 800000000, 610000000, 430000000, 350000000,
};
static const unsigned int matisse_eb_stack_freq[] = {
	848000000, 841000000, 835000000, 828000000, 822000000, 816000000,
	809000000, 803000000, 797000000, 770000000, 744000000, 717000000,
	691000000, 665000000, 638000000, 612000000, 586000000, 569000000,
	552000000, 535000000, 518000000, 501000000, 484000000, 467000000,
	451000000, 434000000, 417000000, 400000000, 383000000, 366000000,
	349000000, 332000000, 316000000, 303000000, 290000000, 277000000,
	265000000, 252000000, 239000000, 226000000, 214000000,
};

#define MATISSE_EB_TARGET_GPU	1	/* gpufreq_ipi.h TARGET_GPU   */
#define MATISSE_EB_TARGET_STACK	2	/* gpufreq_ipi.h TARGET_STACK */

static bool matisse_eb_failed;
static int matisse_eb_last_gpu_idx = -1;
static int matisse_eb_last_stack_idx = -1;

static bool matisse_eb_mode(void)
{
	return !matisse_eb_failed && mt6895_gpueb_available();
}

static int matisse_eb_gpu_idx(unsigned long freq)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(matisse_eb_gpu_freq); i++) {
		if (freq >= matisse_eb_gpu_freq[i])
			return i;
	}
	return ARRAY_SIZE(matisse_eb_gpu_freq) - 1;
}

static int matisse_eb_stack_idx(unsigned long freq)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(matisse_eb_stack_freq); i++) {
		if (freq >= matisse_eb_stack_freq[i])
			return i;
	}
	return ARRAY_SIZE(matisse_eb_stack_freq) - 1;
}

/**
 * struct panthor_devfreq - Device frequency management
 */
struct panthor_devfreq {
	/** @devfreq: devfreq device. */
	struct devfreq *devfreq;

	/** @current_frequency: Last frequency committed by the local or EB path. */
	unsigned long current_frequency;

	/** @vstack: Optional VSTACK rail for the stacks domain, or NULL. */
	struct regulator *vstack;

	/** @gov_data: Governor data. */
	struct devfreq_simple_ondemand_data gov_data;

	/** @busy_time: Busy time. */
	ktime_t busy_time;

	/** @idle_time: Idle time. */
	ktime_t idle_time;

	/** @time_last_update: Last update time. */
	ktime_t time_last_update;

	/** @last_busy_state: True if the GPU was busy last time we updated the state. */
	bool last_busy_state;

	/**
	 * @lock: Lock used to protect busy_time, idle_time, time_last_update and
	 * last_busy_state.
	 *
	 * These fields can be accessed concurrently by panthor_devfreq_get_dev_status()
	 * and panthor_devfreq_record_{busy,idle}().
	 */
	spinlock_t lock;
};

static void panthor_devfreq_update_utilization(struct panthor_devfreq *pdevfreq)
{
	ktime_t now, last;

	now = ktime_get();
	last = pdevfreq->time_last_update;

	if (pdevfreq->last_busy_state)
		pdevfreq->busy_time += ktime_sub(now, last);
	else
		pdevfreq->idle_time += ktime_sub(now, last);

	pdevfreq->time_last_update = now;
}

static int matisse_eb_commit(struct panthor_device *ptdev, unsigned long freq)
{
	unsigned long sreq = min_t(unsigned long, freq, stack_max_rate);
	int gidx = matisse_eb_gpu_idx(freq);
	int sidx = matisse_eb_stack_idx(sreq);
	bool need_gpu = (gidx != matisse_eb_last_gpu_idx);
	bool need_stack = (sidx != matisse_eb_last_stack_idx);
	bool up = matisse_eb_last_gpu_idx >= 0 && gidx > matisse_eb_last_gpu_idx;
	int ret = 0;

	/* Skip unchanged OPP indices to avoid redundant GPUEB IPI/MBOX_ISR storms */
	if (!need_gpu && !need_stack) {
		ptdev->devfreq->current_frequency = freq;
		return 0;
	}

	if (up) {
		if (need_gpu)
			ret = mt6895_gpueb_commit(MATISSE_EB_TARGET_GPU, gidx);
		if (!ret && need_stack)
			ret = mt6895_gpueb_commit(MATISSE_EB_TARGET_STACK, sidx);
	} else {
		if (need_stack)
			ret = mt6895_gpueb_commit(MATISSE_EB_TARGET_STACK, sidx);
		if (!ret && need_gpu)
			ret = mt6895_gpueb_commit(MATISSE_EB_TARGET_GPU, gidx);
	}

	if (ret) {
		dev_warn(ptdev->base.dev,
			 "GPUEB commit failed (gpu=%d stack=%d): %d, falling back to CCF\n",
			 gidx, sidx, ret);
		matisse_eb_failed = true;
		return ret;
	}

	matisse_eb_last_gpu_idx = gidx;
	matisse_eb_last_stack_idx = sidx;
	ptdev->devfreq->current_frequency = freq;
	return 0;
}

static int panthor_devfreq_target(struct device *dev, unsigned long *freq,
				  u32 flags)
{
	struct panthor_device *ptdev = dev_get_drvdata(dev);
	struct dev_pm_opp *opp;
	int err;

	opp = devfreq_recommended_opp(dev, freq, flags);
	if (IS_ERR(opp))
		return PTR_ERR(opp);
	dev_pm_opp_put(opp);

	if (matisse_eb_mode()) {
		int eb_ret = matisse_eb_commit(ptdev, *freq);

		if (!eb_ret) {
			u32 dram_opp = 0;

			if (gpu_dram_bw_vote) {
				if (*freq >= 770000000UL)
					dram_opp = 8;
				else if (*freq >= 586000000UL)
					dram_opp = 6;
				else if (*freq >= 400000000UL)
					dram_opp = 4;
			}
			mtk_dvfsrc_set_dram_floor(MTK_DVFSRC_FLOOR_GPU, dram_opp);
		}
		return eb_ret;
	}

	err = dev_pm_opp_set_rate(dev, *freq);
	if (!err) {
		ptdev->devfreq->current_frequency = *freq;

		if (ptdev->clks.stacks && !IS_ERR(ptdev->clks.stacks)) {
			unsigned long stack_rate =
				min_t(unsigned long, *freq, stack_max_rate);
			unsigned long cur_stack = clk_get_rate(ptdev->clks.stacks);
			unsigned int uv = xaga_stack_volt(stack_rate);
			bool up = stack_rate > cur_stack;
			bool have_vstack =
				!IS_ERR_OR_NULL(ptdev->devfreq->vstack);

			if (up && have_vstack &&
			    regulator_set_voltage(ptdev->devfreq->vstack,
						      uv, uv)) {
				dev_warn(dev,
					 "vstack raise to %u uV failed, stacks stay %lu Hz\n",
					 uv, cur_stack);
			} else {
				if (clk_set_rate(ptdev->clks.stacks, stack_rate))
					dev_warn(dev,
						 "failed to set stacks rate %lu\n",
						 stack_rate);
				else if (!up && have_vstack)
					regulator_set_voltage(ptdev->devfreq->vstack,
							      uv, uv);
			}
		}
	}

	return err;
}

static void panthor_devfreq_reset(struct panthor_devfreq *pdevfreq)
{
	pdevfreq->busy_time = 0;
	pdevfreq->idle_time = 0;
	pdevfreq->time_last_update = ktime_get();
}

static int panthor_devfreq_get_dev_status(struct device *dev,
					  struct devfreq_dev_status *status)
{
	struct panthor_device *ptdev = dev_get_drvdata(dev);
	struct panthor_devfreq *pdevfreq = ptdev->devfreq;
	unsigned long irqflags;

	status->current_frequency = ptdev->devfreq->current_frequency;

	spin_lock_irqsave(&pdevfreq->lock, irqflags);

	panthor_devfreq_update_utilization(pdevfreq);

	status->total_time = ktime_to_ns(ktime_add(pdevfreq->busy_time,
						   pdevfreq->idle_time));

	status->busy_time = ktime_to_ns(pdevfreq->busy_time);

	panthor_devfreq_reset(pdevfreq);

	spin_unlock_irqrestore(&pdevfreq->lock, irqflags);

	drm_dbg(&ptdev->base, "busy %lu total %lu %lu %% freq %lu MHz\n",
		status->busy_time, status->total_time,
		status->busy_time / (status->total_time / 100),
		status->current_frequency / 1000 / 1000);

	return 0;
}

static int panthor_devfreq_get_cur_freq(struct device *dev, unsigned long *freq)
{
	struct panthor_device *ptdev = dev_get_drvdata(dev);

	if (matisse_eb_mode())
		*freq = ptdev->devfreq->current_frequency;
	else
		*freq = clk_get_rate(ptdev->clks.core);

	return 0;
}

static struct devfreq_dev_profile panthor_devfreq_profile = {
	.timer = DEVFREQ_TIMER_DELAYED,
	.polling_ms = 25, /* faster GPU ramp-up under burst frames */
	.target = panthor_devfreq_target,
	.get_dev_status = panthor_devfreq_get_dev_status,
	.get_cur_freq = panthor_devfreq_get_cur_freq,
};

int panthor_devfreq_init(struct panthor_device *ptdev)
{
	/* There's actually 2 regulators (mali and sram), but the OPP core only
	 * supports one.
	 *
	 * We assume the sram regulator is coupled with the mali one and let
	 * the coupling logic deal with voltage updates.
	 */
	static const char * const reg_names[] = { "mali", NULL };
	struct thermal_cooling_device *cooling;
	struct device *dev = ptdev->base.dev;
	struct panthor_devfreq *pdevfreq;
	struct opp_table *table;
	struct dev_pm_opp *opp;
	unsigned long cur_freq;
	unsigned long freq = ULONG_MAX;
	int ret;

	pdevfreq = drmm_kzalloc(&ptdev->base, sizeof(*ptdev->devfreq), GFP_KERNEL);
	if (!pdevfreq)
		return -ENOMEM;

	ptdev->devfreq = pdevfreq;

	pdevfreq->vstack = devm_regulator_get_optional(dev, "vstack");
	if (IS_ERR(pdevfreq->vstack)) {
		if (PTR_ERR(pdevfreq->vstack) == -ENODEV)
			pdevfreq->vstack = NULL;
		else
			return PTR_ERR(pdevfreq->vstack);
	}

	/*
	 * The power domain associated with the GPU may have already added an
	 * OPP table, complete with OPPs, as part of the platform bus
	 * initialization. If this is the case, the power domain is in charge of
	 * also controlling the performance, with a set_performance callback.
	 * Only add a new OPP table from DT if there isn't such a table present
	 * already.
	 */
	table = dev_pm_opp_get_opp_table(dev);
	if (IS_ERR_OR_NULL(table)) {
		ret = devm_pm_opp_set_regulators(dev, reg_names);
		if (ret && ret != -ENODEV) {
			if (ret != -EPROBE_DEFER)
				DRM_DEV_ERROR(dev, "Couldn't set OPP regulators\n");
			return ret;
		}

		ret = devm_pm_opp_of_add_table(dev);
		if (ret)
			return ret;
	} else {
		dev_pm_opp_put_opp_table(table);
	}

	spin_lock_init(&pdevfreq->lock);

	panthor_devfreq_reset(pdevfreq);

	if (matisse_eb_mode())
		cur_freq = 214000000;
	else
		cur_freq = clk_get_rate(ptdev->clks.core);

	/* Regulator coupling only takes care of synchronizing/balancing voltage
	 * updates, but the coupled regulator needs to be enabled manually.
	 *
	 * We use devm_regulator_get_enable_optional() and keep the sram supply
	 * enabled until the device is removed, just like we do for the mali
	 * supply, which is enabled when dev_pm_opp_set_opp(dev, opp) is called,
	 * and disabled when the opp_table is torn down, using the devm action.
	 *
	 * If we really care about disabling regulators on suspend, we should:
	 * - use devm_regulator_get_optional() here
	 * - call dev_pm_opp_set_opp(dev, NULL) before leaving this function
	 *   (this disables the regulator passed to the OPP layer)
	 * - call dev_pm_opp_set_opp(dev, NULL) and
	 *   regulator_disable(ptdev->regulators.sram) in
	 *   panthor_devfreq_suspend()
	 * - call dev_pm_opp_set_opp(dev, default_opp) and
	 *   regulator_enable(ptdev->regulators.sram) in
	 *   panthor_devfreq_resume()
	 *
	 * But without knowing if it's beneficial or not (in term of power
	 * consumption), or how much it slows down the suspend/resume steps,
	 * let's just keep regulators enabled for the device lifetime.
	 */
	ret = devm_regulator_get_enable_optional(dev, "sram");
	if (ret && ret != -ENODEV) {
		if (ret != -EPROBE_DEFER)
			DRM_DEV_ERROR(dev, "Couldn't retrieve/enable sram supply\n");
		return ret;
	}

	opp = devfreq_recommended_opp(dev, &cur_freq, 0);
	if (IS_ERR(opp))
		return PTR_ERR(opp);

	panthor_devfreq_profile.initial_freq = cur_freq;
	pdevfreq->current_frequency = cur_freq;

	/*
	 * Set the recommend OPP this will enable and configure the regulator
	 * if any and will avoid a switch off by regulator_late_cleanup()
	 */
	if (!matisse_eb_mode()) {
		ret = dev_pm_opp_set_opp(dev, opp);
		dev_pm_opp_put(opp);
		if (ret) {
			DRM_DEV_ERROR(dev, "Couldn't set recommended OPP\n");
			return ret;
		}
	} else {
		dev_pm_opp_put(opp);
	}

	/* Find the fastest defined rate  */
	opp = dev_pm_opp_find_freq_floor(dev, &freq);
	if (IS_ERR(opp))
		return PTR_ERR(opp);
	ptdev->fast_rate = freq;

	dev_pm_opp_put(opp);

	/*
	 * Setup default thresholds for the simple_ondemand governor.
	 * The values are chosen based on experiments.
	 */
	pdevfreq->gov_data.upthreshold = devfreq_upthreshold;
	pdevfreq->gov_data.downdifferential = devfreq_downdifferential;

	pdevfreq->devfreq = devm_devfreq_add_device(dev, &panthor_devfreq_profile,
						    DEVFREQ_GOV_SIMPLE_ONDEMAND,
						    &pdevfreq->gov_data);
	if (IS_ERR(pdevfreq->devfreq)) {
		DRM_DEV_ERROR(dev, "Couldn't initialize GPU devfreq\n");
		ret = PTR_ERR(pdevfreq->devfreq);
		pdevfreq->devfreq = NULL;
		return ret;
	}

	cooling = devfreq_cooling_em_register(pdevfreq->devfreq, NULL);
	if (IS_ERR(cooling))
		DRM_DEV_INFO(dev, "Failed to register cooling device\n");

	return 0;
}

void panthor_devfreq_resume(struct panthor_device *ptdev)
{
	struct panthor_devfreq *pdevfreq = ptdev->devfreq;

	if (!pdevfreq || !pdevfreq->devfreq)
		return;

	panthor_devfreq_reset(pdevfreq);

	drm_WARN_ON(&ptdev->base, devfreq_resume_device(pdevfreq->devfreq));
}

void panthor_devfreq_suspend(struct panthor_device *ptdev)
{
	struct panthor_devfreq *pdevfreq = ptdev->devfreq;

	if (!pdevfreq || !pdevfreq->devfreq)
		return;

	drm_WARN_ON(&ptdev->base, devfreq_suspend_device(pdevfreq->devfreq));
}

void panthor_devfreq_record_busy(struct panthor_device *ptdev)
{
	struct panthor_devfreq *pdevfreq = ptdev->devfreq;
	unsigned long irqflags;

	if (!pdevfreq || !pdevfreq->devfreq)
		return;

	spin_lock_irqsave(&pdevfreq->lock, irqflags);

	panthor_devfreq_update_utilization(pdevfreq);
	pdevfreq->last_busy_state = true;

	spin_unlock_irqrestore(&pdevfreq->lock, irqflags);
}

void panthor_devfreq_record_idle(struct panthor_device *ptdev)
{
	struct panthor_devfreq *pdevfreq = ptdev->devfreq;
	unsigned long irqflags;

	if (!pdevfreq || !pdevfreq->devfreq)
		return;

	spin_lock_irqsave(&pdevfreq->lock, irqflags);

	panthor_devfreq_update_utilization(pdevfreq);
	pdevfreq->last_busy_state = false;

	spin_unlock_irqrestore(&pdevfreq->lock, irqflags);
}

unsigned long panthor_devfreq_get_freq(struct panthor_device *ptdev)
{
	struct panthor_devfreq *pdevfreq = ptdev->devfreq;
	unsigned long freq = 0;
	int ret;

	if (!pdevfreq || !pdevfreq->devfreq)
		return 0;

	ret = pdevfreq->devfreq->profile->get_cur_freq(ptdev->base.dev, &freq);
	if (ret)
		return 0;

	return freq;
}
