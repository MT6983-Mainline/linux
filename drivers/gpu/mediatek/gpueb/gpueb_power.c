// SPDX-License-Identifier: GPL-2.0
/*
 * MT6895 GPUEB power handshake for mainline panthor.
 *
 * This is the minimal client needed by the Mali CSF driver: tell the GPUEB
 * firmware where the shared status/debug memory is, then ask it to release
 * the GPU for MCU boot.
 */

#include <linux/debugfs.h>
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/moduleparam.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/printk.h>
#include <linux/seq_file.h>
#include <linux/soc/mediatek/mt6895_gpueb.h>
#include <linux/soc/mediatek/mtk_tinysys_ipi.h>

#include "gpueb_ipi.h"
#include "gpueb_reserved_mem.h"
#include "gpufreq_ipi.h"

static DEFINE_MUTEX(gpueb_power_lock);
static struct gpufreq_ipi_data gpueb_power_recv_msg;
static int gpueb_power_channel = -1;
static bool gpueb_power_registered;
static bool g_gpueb_powered;
static void __iomem *g_mfg_top_base;
static unsigned int mfg_slc_policy = 1;

/* 复刻原厂 gpufreq_mt6983.c:__gpufreq_slc_control() 的 group0..15 SLC 策略表 */
static void gpueb_config_mfg_slc_locked(void)
{
	u32 before6, after6, g6_val;
	u32 i;

	if (!g_mfg_top_base)
		g_mfg_top_base = ioremap(0x13fbf000, 0x1000);
	if (!g_mfg_top_base)
		return;

	if (mfg_slc_policy == 0)
		return;

	before6 = readl(g_mfg_top_base + 0x748);
	/* group0: default bypass，确保 PBHA=0 时等价原厂默认行为 */
	writel(0x00000000, g_mfg_top_base + 0x700);
	g6_val = (mfg_slc_policy == 2) ? 0x0600E006 : 0x06002006;

	for (i = 1; i <= 15; i++) {
		u32 off = 0x704 + (i - 1) * 0xC;
		u32 val = (i == 6) ? g6_val : (0x0600A000U | i);

		writel(0xFFFFFFFF, g_mfg_top_base + off);
		writel(0xFFFFFFFF, g_mfg_top_base + off + 4);
		writel(val, g_mfg_top_base + off + 8);
	}

	after6 = readl(g_mfg_top_base + 0x748);
	pr_info("MATISSE-GPUEB: MFG_SLC policy=%u group6 0x%08x -> 0x%08x\n",
		mfg_slc_policy, before6, after6);
}

static int gpueb_mfg_slc_policy_set(const char *val, const struct kernel_param *kp)
{
	unsigned int new_val;
	int ret;

	ret = kstrtouint(val, 0, &new_val);
	if (ret)
		return ret;
	if (new_val > 2)
		return -EINVAL;

	mutex_lock(&gpueb_power_lock);
	mfg_slc_policy = new_val;
	if (g_gpueb_powered && g_mfg_top_base && new_val != 0)
		gpueb_config_mfg_slc_locked();
	mutex_unlock(&gpueb_power_lock);
	return 0;
}

static const struct kernel_param_ops gpueb_mfg_slc_policy_ops = {
	.set = gpueb_mfg_slc_policy_set,
	.get = param_get_uint,
};
module_param_cb(mfg_slc_policy, &gpueb_mfg_slc_policy_ops, &mfg_slc_policy, 0644);
MODULE_PARM_DESC(mfg_slc_policy, "MFG_TOP_CONFIG SLC policy: 0=skip 1=group6 W-alloc/R-cache(0x06002006) 2=group6 RW-alloc(0x0600E006)");

/*
 * Debug view straight into the EB's shared status page: whatever the
 * firmware believes the current OPP indexes, frequencies, voltages and
 * limiters are. Field order mirrors downstream's struct
 * gpufreq_shared_status.
 */
