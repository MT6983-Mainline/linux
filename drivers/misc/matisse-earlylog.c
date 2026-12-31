// SPDX-License-Identifier: GPL-2.0
/*
 * Redmi K50 Pro (matisse / MT6983) 早期启动环形日志记录器 (MATS ring)
 *
 * 在 setup_arch() 刚初始化 early_ioremap 时将 log_store 保留内存 (0x7ffbf000, 64KiB)
 * 映射为环形缓冲，镜像写入早期 printk 与阶段标志；paging_init 完成后切换为
 * memremap(MEMREMAP_WB) 并通过 dcache_clean_poc() 刷入 DRAM，确保热重启/WDT 复位后
 * LK 可将其转储至 expdb 分区以供分析。
 *
 * 内存布局:
 *   0x0000: u32 magic ("MATS" = 0x5354414d)
 *   0x0004: u32 cursor (环形写指针)
 *   0x0008: u32 total  (累计写入字节数)
 *   0x1000: u32 stage  (最近一次阶段号)
 *   0x2000: 文本环形区 (0xE000 = 56 KiB)
 */
#include <linux/debugfs.h>
#include <linux/init.h>
#include <linux/seq_file.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/delay.h>
#include <linux/panic_notifier.h>
#include <linux/timer.h>
#include <linux/cpumask.h>
#include <linux/kernel.h>
#include <linux/memremap.h>
#include <linux/module.h>
#include <linux/atomic.h>
#include <linux/kobject.h>
#include <linux/notifier.h>
#include <linux/printk.h>
#include <linux/reboot.h>
#include <linux/sysfs.h>
#include <linux/matisse_earlylog.h>

#include <asm/cacheflush.h>

#define MATISSE_LOGSTORE_PA	0x7ffbf000UL
#define MATISSE_LOGSTORE_SZ	0x10000UL
#define MATISSE_RING_OFF	0x2000U
#define MATISSE_RING_SZ		0xE000U
#define MATISSE_MAGIC		0x5354414dUL	/* "MATS" */
#define MATISSE_MAX_MSG		256

/* VLP TOPRGU (0x1c007000) 早期防变砖自愈与 30s 硬件热复位保底 */
#define MATISSE_WDT_PA		0x1c007000UL
#define MATISSE_WDT_SZ		0x100UL
#define MATISSE_WDT_MODE_OFF	0x00
#define MATISSE_WDT_MODE_EN	BIT(0)
#define MATISSE_WDT_EXRST_EN	BIT(2)
#define MATISSE_WDT_IRQ_EN	BIT(3)
#define MATISSE_WDT_DUAL_EN	BIT(6)
#define MATISSE_WDT_MODE_KEY	0x22000000U
#define MATISSE_WDT_LEN_OFF	0x04
#define MATISSE_WDT_LEN_30S	(((30U << 6) << 5) | 0x8U)
#define MATISSE_WDT_RST_OFF	0x08
#define MATISSE_WDT_RST_KEY	0x1971U
#define MATISSE_WDT_SWRST_OFF	0x14
#define MATISSE_WDT_SWRST_KEY	0x1209U
#define MATISSE_WDT_NONRST2_OFF	0x24
#define MATISSE_REBOOT_BOOTLOADER	0x03U

static void __init matisse_arm_bootloader_and_warm_wdt(void)
{
	void __iomem *wdt = early_ioremap(MATISSE_WDT_PA, MATISSE_WDT_SZ);
	u32 val, mode;

	if (!wdt) {
		matisse_earlylog_put("matisse-earlywdt: early_ioremap failed\n");
		return;
	}

	/* 1. 预置 NONRST_REG2[3:0] = 0x03 (mode-bootloader)，异常/WDT 重启自动回 Fastboot */
	val = readl(wdt + MATISSE_WDT_NONRST2_OFF);
	writel((val & ~0x0fU) | MATISSE_REBOOT_BOOTLOADER, wdt + MATISSE_WDT_NONRST2_OFF);

	/* 2. 配置 30s 硬件看门狗超时并重载计数器 */
	writel(MATISSE_WDT_LEN_30S, wdt + MATISSE_WDT_LEN_OFF);
	writel(MATISSE_WDT_RST_KEY, wdt + MATISSE_WDT_RST_OFF);

	/* 3. 清除 EXRST_EN|IRQ_EN|DUAL_EN，强制置位 WDT_EN，确保卡死 30s 必内部热复位 */
	val = readl(wdt + MATISSE_WDT_MODE_OFF);
	mode = (val & ~(MATISSE_WDT_EXRST_EN | MATISSE_WDT_IRQ_EN | MATISSE_WDT_DUAL_EN)) & 0xffffU;
	mode |= MATISSE_WDT_MODE_EN;
	writel(mode | MATISSE_WDT_MODE_KEY, wdt + MATISSE_WDT_MODE_OFF);
	writel(MATISSE_WDT_RST_KEY, wdt + MATISSE_WDT_RST_OFF);

	early_iounmap(wdt, MATISSE_WDT_SZ);
	matisse_earlylog_put("matisse-earlywdt: armed bootloader mode + 30s warm WDT (mode=0x%x)\n",
			     mode);
}

