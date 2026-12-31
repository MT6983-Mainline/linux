// SPDX-License-Identifier: GPL-2.0
/*
 * MT6983 ATF LPM SMC 诊断、MCUPM timesync 握手与 PSCI cpuidle 灰度解锁驱动
 *
 * 依据 MT6983 BL31 (0x48200000)、MCUPM RV33 固件逆向与原厂 LPM 协议：
 * - BL31 0x4820981c 维护 3-bit 就绪掩码 (0x4825d230)，需满足 0x7 才放行 PSCI_CPU_SUSPEND：
 *     bit 0: 读取 MCUPM Mailbox 3 slot 8 (0x0C0AFD00, TASK_STA) == 1，BL31 写入 AP_READY/PWR_CTRL_EN/BUCK/PLL
 *     bit 1: 等待 0x0C0AFD00 推进为 2 (INIT_FINISH) 或 3 (WAIT)
 *     bit 2: 等待 cntpct_el0 >= 0x1EFE9201 (开机满 40 秒)
 * - MCUPM mcdi_init() 在 AP_READY==1 后卡在等待 Mailbox 4 slot 14 (0x0C0AFDB8, TS_H)
 *   完成首次 mcupm_timesync 写入，随后置 TASK_STA=3 与 MAGIC=0xa5a55a5a。
 *
 * 本驱动：
 * - 在 device_initcall_sync 阶段立即禁用深度 cpuidle (state >= 1)，防止开机窗口无效 rejected；
 * - 在 late_initcall_sync 映射 Mailbox 3/4 并执行原厂原子序 mcupm_timesync 握手与长周期防回绕刷新；
 * - 开机满 43 秒后校验 TASK_STA >= 2 且 MAGIC == 0xa5a55a5a，安全解锁深度 cpuidle 状态；
 * - 通过 /sys/kernel/debug/mt6983_lpm/{ctl,wq_top} 提供诊断与 workqueue 采样。
 */

#include <linux/arm-smccc.h>
#include <linux/clocksource.h>
#include <linux/cpu.h>
#include <linux/cpu_pm.h>
#include <linux/cpuidle.h>
#include <linux/debugfs.h>
#include <linux/hrtimer.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/irqflags.h>
#include <linux/math64.h>
#include <linux/of.h>
#include <linux/printk.h>
#include <linux/psci.h>
#include <linux/sched/clock.h>
#include <linux/seq_file.h>
#include <linux/spinlock.h>
#include <linux/reboot.h>
#include <linux/suspend.h>
#include <linux/timecounter.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>
#include <asm/arch_timer.h>
#include <clocksource/arm_arch_timer.h>
#include <uapi/linux/psci.h>

#define MTK_SIP_MTK_LPM_CONTROL \
	ARM_SMCCC_CALL_VAL(ARM_SMCCC_FAST_CALL, ARM_SMCCC_SMC_64, \
			   ARM_SMCCC_OWNER_SIP, 0x507)

#define MT_LPM_SMC_MAGIC		0xDA000000UL
#define MT_LPM_SMC_USER_CPU_PM		0UL
#define MT_LPM_SMC_USER_SPM_DBG		1UL
#define MT_LPM_SMC_USER_SPM		2UL
#define MT_LPM_SMC_USER_CPU_PM_LP	3UL
#define MT_LPM_SMC_ID(user, uid) \
	(MT_LPM_SMC_MAGIC | ((user) << 16) | (uid))

#define UID_CPC_COMMAND			MT_LPM_SMC_ID(MT_LPM_SMC_USER_CPU_PM, 1UL)
#define UID_IRQ_REMAIN_ALLOC		MT_LPM_SMC_ID(MT_LPM_SMC_USER_CPU_PM, 2UL)
#define UID_IRQ_REMAIN_SUBMIT		MT_LPM_SMC_ID(MT_LPM_SMC_USER_CPU_PM, 4UL)
#define UID_VALIDATE_PWR_STATE		MT_LPM_SMC_ID(MT_LPM_SMC_USER_CPU_PM, 5UL)
#define UID_CPU_PM_CTRL			MT_LPM_SMC_ID(MT_LPM_SMC_USER_CPU_PM, 6UL)
#define UID_LP_IRQS_REMAIN_ALLOC	MT_LPM_SMC_ID(MT_LPM_SMC_USER_CPU_PM_LP, 1UL)
#define UID_LP_IRQS_REMAIN_CTRL		MT_LPM_SMC_ID(MT_LPM_SMC_USER_CPU_PM_LP, 2UL)

#define UID_SPM_DBG_RC_SWITCH		MT_LPM_SMC_ID(MT_LPM_SMC_USER_SPM_DBG, 5UL)
#define UID_SPM_DBG_RC_CNT		MT_LPM_SMC_ID(MT_LPM_SMC_USER_SPM_DBG, 6UL)
#define UID_SPM_DBG_COND_CHECK		MT_LPM_SMC_ID(MT_LPM_SMC_USER_SPM_DBG, 7UL)
#define UID_SPM_DBG_COND_BLOCK		MT_LPM_SMC_ID(MT_LPM_SMC_USER_SPM_DBG, 8UL)
#define UID_SPM_DBG_BLOCK_DETAIL	MT_LPM_SMC_ID(MT_LPM_SMC_USER_SPM_DBG, 10UL)
#define UID_SPM_DBG_RES_NUM		MT_LPM_SMC_ID(MT_LPM_SMC_USER_SPM_DBG, 11UL)
#define UID_SPM_DBG_RES_USAGE		MT_LPM_SMC_ID(MT_LPM_SMC_USER_SPM_DBG, 13UL)
#define UID_SPM_DBG_RES_USER_NUM	MT_LPM_SMC_ID(MT_LPM_SMC_USER_SPM_DBG, 14UL)
#define UID_SPM_DBG_RES_USER_VALID	MT_LPM_SMC_ID(MT_LPM_SMC_USER_SPM_DBG, 15UL)
#define UID_SPM_DBG_DOE_RES_CTRL	MT_LPM_SMC_ID(MT_LPM_SMC_USER_SPM_DBG, 17UL)
#define UID_SPM_DBG_DOE_RC		MT_LPM_SMC_ID(MT_LPM_SMC_USER_SPM_DBG, 18UL)
#define UID_SPM_DBG_RC_DUMP_PLL		MT_LPM_SMC_ID(MT_LPM_SMC_USER_SPM_DBG, 25UL)
#define UID_SPM_FW_TYPE			MT_LPM_SMC_ID(MT_LPM_SMC_USER_SPM, 3UL)