static int gpueb_gpufreq_status_show(struct seq_file *s, void *unused)
{
	static const char * const names[] = {
		"cur_oppidx_gpu", "cur_oppidx_stack", "opp_num_gpu",
		"opp_num_stack", "cur_fgpu", "cur_fstack", "cur_vgpu",
		"cur_vstack", "cur_vsram_gpu", "cur_vsram_stack",
		"cur_power_gpu", "cur_power_stack", "max_power_gpu",
		"max_power_stack", "min_power_gpu", "min_power_stack",
		"cur_ceiling_gpu", "cur_floor_gpu", "cur_ceiling_stack",
		"cur_floor_stack", "cur_c_limiter_gpu", "cur_f_limiter_gpu",
		"cur_c_limiter_stack", "cur_f_limiter_stack", "power_control",
		"dvfs_state", "shader_present", "power_count", "aging_enable",
		"avs_enable", "sb_version", "ptp_version",
	};
	phys_addr_t va = gpueb_get_reserve_mem_virt_by_name("MEM_ID_GPUFREQ");
	u32 *p = (u32 *)(uintptr_t)va;
	unsigned int i;

	if (!va || IS_ERR_VALUE(va)) {
		seq_puts(s, "MEM_ID_GPUFREQ not available\n");
		return 0;
	}

	BUILD_BUG_ON(ARRAY_SIZE(names) != 32);
	for (i = 0; i < ARRAY_SIZE(names); i++)
		seq_printf(s, "%-20s %11d (0x%08x)\n", names[i],
			   (int)p[i], p[i]);

	seq_puts(s, "-- raw --\n");
	for (i = 0; i < 64; i++)
		seq_printf(s, "%08x%c", p[i], (i % 8 == 7) ? '\n' : ' ');

	return 0;
}
DEFINE_SHOW_ATTRIBUTE(gpueb_gpufreq_status);

static int gpueb_power_init_locked(void)
{
	struct gpufreq_ipi_data msg = {};
	phys_addr_t shared_mem_pa;
	phys_addr_t shared_mem_size;
	int ret;

	if (gpueb_power_registered)
		return 0;

	if (!gpueb_ipidev.ipi_inited)
		return -EPROBE_DEFER;

	gpueb_power_channel = gpueb_get_send_PIN_ID_by_name("IPI_ID_GPUFREQ");
	if (gpueb_power_channel < 0)
		return -ENODEV;

	ret = mtk_ipi_register(&gpueb_ipidev, gpueb_power_channel, NULL, NULL,
			       &gpueb_power_recv_msg);
	if (ret != IPI_ACTION_DONE && ret != IPI_DUPLEX)
		return -EIO;

	shared_mem_pa = gpueb_get_reserve_mem_phys_by_name("MEM_ID_GPUFREQ");
	shared_mem_size = gpueb_get_reserve_mem_size_by_name("MEM_ID_GPUFREQ");
	if (!shared_mem_pa || !shared_mem_size)
		return -ENOMEM;

	msg.cmd_id = CMD_INIT_SHARED_MEM;
	msg.u.addr.status_base = shared_mem_pa;
	msg.u.addr.status_size = GPUFREQ_STATUS_MEM_SZ;
	msg.u.addr.debug_base = shared_mem_pa + GPUFREQ_STATUS_MEM_SZ;
	msg.u.addr.debug_size = shared_mem_size - GPUFREQ_STATUS_MEM_SZ;

	ret = mtk_ipi_send_compl(&gpueb_ipidev, gpueb_power_channel,
				 IPI_SEND_POLLING, &msg,
				 GPUFREQ_IPI_DATA_LEN, IPI_TIMEOUT_MS);
	if (ret != IPI_ACTION_DONE)
		return -EIO;

	gpueb_power_registered = true;
	debugfs_create_file("gpueb_gpufreq_status", 0444, NULL, NULL,
			    &gpueb_gpufreq_status_fops);
	pr_info("MATISSE-GPUEB: CMD_INIT_SHARED_MEM done\n");
	return 0;
}