static void __iomem *matisse_log_base;
static bool matisse_early_map;
static bool matisse_direct_map;

#define MATISSE_PREV_MAX	8192U
static char matisse_prev_ring[MATISSE_PREV_MAX];
static u32 matisse_prev_magic, matisse_prev_cursor, matisse_prev_total, matisse_prev_stage;
static size_t matisse_prev_len;

static void matisse_ring_write(const char *buf, int n)
{
	void __iomem *ring;
	u32 cursor;
	int i;

	if (!matisse_log_base)
		return;

	writel(MATISSE_MAGIC, matisse_log_base + 0x0000);
	cursor = readl(matisse_log_base + 0x0004);
	ring = matisse_log_base + MATISSE_RING_OFF;
	for (i = 0; i < n; i++)
		writeb(buf[i], ring + ((cursor + i) % MATISSE_RING_SZ));
	writel(cursor + n, matisse_log_base + 0x0004);
	writel(readl(matisse_log_base + 0x0008) + n, matisse_log_base + 0x0008);

	/* WDT 硬复位不会刷新 CPU D-Cache，必须主动 clean 到 PoC */
	if (matisse_direct_map)
		dcache_clean_poc((unsigned long)matisse_log_base,
				 (unsigned long)matisse_log_base + MATISSE_LOGSTORE_SZ);
}

void matisse_earlylog_put(const char *fmt, ...)
{
	va_list args;
	char buf[MATISSE_MAX_MSG];
	int n;

	va_start(args, fmt);
	n = vscnprintf(buf, sizeof(buf), fmt, args);
	va_end(args);
	if (n <= 0)
		return;
	matisse_ring_write(buf, n);
}
EXPORT_SYMBOL_GPL(matisse_earlylog_put);

void matisse_earlylog_stage(u32 stage)
{
	if (!matisse_log_base)
		return;
	writel(stage, matisse_log_base + 0x1000);
	matisse_earlylog_put("stage=%u\n", stage);
}
EXPORT_SYMBOL_GPL(matisse_earlylog_stage);

static unsigned int matisse_mirror_cnt;

void matisse_earlylog_printk(const char *fmt, va_list args)
{
	va_list ap;
	char buf[MATISSE_MAX_MSG];
	int n;

	if (!matisse_log_base)
		return;
	va_copy(ap, args);
	n = vscnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	if (n <= 0)
		return;
	matisse_ring_write(buf, n);
	if (++matisse_mirror_cnt % 64 == 0) {
		char hb[32];
		int hn = snprintf(hb, sizeof(hb), "MIRROR:%u\n", matisse_mirror_cnt);

		matisse_ring_write(hb, hn);
	}
}

void __init matisse_earlylog_init(void)
{
	matisse_log_base = early_ioremap(MATISSE_LOGSTORE_PA, MATISSE_LOGSTORE_SZ);
	if (!matisse_log_base) {
		pr_info("matisse-earlylog: early_ioremap 0x%08lx failed\n",
			MATISSE_LOGSTORE_PA);
		return;
	}
	matisse_early_map = true;
	matisse_prev_magic = readl(matisse_log_base + 0x0000);
	matisse_prev_cursor = readl(matisse_log_base + 0x0004);
	matisse_prev_total = readl(matisse_log_base + 0x0008);
	matisse_prev_stage = readl(matisse_log_base + 0x1000);
	if (matisse_prev_magic == MATISSE_MAGIC && matisse_prev_total > 0) {
		u32 avail = min_t(u32, matisse_prev_total, MATISSE_RING_SZ);
		u32 take = min_t(u32, avail, MATISSE_PREV_MAX - 1);
		u32 start = (matisse_prev_cursor - take) % MATISSE_RING_SZ;
		void __iomem *ring = matisse_log_base + MATISSE_RING_OFF;
		u32 i;

		for (i = 0; i < take; i++)
			matisse_prev_ring[i] = readb(ring + ((start + i) % MATISSE_RING_SZ));
		matisse_prev_ring[take] = '\0';
		matisse_prev_len = take;
	}
	writel(MATISSE_MAGIC, matisse_log_base + 0x0000);
	writel(0, matisse_log_base + 0x0004);
	writel(0, matisse_log_base + 0x0008);
	writel(0, matisse_log_base + 0x1000);
	pr_info("matisse-earlylog: MATS ring armed at 0x%08lx\n",
		MATISSE_LOGSTORE_PA);
	matisse_earlylog_stage(1);
	matisse_arm_bootloader_and_warm_wdt();
}