#define MT_LPM_SMC_ACT_SET		BIT(0)
#define MT_LPM_SMC_ACT_CLR		BIT(1)
#define MT_LPM_SMC_ACT_GET		BIT(2)
#define MT_LPM_SMC_ACT_SUBMIT		BIT(5)

#define CPC_SMC_EVENT_CPC_CONFIG	2UL
#define CPC_SMC_EVENT_READ_CONFIG	3UL
#define CPC_SMC_CONFIG_AUTO_OFF		1UL

#define CPU_PM_BUCK_MODE_CTRL		0UL
#define CPU_PM_ARMPLL_MODE_CTRL		1UL

#define MT_PSCI_E_SUCCESS		0UL
#define MT_PSCI_E_INVALID_PARAMS	((unsigned long)-22)

/* MCUPM Mailbox 3 (0x0C0AFCE0, size 0xA0) + Mailbox 4 (0x0C0AFD80, size 0xA0) */
#define MCUPM_MBOX3_PHYS		0x0C0AFCE0UL
#define MCUPM_MBOX34_SIZE		0x140UL

#define MBOX3_AP_READY			0x00
#define MBOX3_PWR_CTRL_EN		0x10
#define MBOX3_BUCK_MODE			0x18
#define MBOX3_ARMPLL_MODE		0x1C
#define MBOX3_TASK_STA			0x20
#define MBOX3_MAGIC			0x40
#define MCUPM_MBOX3_MAGIC_VAL		0xA5A55A5AU

/* cpupm-sysram 只读映射，用于观测 MCUPM 记录的真实 mcusys_off 次数 */
#define CPUPM_SYSRAM_PHYS		0x0011B000UL
#define CPUPM_SYSRAM_SIZE		0x200UL
#define SYSRAM_MCUPM_MCUSYS_CNT		0x1F4

/* Mailbox 4 起始于映射偏移 0xA0，timesync 位于 slot 12..15 (+0x30..+0x3C) */
#define MBOX4_TS_TICK_H			(0xA0 + 0x30)
#define MBOX4_TS_TICK_L			(0xA0 + 0x34)
#define MBOX4_TS_TS_H			(0xA0 + 0x38)
#define MBOX4_TS_TS_L			(0xA0 + 0x3C)

#define TS_HEADER_FREEZE		BIT(31)
#define TS_HEADER_VER_SHIFT		28
#define TS_HEADER_VER_MASK		(0x7U << TS_HEADER_VER_SHIFT)
#define TS_HI28_MASK			0x0FFFFFFFUL

#define LPM_BL31_MIN_BOOT_NS		(40ULL * NSEC_PER_SEC)
#define LPM_AUTO_ENABLE_BOOT_NS		(43ULL * NSEC_PER_SEC)
#define LPM_AUTO_ENABLE_MAX_RETRIES	3

static void __iomem *mcupm_mbox_base;
static void __iomem *cpupm_sysram_base;
static DEFINE_SPINLOCK(mcupm_ts_lock);
static struct cyclecounter mcupm_ts_cc;
static struct timecounter mcupm_ts_tc;
static struct hrtimer mcupm_ts_timer;
static ktime_t mcupm_ts_wrap_kt;
static u8 mcupm_ts_ver;
static bool mcupm_ts_enabled;

static struct delayed_work mt6983_lpm_auto_enable_dwork;
static int mt6983_lpm_auto_retries;
static bool mt6983_lpm_auto_enabled;

static u32 last_test_state;
static int last_cpu_pm_ret;
static int last_psci_ret;
static bool last_test_valid;

static void mt6983_lpm_smc(unsigned long fn, unsigned long p1, unsigned long p2,
			   unsigned long p3, unsigned long p4,
			   struct arm_smccc_res *res)
{
	arm_smccc_smc(fn, p1, p2, p3, p4, 0, 0, 0, res);
}

static long mt6983_lpm_validate(unsigned long act, unsigned long val)
{
	struct arm_smccc_res res = {};

	mt6983_lpm_smc(MTK_SIP_MTK_LPM_CONTROL, UID_VALIDATE_PWR_STATE,
		       act, val, 0, &res);
	return (long)res.a0;
}

static u64 mcupm_ts_tick_read(struct cyclecounter *cc)
{
	return arch_timer_read_counter();
}

static u64 mcupm_ts_calc_wrap_ns(u32 mult, u32 shift, u64 mask)
{
	u64 max_cycles = ULLONG_MAX;

	do_div(max_cycles, mult);
	max_cycles = min(max_cycles, mask);
	return clocksource_cyc2ns(max_cycles, mult, shift) >> 1;
}

/*
 * 严格遵循原厂 mcupm_timesync.c 原子写入序：
 *   TICK_H -> mb() -> TICK_L -> mb() -> TS_L -> mb() -> TS_H -> mb()
 * 版本号在 1..7 循环（避开 0），防止 MCUPM 误判未初始化。
 */