static int gpueb_power_commit_locked(int target, int oppidx)
{
	struct gpufreq_ipi_data msg = {};
	static unsigned int commit_count;
	int ret;

	msg.cmd_id = CMD_COMMIT;
	msg.target = target;
	msg.u.oppidx = oppidx;

	ret = mtk_ipi_send_compl(&gpueb_ipidev, gpueb_power_channel,
				 IPI_SEND_POLLING, &msg,
				 GPUFREQ_IPI_DATA_LEN, IPI_TIMEOUT_MS);
	if (ret != IPI_ACTION_DONE)
		return -EIO;

	if (commit_count++ < 64)
		pr_info("MATISSE-GPUEB: COMMIT target=%u idx=%d transport=%d ack=%d\n",
			target, oppidx, ret, gpueb_power_recv_msg.u.return_value);

	if (gpueb_power_recv_msg.u.return_value < 0)
		return gpueb_power_recv_msg.u.return_value;

	return 0;
}


bool mt6895_gpueb_available(void)
{
	struct device_node *np;
	bool available;

	np = of_find_compatible_node(NULL, NULL, "mediatek,gpueb");
	available = np != NULL;
	of_node_put(np);

	return available;
}
EXPORT_SYMBOL_GPL(mt6895_gpueb_available);

static void gpueb_enable_mfg_timestamp(void)
{
	u32 before, after;

	if (!g_mfg_top_base)
		g_mfg_top_base = ioremap(0x13fbf000, 0x1000);
	if (!g_mfg_top_base) {
		pr_warn("MATISSE-GPUEB: ioremap 0x13fbf000 failed\n");
		return;
	}

	before = readl(g_mfg_top_base + 0x130);
	writel(0x00000003, g_mfg_top_base + 0x130);
	after = readl(g_mfg_top_base + 0x130);
	pr_info("MATISSE-GPUEB: MFG_TIMESTAMP 0x%08x -> 0x%08x\n",
		before, after);
	if (mfg_slc_policy != 0)
		gpueb_config_mfg_slc_locked();
}

int mt6895_gpueb_power_control(unsigned int power_on)
{
	struct gpufreq_ipi_data msg = {};
	int ret;

	mutex_lock(&gpueb_power_lock);

	ret = gpueb_power_init_locked();
	if (ret)
		goto out;

	if (power_on && g_gpueb_powered) {
		gpueb_enable_mfg_timestamp();
		ret = 0;
		goto out;
	}

	msg.cmd_id = CMD_POWER_CONTROL;
	msg.u.power_state = power_on ? POWER_ON : POWER_OFF;

	ret = mtk_ipi_send_compl(&gpueb_ipidev, gpueb_power_channel,
				 IPI_SEND_POLLING, &msg,
				 GPUFREQ_IPI_DATA_LEN, IPI_TIMEOUT_MS);
	if (ret != IPI_ACTION_DONE) {
		ret = -EIO;
		goto out;
	}

	if (gpueb_power_recv_msg.u.return_value < 0)
		ret = gpueb_power_recv_msg.u.return_value;
	else
		ret = 0;

	pr_info("MATISSE-GPUEB: power_control(%u) ret=%d\n", power_on, ret);
	if (!ret) {
		g_gpueb_powered = !!power_on;
		if (power_on)
			gpueb_enable_mfg_timestamp();
	}

out:
	mutex_unlock(&gpueb_power_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(mt6895_gpueb_power_control);

int mt6895_gpueb_power_on(void)
{
	return mt6895_gpueb_power_control(true);
}
EXPORT_SYMBOL_GPL(mt6895_gpueb_power_on);

int mt6895_gpueb_commit(unsigned int target, unsigned int oppidx)
{
	int ret;

	mutex_lock(&gpueb_power_lock);

	ret = gpueb_power_init_locked();
	if (!ret)
		ret = gpueb_power_commit_locked(target, oppidx);

	mutex_unlock(&gpueb_power_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(mt6895_gpueb_commit);