static int matisse_module_nb(struct notifier_block *nb,
			     unsigned long action, void *data)
{
	struct module *mod = data;

	switch (action) {
	case MODULE_STATE_COMING:
	case MODULE_STATE_LIVE:
		matisse_earlylog_put("module: %s\n", mod->name);
		break;
	default:
		break;
	}
	return NOTIFY_OK;
}

static struct notifier_block matisse_nb = {
	.notifier_call = matisse_module_nb,
};

static void __iomem *matisse_wdt_base;
static struct timer_list matisse_deadman_timer;
static struct timer_list matisse_deadman_cpu1_timer;
static atomic_t matisse_deadman_disarmed = ATOMIC_INIT(0);

static void matisse_force_warm_wdt_reboot(const char *tag)
{
	u32 val, mode;

	matisse_earlylog_put("\n[matisse-reboot] %s -> forcing warm WDT reboot to bootloader...\n", tag);
	if (matisse_wdt_base) {
		val = readl(matisse_wdt_base + MATISSE_WDT_NONRST2_OFF);
		writel((val & ~0x0fU) | MATISSE_REBOOT_BOOTLOADER,
		       matisse_wdt_base + MATISSE_WDT_NONRST2_OFF);
		val = readl(matisse_wdt_base + MATISSE_WDT_MODE_OFF);
		mode = (val & ~(MATISSE_WDT_EXRST_EN | MATISSE_WDT_IRQ_EN | MATISSE_WDT_DUAL_EN)) & 0xffffU;
		mode |= MATISSE_WDT_MODE_EN;
		writel(mode | MATISSE_WDT_MODE_KEY, matisse_wdt_base + MATISSE_WDT_MODE_OFF);
		mb();
		for (;;) {
			writel(MATISSE_WDT_SWRST_KEY, matisse_wdt_base + MATISSE_WDT_SWRST_OFF);
			mdelay(5);
		}
	}
}

static void matisse_deadman_cb(struct timer_list *t)
{
	if (atomic_read(&matisse_deadman_disarmed))
		return;
	matisse_force_warm_wdt_reboot("38s deadman timeout");
}

static ssize_t matisse_deadman_show(struct kobject *kobj,
				    struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%s\n",
			atomic_read(&matisse_deadman_disarmed) ? "disarmed" : "armed");
}

static ssize_t matisse_deadman_store(struct kobject *kobj,
				     struct kobj_attribute *attr,
				     const char *buf, size_t count)
{
	unsigned int sec;
	int ret;

	ret = kstrtouint(buf, 10, &sec);
	if (ret)
		return ret;

	if (sec == 0) {
		atomic_set(&matisse_deadman_disarmed, 1);
		timer_delete(&matisse_deadman_timer);
		timer_delete(&matisse_deadman_cpu1_timer);
		if (matisse_wdt_base) {
			u32 val = readl(matisse_wdt_base + MATISSE_WDT_NONRST2_OFF);

			writel(val & ~0x0fU,
			       matisse_wdt_base + MATISSE_WDT_NONRST2_OFF);
		}
		pr_info("matisse-earlylog: deadman timer disarmed, cleared bootloader flag\n");
	} else {
		if (sec > 86400)
			sec = 86400;
		if (matisse_wdt_base) {
			u32 val = readl(matisse_wdt_base + MATISSE_WDT_NONRST2_OFF);

			writel((val & ~0x0fU) | MATISSE_REBOOT_BOOTLOADER,
			       matisse_wdt_base + MATISSE_WDT_NONRST2_OFF);
		}
		atomic_set(&matisse_deadman_disarmed, 0);
		mod_timer(&matisse_deadman_timer,
			  jiffies + msecs_to_jiffies(sec * 1000U));
		mod_timer(&matisse_deadman_cpu1_timer,
			  jiffies + msecs_to_jiffies((sec + 2U) * 1000U));
		pr_info("matisse-earlylog: deadman re-armed for %us\n", sec);
	}
	return count;
}

static struct kobj_attribute matisse_deadman_attr =
	__ATTR(matisse_deadman, 0644, matisse_deadman_show, matisse_deadman_store);

static int matisse_panic_cb(struct notifier_block *nb,
			    unsigned long event, void *ptr)
{
	matisse_force_warm_wdt_reboot(ptr ? (const char *)ptr : "kernel panic");
	return NOTIFY_DONE;
}