static void mcupm_ts_sync(bool freeze, bool reinit_tc)
{
	unsigned long flags;
	u64 tick, ts;
	u32 header, val;

	if (!mcupm_mbox_base || !READ_ONCE(mcupm_ts_enabled))
		return;

	spin_lock_irqsave(&mcupm_ts_lock, flags);

	if (reinit_tc)
		timecounter_init(&mcupm_ts_tc, &mcupm_ts_cc, sched_clock());

	ts = timecounter_read(&mcupm_ts_tc);
	tick = mcupm_ts_tc.cycle_last;

	mcupm_ts_ver = (mcupm_ts_ver % 7) + 1;
	header = freeze ? TS_HEADER_FREEZE : 0;
	header |= ((u32)mcupm_ts_ver << TS_HEADER_VER_SHIFT) & TS_HEADER_VER_MASK;

	val = ((u32)(tick >> 32) & TS_HI28_MASK) | header;
	writel_relaxed(val, mcupm_mbox_base + MBOX4_TS_TICK_H);
	mb();

	val = (u32)(tick & 0xFFFFFFFFUL);
	writel_relaxed(val, mcupm_mbox_base + MBOX4_TS_TICK_L);
	mb();

	val = (u32)(ts & 0xFFFFFFFFUL);
	writel_relaxed(val, mcupm_mbox_base + MBOX4_TS_TS_L);
	mb();

	val = ((u32)(ts >> 32) & TS_HI28_MASK) | header;
	writel_relaxed(val, mcupm_mbox_base + MBOX4_TS_TS_H);
	mb();

	spin_unlock_irqrestore(&mcupm_ts_lock, flags);
}

static enum hrtimer_restart mcupm_ts_refresh(struct hrtimer *hrt)
{
	hrtimer_forward_now(hrt, mcupm_ts_wrap_kt);
	mcupm_ts_sync(false, false);
	return HRTIMER_RESTART;
}

static int mcupm_ts_pm_notify(struct notifier_block *nb,
			      unsigned long action, void *data)
{
	switch (action) {
	case PM_SUSPEND_PREPARE:
		hrtimer_cancel(&mcupm_ts_timer);
		mcupm_ts_sync(true, false);
		break;
	case PM_POST_SUSPEND:
		mcupm_ts_sync(false, true);
		hrtimer_start(&mcupm_ts_timer, mcupm_ts_wrap_kt,
			      HRTIMER_MODE_REL);
		break;
	default:
		break;
	}
	return NOTIFY_DONE;
}

static struct notifier_block mcupm_ts_pm_nb = {
	.notifier_call = mcupm_ts_pm_notify,
};

static void mt6983_lpm_set_states_disabled(bool disable, bool include_system);

static int mt6983_lpm_reboot_notify(struct notifier_block *nb,
				    unsigned long action, void *data)
{
	cancel_delayed_work_sync(&mt6983_lpm_auto_enable_dwork);
	if (READ_ONCE(mcupm_ts_enabled))
		hrtimer_cancel(&mcupm_ts_timer);
	mt6983_lpm_set_states_disabled(true, true);
	mt6983_lpm_validate(MT_LPM_SMC_ACT_CLR, 0);
	pr_info("mt6983-lpm: reboot/shutdown notifier locked deep cpuidle (action=%lu)\n",
		action);
	return NOTIFY_DONE;
}

static struct notifier_block mt6983_lpm_reboot_nb = {
	.notifier_call = mt6983_lpm_reboot_notify,
	.priority = INT_MAX,
};

static int __init mcupm_ts_init(void)
{
	u32 freq;
	u64 wrap_ns;

	mcupm_mbox_base = ioremap(MCUPM_MBOX3_PHYS, MCUPM_MBOX34_SIZE);
	if (!mcupm_mbox_base) {
		pr_warn("mt6983-lpm: failed to ioremap MCUPM mbox 3/4\n");
		return -ENOMEM;
	}

	cpupm_sysram_base = ioremap(CPUPM_SYSRAM_PHYS, CPUPM_SYSRAM_SIZE);
	if (!cpupm_sysram_base)
		pr_warn("mt6983-lpm: failed to ioremap cpupm-sysram\n");

	freq = arch_timer_get_cntfrq();
	mcupm_ts_cc.read = mcupm_ts_tick_read;
	mcupm_ts_cc.mask = CLOCKSOURCE_MASK(56);
	clocks_calc_mult_shift(&mcupm_ts_cc.mult, &mcupm_ts_cc.shift,
			       freq, NSEC_PER_SEC, 3600);

	wrap_ns = mcupm_ts_calc_wrap_ns(mcupm_ts_cc.mult, mcupm_ts_cc.shift,
					mcupm_ts_cc.mask);
	mcupm_ts_wrap_kt = ns_to_ktime(wrap_ns);

	timecounter_init(&mcupm_ts_tc, &mcupm_ts_cc, sched_clock());
	hrtimer_setup(&mcupm_ts_timer, mcupm_ts_refresh,
		      CLOCK_MONOTONIC, HRTIMER_MODE_REL);
	WRITE_ONCE(mcupm_ts_enabled, true);

	mcupm_ts_sync(false, false);
	hrtimer_start(&mcupm_ts_timer, mcupm_ts_wrap_kt, HRTIMER_MODE_REL);
	register_pm_notifier(&mcupm_ts_pm_nb);
	register_reboot_notifier(&mt6983_lpm_reboot_nb);

	pr_info("mt6983-lpm: MCUPM timesync active (freq=%uHz, wrap=%llus, ver=%u)\n",
		freq, div_u64(wrap_ns, NSEC_PER_SEC), mcupm_ts_ver);
	return 0;
}

