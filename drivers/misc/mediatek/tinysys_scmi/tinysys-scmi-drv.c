// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2021 MediaTek Inc.
 * Adapted for Linux 7.3 arm_scmi core.
 */

#include <linux/device.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/scmi_protocol.h>

#include "tinysys-scmi.h"

static struct scmi_tinysys_info_st *t_info;
static const struct scmi_tinysys_proto_ops *tinysys_ops;

static f_handler_t cb_array[SCMI_TINYSYS_CB_MAX];

struct scmi_tinysys_info_st *get_scmi_tinysys_info(void)
{
	return t_info;
}
EXPORT_SYMBOL(get_scmi_tinysys_info);

int scmi_tinysys_common_set(const struct scmi_protocol_handle *ph, u32 feature_id,
			    u32 p1, u32 p2, u32 p3, u32 p4, u32 p5)
{
	if (!tinysys_ops || !ph)
		return -ENODEV;
	return tinysys_ops->common_set(ph, feature_id, p1, p2, p3, p4, p5);
}
EXPORT_SYMBOL(scmi_tinysys_common_set);

int scmi_tinysys_common_get(const struct scmi_protocol_handle *ph, u32 feature_id,
			    u32 p1, struct scmi_tinysys_status *rvalue)
{
	if (!tinysys_ops || !ph)
		return -ENODEV;
	return tinysys_ops->common_get(ph, feature_id, p1, rvalue);
}
EXPORT_SYMBOL(scmi_tinysys_common_get);

static int scmi_tinysys_notifier_fn(struct notifier_block *nb,
				    unsigned long action, void *data)
{
	struct scmi_tinysys_notifier_report *r = data;
	scmi_tinysys_report *report = (scmi_tinysys_report *)&r->f_id;
	f_handler_t func;

	if (r->f_id < SCMI_TINYSYS_CB_MAX) {
		func = cb_array[r->f_id];
		if (func)
			func(r->f_id, report);
	}
	return NOTIFY_OK;
}

static struct notifier_block tinysys_nb = {
	.notifier_call = scmi_tinysys_notifier_fn,
};

int scmi_tinysys_event_notify(u32 feature_id, u32 notify_enable)
{
	int ret;
	u32 f_id = feature_id;
	const struct scmi_handle *handle;

	if (!t_info || !t_info->sdev || !t_info->sdev->handle)
		return -ENODEV;

	handle = t_info->sdev->handle;
	if (notify_enable) {
		ret = handle->notify_ops->event_notifier_register(
			handle, SCMI_PROTOCOL_TINYSYS,
			SCMI_EVENT_TINYSYS_NOTIFIER, &f_id, &tinysys_nb);
		if (ret)
			pr_notice("scmi event_notifier_register f_id:%u ret:%d\n",
				  f_id, ret);
	} else {
		ret = handle->notify_ops->event_notifier_unregister(
			handle, SCMI_PROTOCOL_TINYSYS,
			SCMI_EVENT_TINYSYS_NOTIFIER, &f_id, &tinysys_nb);
		if (ret)
			pr_notice("scmi event_notifier_unregister f_id:%u ret:%d\n",
				  f_id, ret);
	}
	return ret;
}
EXPORT_SYMBOL(scmi_tinysys_event_notify);

void scmi_tinysys_register_event_notifier(u32 feature_id, f_handler_t hand)
{
	if (feature_id < SCMI_TINYSYS_CB_MAX)
		cb_array[feature_id] = hand;
	else
		pr_notice("feature_id %u >= SCMI_TINYSYS_CB_MAX\n", feature_id);
}
EXPORT_SYMBOL(scmi_tinysys_register_event_notifier);

static int scmi_tinysys_probe(struct scmi_device *sdev)
{
	struct device *dev = &sdev->dev;
	const struct scmi_handle *handle = sdev->handle;
	struct scmi_protocol_handle *ph = NULL;
	int ret;

	if (!handle || !handle->version)
		return -ENODEV;

	dev_info(dev, "scmi_tinysys_probe: vendor='%s' sub='%s' impl=0x%x\n",
		 handle->version->vendor_id,
		 handle->version->sub_vendor_id,
		 handle->version->impl_ver);

	ret = scmi_tinysys_register(handle->version->vendor_id);
	if (ret && ret != -EEXIST) {
		dev_err(dev, "scmi_tinysys_register failed: %d\n", ret);
		return ret;
	}

	tinysys_ops = handle->devm_protocol_get(sdev, SCMI_PROTOCOL_TINYSYS, &ph);
	if (IS_ERR(tinysys_ops)) {
		ret = PTR_ERR(tinysys_ops);
		tinysys_ops = NULL;
		dev_err(dev, "devm_protocol_get(0x80) failed: %d\n", ret);
		return ret;
	}

	t_info = devm_kzalloc(dev, sizeof(*t_info), GFP_KERNEL);
	if (!t_info)
		return -ENOMEM;

	t_info->sdev = sdev;
	t_info->ph = ph;

	dev_info(dev, "scmi_tinysys_probe: ready (proto=0x%x)\n",
		 SCMI_PROTOCOL_TINYSYS);
	return 0;
}

static const struct scmi_device_id scmi_id_table[] = {
	{ SCMI_PROTOCOL_TINYSYS, "tinysys" },
	{ },
};
MODULE_DEVICE_TABLE(scmi, scmi_id_table);

static struct scmi_driver scmi_tinysys_driver = {
	.name = "scmi-tinysys",
	.probe = scmi_tinysys_probe,
	.id_table = scmi_id_table,
};
module_scmi_driver(scmi_tinysys_driver);

MODULE_DESCRIPTION("SCMI tinysys driver");
MODULE_LICENSE("GPL");