static struct notifier_block matisse_panic_nb = {
	.notifier_call = matisse_panic_cb,
	.priority = INT_MIN,
};

static int matisse_reboot_cb(struct notifier_block *nb,
			     unsigned long code, void *unused)
{
	if (code == SYS_RESTART && matisse_wdt_base) {
		u32 val = readl(matisse_wdt_base + MATISSE_WDT_MODE_OFF) & 0xffffU;
		u32 mode = (val & ~(MATISSE_WDT_MODE_EN | MATISSE_WDT_IRQ_EN |
				    MATISSE_WDT_DUAL_EN)) | MATISSE_WDT_EXRST_EN;
		u32 nr2 = readl(matisse_wdt_base + MATISSE_WDT_NONRST2_OFF);

		/* 标记 RGU_STAGE_KERNEL (bits[27:26]=1)，严禁改动低 8 位 BootNext/Fastboot */
		nr2 = (nr2 & ~GENMASK(27, 26)) | BIT(26);
		writel(nr2, matisse_wdt_base + MATISSE_WDT_NONRST2_OFF);
		writel(mode | MATISSE_WDT_MODE_KEY,
		       matisse_wdt_base + MATISSE_WDT_MODE_OFF);
		mb();
	}
	return NOTIFY_DONE;
}

static struct notifier_block matisse_reboot_nb = {
	.notifier_call = matisse_reboot_cb,
};

static int __init matisse_earlylog_core_init(void)
{
	void *perm;

	if (matisse_early_map) {
		void __iomem *old_early = matisse_log_base;

		perm = memremap(MATISSE_LOGSTORE_PA, MATISSE_LOGSTORE_SZ, MEMREMAP_WB);
		if (perm) {
			matisse_log_base = perm;
			matisse_early_map = false;
			matisse_direct_map = true;
			early_iounmap(old_early, MATISSE_LOGSTORE_SZ);
			dcache_clean_poc((unsigned long)matisse_log_base,
					 (unsigned long)matisse_log_base +
					 MATISSE_LOGSTORE_SZ);
			matisse_earlylog_put("matisse-earlylog: permanent mapping armed\n");
		}
	}
	matisse_earlylog_put("matisse-earlylog built-in init\n");
	register_module_notifier(&matisse_nb);
	matisse_wdt_base = ioremap(MATISSE_WDT_PA, MATISSE_WDT_SZ);
	register_reboot_notifier(&matisse_reboot_nb);
	atomic_notifier_chain_register(&panic_notifier_list, &matisse_panic_nb);
	timer_setup(&matisse_deadman_timer, matisse_deadman_cb, 0);
	mod_timer(&matisse_deadman_timer, jiffies + msecs_to_jiffies(38000));
	pr_info("matisse-earlylog: 38s deadman warm-reboot timer armed\n");
	return 0;
}
core_initcall(matisse_earlylog_core_init);

static int __init matisse_earlylog_subsys_init(void)
{
	timer_setup(&matisse_deadman_cpu1_timer, matisse_deadman_cb, 0);
	if (cpu_online(1)) {
		matisse_deadman_cpu1_timer.expires = jiffies + msecs_to_jiffies(40000);
		add_timer_on(&matisse_deadman_cpu1_timer, 1);
		pr_info("matisse-earlylog: CPU1 40s backup deadman armed\n");
	}
	if (sysfs_create_file(kernel_kobj, &matisse_deadman_attr.attr))
		pr_warn("matisse-earlylog: failed to create /sys/kernel/matisse_deadman\n");
	return 0;
}
subsys_initcall(matisse_earlylog_subsys_init);

static int matisse_earlylog_prev_show(struct seq_file *s, void *unused)
{
	seq_printf(s, "prev_magic=0x%08x prev_cursor=%u prev_total=%u prev_stage=%u prev_len=%zu\n",
		   matisse_prev_magic, matisse_prev_cursor, matisse_prev_total,
		   matisse_prev_stage, matisse_prev_len);
	if (matisse_prev_len > 0) {
		seq_puts(s, "--- prev_ring ---\n");
		seq_write(s, matisse_prev_ring, matisse_prev_len);
		seq_putc(s, '\n');
	}
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(matisse_earlylog_prev);

static int __init matisse_earlylog_debugfs_init(void)
{
	debugfs_create_file("matisse_earlylog_prev", 0444, NULL, NULL,
			    &matisse_earlylog_prev_fops);
	return 0;
}
late_initcall(matisse_earlylog_debugfs_init);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Redmi K50 Pro (matisse) early boot ring logger");