static void mt6983_lpm_set_states_disabled(bool disable, bool include_system)
{
	unsigned int cpu;

	cpuidle_pause_and_lock();
	for_each_possible_cpu(cpu) {
		struct cpuidle_device *dev = per_cpu(cpuidle_devices, cpu);
		struct cpuidle_driver *drv;
		int i;

		if (!dev || !dev->registered)
			continue;
		drv = cpuidle_get_cpu_driver(dev);
		if (!drv)
			continue;
		for (i = 1; i < drv->state_count && i < CPUIDLE_STATE_MAX; i++) {
			if (!include_system && strstr(drv->states[i].name, "system-"))
				continue;
			if (disable)
				dev->states_usage[i].disable |= CPUIDLE_STATE_DISABLED_BY_USER;
			else
				dev->states_usage[i].disable &= ~CPUIDLE_STATE_DISABLED_BY_USER;
		}
	}
	cpuidle_resume_and_unlock();
}

static void mt6983_lpm_set_mcusys_disabled(bool disable)
{
	unsigned int cpu;

	cpuidle_pause_and_lock();
	for_each_possible_cpu(cpu) {
		struct cpuidle_device *dev = per_cpu(cpuidle_devices, cpu);
		struct cpuidle_driver *drv;
		int i;

		if (!dev || !dev->registered)
			continue;
		drv = cpuidle_get_cpu_driver(dev);
		if (!drv)
			continue;
		for (i = 1; i < drv->state_count && i < CPUIDLE_STATE_MAX; i++) {
			if (!strstr(drv->states[i].name, "mcusys"))
				continue;
			if (disable)
				dev->states_usage[i].disable |= CPUIDLE_STATE_DISABLED_BY_USER;
			else
				dev->states_usage[i].disable &= ~CPUIDLE_STATE_DISABLED_BY_USER;
		}
	}
	cpuidle_resume_and_unlock();
}

static void mt6983_lpm_set_system_disabled(bool disable, const char *match)
{
	unsigned int cpu;

	cpuidle_pause_and_lock();
	for_each_possible_cpu(cpu) {
		struct cpuidle_device *dev = per_cpu(cpuidle_devices, cpu);
		struct cpuidle_driver *drv;
		int i;

		if (!dev || !dev->registered)
			continue;
		drv = cpuidle_get_cpu_driver(dev);
		if (!drv)
			continue;
		for (i = 1; i < drv->state_count && i < CPUIDLE_STATE_MAX; i++) {
			if (match) {
				if (strcmp(drv->states[i].name, match))
					continue;
			} else if (!strstr(drv->states[i].name, "system-")) {
				continue;
			}
			if (disable)
				dev->states_usage[i].disable |= CPUIDLE_STATE_DISABLED_BY_USER;
			else
				dev->states_usage[i].disable &= ~CPUIDLE_STATE_DISABLED_BY_USER;
		}
	}
	cpuidle_resume_and_unlock();
}

/*
 * 开机满 43s 后检查 MCUPM 握手状态，确认就绪再放开深度 cpuidle。
 * 剩余 2 次 BL31 flags (bit1/bit2) 推进交由标准 cpuidle 路径自然完成。
 */
extern void mtk_scpsys_release_boot_disp(void);

static void mt6983_lpm_auto_enable_work(struct work_struct *work)
{
	u32 ap_ready, task_sta, magic;

	if (!mcupm_mbox_base) {
		pr_warn("mt6983-lpm: mbox unmapped, keep deep cpuidle disabled\n");
		return;
	}

	ap_ready = readl_relaxed(mcupm_mbox_base + MBOX3_AP_READY);
	task_sta = readl_relaxed(mcupm_mbox_base + MBOX3_TASK_STA);
	magic = readl_relaxed(mcupm_mbox_base + MBOX3_MAGIC);

	if (task_sta >= 2 && magic == MCUPM_MBOX3_MAGIC_VAL) {
		mt6983_lpm_set_states_disabled(false, false);
		mt6983_lpm_set_system_disabled(false, "system-mem");
		mt6983_lpm_set_system_disabled(false, "system-pll");
		mtk_scpsys_release_boot_disp();
		mt6983_lpm_auto_enabled = true;
		pr_info("mt6983-lpm: MCUPM ready (task_sta=%u, magic=0x%08x), enabled cpu/cluster/mcusys/system-mem/system-pll cpuidle (system-bus kept disabled)\n",
			task_sta, magic);
		return;
	}

	if (mt6983_lpm_auto_retries < LPM_AUTO_ENABLE_MAX_RETRIES) {
		mt6983_lpm_auto_retries++;
		if (ap_ready == 1 && task_sta == 1)
			mcupm_ts_sync(false, false);
		schedule_delayed_work(&mt6983_lpm_auto_enable_dwork, HZ);
		return;
	}

	pr_warn("mt6983-lpm: MCUPM not ready (ap_ready=%u, task_sta=%u, magic=0x%08x), keep deep cpuidle disabled\n",
		ap_ready, task_sta, magic);
}

static int mt6983_lpm_ctl_show(struct seq_file *m, void *v)
{
	struct arm_smccc_res res = {};

	mt6983_lpm_smc(PSCI_1_0_FN_PSCI_FEATURES, PSCI_0_2_FN64_CPU_SUSPEND,
		       0, 0, 0, &res);
	seq_printf(m, "psci_features(CPU_SUSPEND)=0x%lx (%ld) [OSI=%lu ExtID=%lu]\n",
		   res.a0, (long)res.a0, res.a0 & 1UL, (res.a0 >> 1) & 1UL);

	mt6983_lpm_smc(MTK_SIP_MTK_LPM_CONTROL, UID_VALIDATE_PWR_STATE,
		       MT_LPM_SMC_ACT_GET, 0, 0, &res);
	seq_printf(m, "validate_pwr_state: a0=%ld a1=0x%lx a2=0x%lx a3=0x%lx\n",
		   (long)res.a0, res.a1, res.a2, res.a3);

	mt6983_lpm_smc(MTK_SIP_MTK_LPM_CONTROL, UID_CPU_PM_CTRL,
		       MT_LPM_SMC_ACT_GET, CPU_PM_BUCK_MODE_CTRL, 0, &res);
	seq_printf(m, "cpu_pm_ctrl(BUCK):  a0=%ld a1=0x%lx a2=0x%lx a3=0x%lx\n",
		   (long)res.a0, res.a1, res.a2, res.a3);

	mt6983_lpm_smc(MTK_SIP_MTK_LPM_CONTROL, UID_CPU_PM_CTRL,
		       MT_LPM_SMC_ACT_GET, CPU_PM_ARMPLL_MODE_CTRL, 0, &res);
	seq_printf(m, "cpu_pm_ctrl(PLL):   a0=%ld a1=0x%lx a2=0x%lx a3=0x%lx\n",
		   (long)res.a0, res.a1, res.a2, res.a3);

	mt6983_lpm_smc(MTK_SIP_MTK_LPM_CONTROL, UID_CPC_COMMAND,
		       CPC_SMC_EVENT_READ_CONFIG, CPC_SMC_CONFIG_AUTO_OFF, 0, &res);
	seq_printf(m, "cpc(AUTO_OFF):      a0=%ld a1=0x%lx a2=0x%lx a3=0x%lx\n",
		   (long)res.a0, res.a1, res.a2, res.a3);

	if (mcupm_mbox_base) {
		seq_printf(m, "mcupm_mbox3: ap_ready=%u pwr_ctrl=0x%x buck=%u pll=%u task_sta=%u magic=0x%08x\n",
			   readl_relaxed(mcupm_mbox_base + MBOX3_AP_READY),
			   readl_relaxed(mcupm_mbox_base + MBOX3_PWR_CTRL_EN),
			   readl_relaxed(mcupm_mbox_base + MBOX3_BUCK_MODE),
			   readl_relaxed(mcupm_mbox_base + MBOX3_ARMPLL_MODE),
			   readl_relaxed(mcupm_mbox_base + MBOX3_TASK_STA),
			   readl_relaxed(mcupm_mbox_base + MBOX3_MAGIC));
		seq_printf(m, "mcupm_mbox4_ts: tick_h=0x%08x tick_l=0x%08x ts_h=0x%08x ts_l=0x%08x ver=%u auto_en=%d\n",
			   readl_relaxed(mcupm_mbox_base + MBOX4_TS_TICK_H),
			   readl_relaxed(mcupm_mbox_base + MBOX4_TS_TICK_L),
			   readl_relaxed(mcupm_mbox_base + MBOX4_TS_TS_H),
			   readl_relaxed(mcupm_mbox_base + MBOX4_TS_TS_L),
			   mcupm_ts_ver, mt6983_lpm_auto_enabled);
	}

	if (cpupm_sysram_base) {
		seq_printf(m, "cpupm_sysram: magic0=0x%08x magic1=0x%08x mcusys_cnt=%u\n",
			   readl_relaxed(cpupm_sysram_base + 0x0),
			   readl_relaxed(cpupm_sysram_base + 0x4),
			   readl_relaxed(cpupm_sysram_base + SYSRAM_MCUPM_MCUSYS_CNT));
	}

	if (last_test_valid)
		seq_printf(m, "last_test: state=0x%08x cpu_pm_ret=%d psci_ret=%d\n",
			   last_test_state, last_cpu_pm_ret, last_psci_ret);

	seq_puts(m, "cmds: unlock | lock | enable | disable | mcusys_on | mcusys_off | sys_on | sys_off | sys_mem_on | sys_pll_on | sys_bus_on | rc_init | ts_sync | cpc_on | irq_empty | test <hex_state>\n");
	return 0;
}

static int mt6983_lpm_ctl_open(struct inode *inode, struct file *file)
{
	return single_open(file, mt6983_lpm_ctl_show, inode->i_private);
}

static ssize_t mt6983_lpm_ctl_write(struct file *file,
				    const char __user *ubuf,
				    size_t count, loff_t *ppos)
{
	char buf[48];
	size_t len = min(count, sizeof(buf) - 1);
	struct arm_smccc_res res = {};
	long ret;

	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = '\0';
	strim(buf);

	if (!strcmp(buf, "unlock")) {
		cpuidle_pause_and_lock();
		ret = mt6983_lpm_validate(MT_LPM_SMC_ACT_SET, MT_PSCI_E_SUCCESS);
		cpuidle_resume_and_unlock();
		pr_info("mt6983-lpm: unlock -> ret=%ld\n", ret);
	} else if (!strcmp(buf, "lock")) {
		mt6983_lpm_set_states_disabled(true, true);
		cpuidle_pause_and_lock();
		ret = mt6983_lpm_validate(MT_LPM_SMC_ACT_SET, MT_PSCI_E_INVALID_PARAMS);
		cpuidle_resume_and_unlock();
		pr_info("mt6983-lpm: lock -> ret=%ld\n", ret);
	} else if (!strcmp(buf, "enable")) {
		cpuidle_pause_and_lock();
		ret = mt6983_lpm_validate(MT_LPM_SMC_ACT_SET, MT_PSCI_E_SUCCESS);
		cpuidle_resume_and_unlock();
		if (ret == 0)
			mt6983_lpm_set_states_disabled(false, false);
		pr_info("mt6983-lpm: enable -> smc_ret=%ld\n", ret);
	} else if (!strcmp(buf, "disable")) {
		mt6983_lpm_set_states_disabled(true, true);
		pr_info("mt6983-lpm: disable all deep states\n");
	} else if (!strcmp(buf, "mcusys_on")) {
		u32 task_sta = 0, magic = 0;

		if (mcupm_mbox_base) {
			task_sta = readl_relaxed(mcupm_mbox_base + MBOX3_TASK_STA);
			magic = readl_relaxed(mcupm_mbox_base + MBOX3_MAGIC);
		}
		if (task_sta >= 2 && magic == MCUPM_MBOX3_MAGIC_VAL) {
			mt6983_lpm_set_mcusys_disabled(false);
			pr_info("mt6983-lpm: mcusys_on enabled (task_sta=%u, magic=0x%08x)\n",
				task_sta, magic);
		} else {
			pr_warn("mt6983-lpm: mcusys_on refused (task_sta=%u, magic=0x%08x)\n",
				task_sta, magic);
			return -EAGAIN;
		}
	} else if (!strcmp(buf, "mcusys_off")) {
		mt6983_lpm_set_mcusys_disabled(true);
		pr_info("mt6983-lpm: mcusys_off disabled\n");
	} else if (!strcmp(buf, "sys_on") || !strcmp(buf, "sys_mem_on") ||
		   !strcmp(buf, "sys_pll_on") || !strcmp(buf, "sys_bus_on")) {
		u32 task_sta = 0, magic = 0;
		const char *match = NULL;

		if (!strcmp(buf, "sys_mem_on"))
			match = "system-mem";
		else if (!strcmp(buf, "sys_pll_on"))
			match = "system-pll";
		else if (!strcmp(buf, "sys_bus_on"))
			match = "system-bus";

		if (mcupm_mbox_base) {
			task_sta = readl_relaxed(mcupm_mbox_base + MBOX3_TASK_STA);
			magic = readl_relaxed(mcupm_mbox_base + MBOX3_MAGIC);
		}
		if (task_sta >= 2 && magic == MCUPM_MBOX3_MAGIC_VAL) {
			mt6983_lpm_set_system_disabled(false, match);
			pr_info("mt6983-lpm: %s enabled (match=%s task_sta=%u magic=0x%08x)\n",
				buf, match ? match : "all", task_sta, magic);
		} else {
			pr_warn("mt6983-lpm: %s refused (task_sta=%u magic=0x%08x)\n",
				buf, task_sta, magic);
			return -EAGAIN;
		}
	} else if (!strcmp(buf, "sys_off")) {
		mt6983_lpm_set_system_disabled(true, NULL);
		pr_info("mt6983-lpm: sys_off disabled all system-* states\n");
	} else if (!strcmp(buf, "rc_init")) {
		int id;

		for (id = 0; id <= 3; id++) {
			mt6983_lpm_smc(MTK_SIP_MTK_LPM_CONTROL, UID_SPM_DBG_DOE_RC,
				       MT_LPM_SMC_ACT_SET, id, 0, &res);
			pr_info("mt6983-lpm: rc_init DOE_RC id=%d -> a0=%ld\n",
				id, (long)res.a0);
		}
		for (id = 0; id <= 4; id++) {
			mt6983_lpm_smc(MTK_SIP_MTK_LPM_CONTROL, UID_SPM_DBG_DOE_RES_CTRL,
				       MT_LPM_SMC_ACT_SET, id, 0, &res);
			pr_info("mt6983-lpm: rc_init DOE_RES_CTRL id=%d -> a0=%ld\n",
				id, (long)res.a0);
		}
	} else if (!strcmp(buf, "ts_sync")) {
		mcupm_ts_sync(false, false);
		pr_info("mt6983-lpm: manual ts_sync ver=%u\n", mcupm_ts_ver);
	} else if (!strcmp(buf, "cpc_on")) {
		mt6983_lpm_smc(MTK_SIP_MTK_LPM_CONTROL, UID_CPC_COMMAND,
			       CPC_SMC_EVENT_CPC_CONFIG, CPC_SMC_CONFIG_AUTO_OFF,
			       1, &res);
		pr_info("mt6983-lpm: cpc_on -> a0=%ld a1=0x%lx\n",
			(long)res.a0, res.a1);
	} else if (!strcmp(buf, "irq_empty")) {
		struct arm_smccc_res r1 = {}, r2 = {}, r3 = {}, r4 = {};

		mt6983_lpm_smc(MTK_SIP_MTK_LPM_CONTROL, UID_IRQ_REMAIN_ALLOC,
			       0, 0, 0, &r1);
		mt6983_lpm_smc(MTK_SIP_MTK_LPM_CONTROL, UID_IRQ_REMAIN_SUBMIT,
			       0, 0, 0, &r2);
		mt6983_lpm_smc(MTK_SIP_MTK_LPM_CONTROL, UID_LP_IRQS_REMAIN_ALLOC,
			       MT_LPM_SMC_ACT_SET, 0, 0, &r3);
		mt6983_lpm_smc(MTK_SIP_MTK_LPM_CONTROL, UID_LP_IRQS_REMAIN_CTRL,
			       MT_LPM_SMC_ACT_SUBMIT, 0, 0, &r4);
		pr_info("mt6983-lpm: irq_empty -> r1=%ld r2=%ld r3=%ld r4=%ld\n",
			(long)r1.a0, (long)r2.a0, (long)r3.a0, (long)r4.a0);
	} else if (!strncmp(buf, "test ", 5)) {
		u32 state = 0;
		unsigned long flags;
		int pm_ret, psci_ret = 0;

		if (kstrtou32(buf + 5, 0, &state))
			return -EINVAL;

		local_irq_save(flags);
		pm_ret = cpu_pm_enter();
		if (!pm_ret) {
			psci_ret = psci_cpu_suspend_enter(state);
			cpu_pm_exit();
		}
		local_irq_restore(flags);

		last_test_state = state;
		last_cpu_pm_ret = pm_ret;
		last_psci_ret = psci_ret;
		last_test_valid = true;
		pr_info("mt6983-lpm: test state=0x%08x cpu_pm_ret=%d psci_ret=%d\n",
			state, pm_ret, psci_ret);
	} else {
		return -EINVAL;
	}

	return count;
}

static const struct file_operations mt6983_lpm_ctl_fops = {
	.owner = THIS_MODULE,
	.open = mt6983_lpm_ctl_open,
	.read = seq_read,
	.write = mt6983_lpm_ctl_write,
	.llseek = seq_lseek,
	.release = single_release,
};

static const char * const spm_rc_names[] = {
	"bus26m", "syspll", "dram", "cpu-buck-ldo",
};

static const char * const spm_cg_names[] = {
	"MTCMOS_0", "INFRA_0", "INFRA_1", "INFRA_2", "INFRA_3", "INFRA_4", "INFRA_5",
	"PERI_0", "PERI_1", "PERI_2", "MMSYS_0", "MMSYS_1", "MMSYS_2", "MDPSYS_0",
};

static const char * const spm_pll_names[] = {
	"UNIVPLL", "MFGPLL", "MFGSCPLL", "MSDCPLL", "TVPLL",
	"MMPLL", "USBPLL", "ADSPPLL", "APLL1", "APLL2",
};

static unsigned long spm_dbg_get(unsigned long uid, unsigned long v1, unsigned long v2)
{
	struct arm_smccc_res res = {};

	mt6983_lpm_smc(MTK_SIP_MTK_LPM_CONTROL, uid, MT_LPM_SMC_ACT_GET, v1, v2, &res);
	return res.a0;
}

static int mt6983_spm_show(struct seq_file *m, void *v)
{
	int id, i;

	seq_printf(m, "spmfw_type=%ld res_num=%lu user_num=%lu res_usage=0x%lx user_valid=0x%lx dump_pll=0x%lx\n",
		   (long)spm_dbg_get(UID_SPM_FW_TYPE, 0, 0),
		   spm_dbg_get(UID_SPM_DBG_RES_NUM, 0, 0),
		   spm_dbg_get(UID_SPM_DBG_RES_USER_NUM, 0, 0),
		   spm_dbg_get(UID_SPM_DBG_RES_USAGE, 0, 0),
		   spm_dbg_get(UID_SPM_DBG_RES_USER_VALID, 0, 0),
		   spm_dbg_get(UID_SPM_DBG_RC_DUMP_PLL, 0, 0));

	for (id = 0; id < ARRAY_SIZE(spm_rc_names); id++) {
		unsigned long sw = spm_dbg_get(UID_SPM_DBG_RC_SWITCH, id, (unsigned long)-1);
		unsigned long cnt = spm_dbg_get(UID_SPM_DBG_RC_CNT, id, 0);
		unsigned long cond_en = spm_dbg_get(UID_SPM_DBG_COND_CHECK, id, 0);
		unsigned long cond_blk = spm_dbg_get(UID_SPM_DBG_COND_BLOCK, id, 0);

		seq_printf(m, "rc[%d %-12s]: switch=0x%lx cnt=%lu cond_en=0x%lx cond_block=0x%lx\n",
			   id, spm_rc_names[id], sw, cnt, cond_en, cond_blk);

		if (id <= 2 && cond_blk) {
			for (i = 0; i < ARRAY_SIZE(spm_cg_names); i++) {
				if ((cond_blk >> i) & 1UL) {
					unsigned long detail = spm_dbg_get(UID_SPM_DBG_BLOCK_DETAIL, id, i);

					if (detail)
						seq_printf(m, "  CG[%2d %-8s] = 0x%08lx\n",
							   i, spm_cg_names[i], detail);
				}
			}
			for (i = 0; i < ARRAY_SIZE(spm_pll_names); i++) {
				if ((cond_blk >> (16 + i)) & 1UL)
					seq_printf(m, "  PLL[%2d %-8s] BLOCKED\n",
						   i, spm_pll_names[i]);
			}
		}
	}

	return 0;
}

static int mt6983_spm_open(struct inode *inode, struct file *file)
{
	return single_open(file, mt6983_spm_show, inode->i_private);
}

static const struct file_operations mt6983_spm_fops = {
	.owner = THIS_MODULE,
	.open = mt6983_spm_open,
	.read = seq_read,
	.llseek = seq_lseek,
	.release = single_release,
};

#define WQ_TOP_SLOTS 64
struct wq_top_slot {
	void *fn;
	u32 cnt;
};

static DEFINE_RAW_SPINLOCK(wq_top_lock);
static struct wq_top_slot wq_top_slots[WQ_TOP_SLOTS];
static u32 wq_top_overflow;
bool mt6983_wq_sample_en;

void mt6983_wq_sample_record(void *fn);

void mt6983_wq_sample_record(void *fn)
{
	unsigned long flags;
	int i;

	raw_spin_lock_irqsave(&wq_top_lock, flags);
	for (i = 0; i < WQ_TOP_SLOTS; i++) {
		if (wq_top_slots[i].fn == fn) {
			wq_top_slots[i].cnt++;
			goto out;
		}
		if (!wq_top_slots[i].fn) {
			wq_top_slots[i].fn = fn;
			wq_top_slots[i].cnt = 1;
			goto out;
		}
	}
	wq_top_overflow++;
out:
	raw_spin_unlock_irqrestore(&wq_top_lock, flags);
}

static int mt6983_wq_top_show(struct seq_file *m, void *v)
{
	unsigned long flags;
	struct wq_top_slot snap[WQ_TOP_SLOTS];
	u32 ovf;
	int i;

	raw_spin_lock_irqsave(&wq_top_lock, flags);
	memcpy(snap, wq_top_slots, sizeof(snap));
	ovf = wq_top_overflow;
	raw_spin_unlock_irqrestore(&wq_top_lock, flags);

	for (i = 0; i < WQ_TOP_SLOTS; i++) {
		if (snap[i].fn && snap[i].cnt)
			seq_printf(m, "%8u  %pS\n", snap[i].cnt, snap[i].fn);
	}
	if (ovf)
		seq_printf(m, "%8u  <overflow>\n", ovf);
	return 0;
}

static int mt6983_wq_top_open(struct inode *inode, struct file *file)
{
	return single_open(file, mt6983_wq_top_show, inode->i_private);
}

static ssize_t mt6983_wq_top_write(struct file *file,
				   const char __user *ubuf,
				   size_t count, loff_t *ppos)
{
	char buf[16];
	size_t len = min(count, sizeof(buf) - 1);
	unsigned long flags;

	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = '\0';
	strim(buf);

	if (!strcmp(buf, "1")) {
		WRITE_ONCE(mt6983_wq_sample_en, false);
		raw_spin_lock_irqsave(&wq_top_lock, flags);
		memset(wq_top_slots, 0, sizeof(wq_top_slots));
		wq_top_overflow = 0;
		raw_spin_unlock_irqrestore(&wq_top_lock, flags);
		WRITE_ONCE(mt6983_wq_sample_en, true);
	} else if (!strcmp(buf, "0")) {
		WRITE_ONCE(mt6983_wq_sample_en, false);
	} else {
		return -EINVAL;
	}
	return count;
}

static const struct file_operations mt6983_wq_top_fops = {
	.owner = THIS_MODULE,
	.open = mt6983_wq_top_open,
	.read = seq_read,
	.write = mt6983_wq_top_write,
	.llseek = seq_lseek,
	.release = single_release,
};

static int __init mt6983_lpm_early_disable(void)
{
	if (!of_machine_is_compatible("mediatek,mt6983"))
		return 0;

	/* 紧随 device_initcall(psci_idle_init) 之后立即禁用深度状态 */
	mt6983_lpm_set_states_disabled(true, true);
	pr_info("mt6983-lpm: early disabled deep cpuidle states\n");
	return 0;
}
device_initcall_sync(mt6983_lpm_early_disable);

static int __init mt6983_lpm_debugfs_init(void)
{
	struct dentry *dir;
	u64 boot_ns, delay_ns;
	unsigned long delay_jiffies;
	long init_val;

	if (!of_machine_is_compatible("mediatek,mt6983"))
		return 0;

	/* 兜底再次确认深度状态禁用，防止晚注册的 CPU */
	mt6983_lpm_set_states_disabled(true, true);
	init_val = mt6983_lpm_validate(MT_LPM_SMC_ACT_GET, 0);
	pr_info("mt6983-lpm: initial validate_pwr_state=%ld\n", init_val);

	if (mcupm_ts_init() == 0) {
		/*
		 * 未满 40s 时触发 1 次 PSCI 校验：BL31 必返回 -22，绝不会实际断电，
		 * 但会推进 bit 0 并向 MCUPM Mailbox 3 写入 AP_READY=1 等参数，
		 * 随后 MCUPM 在 100ms 内完成 mcdi_init 并置 TASK_STA=3。
		 */
		boot_ns = ktime_get_boottime_ns();
		if (boot_ns < LPM_BL31_MIN_BOOT_NS) {
			unsigned long flags;
			int ret = 0;

			local_irq_save(flags);
			if (!cpu_pm_enter()) {
				ret = psci_cpu_suspend_enter(0x01010101);
				cpu_pm_exit();
			}
			local_irq_restore(flags);
			pr_info("mt6983-lpm: warmup BL31 handshake ret=%d (ap_ready=%u task_sta=%u)\n",
				ret,
				readl_relaxed(mcupm_mbox_base + MBOX3_AP_READY),
				readl_relaxed(mcupm_mbox_base + MBOX3_TASK_STA));
		}

		boot_ns = ktime_get_boottime_ns();
		if (boot_ns < LPM_AUTO_ENABLE_BOOT_NS)
			delay_ns = LPM_AUTO_ENABLE_BOOT_NS - boot_ns;
		else
			delay_ns = NSEC_PER_SEC;
		delay_jiffies = max_t(unsigned long, nsecs_to_jiffies(delay_ns), HZ);

		INIT_DELAYED_WORK(&mt6983_lpm_auto_enable_dwork,
				  mt6983_lpm_auto_enable_work);
		schedule_delayed_work(&mt6983_lpm_auto_enable_dwork, delay_jiffies);
		pr_info("mt6983-lpm: scheduled deep cpuidle auto-enable in %llums\n",
			div_u64(delay_ns, NSEC_PER_MSEC));
	}

	dir = debugfs_create_dir("mt6983_lpm", NULL);
	if (!IS_ERR_OR_NULL(dir)) {
		debugfs_create_file("ctl", 0600, dir, NULL, &mt6983_lpm_ctl_fops);
		debugfs_create_file("spm", 0400, dir, NULL, &mt6983_spm_fops);
		debugfs_create_file("wq_top", 0600, dir, NULL, &mt6983_wq_top_fops);
	}

	return 0;
}
late_initcall_sync(mt6983_lpm_debugfs_init);
