// SPDX-License-Identifier: GPL-2.0-only
/*
 * ET7480 USB Type-C analog audio switch driver (Linux 7.3 mainline port).
 * Based on xiaomi-daumier-s-oss sound/soc/et7480/et7480.c, decoupled from
 * downstream 5.10 tcpci_core.h.
 */
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/notifier.h>
#include <linux/of.h>
#include <linux/pinctrl/consumer.h>
#include <linux/regmap.h>

#define ET7480_SWITCH_SETTINGS		0x04
#define ET7480_SWITCH_CONTROL		0x05
#define ET7480_SWITCH_STATUS1		0x07
#define ET7480_SLOW_L			0x08
#define ET7480_SLOW_R			0x09
#define ET7480_SLOW_MIC			0x0A
#define ET7480_SLOW_SENSE		0x0B
#define ET7480_SLOW_GND			0x0C
#define ET7480_DELAY_L_R		0x0D
#define ET7480_DELAY_L_MIC		0x0E
#define ET7480_DELAY_L_SENSE		0x0F
#define ET7480_DELAY_L_AGND		0x10
#define ET7480_RESET			0x1E

enum et_function {
	ET_MIC_GND_SWAP,
	ET_USBC_ORIENTATION_CC1,
	ET_USBC_ORIENTATION_CC2,
	ET_USBC_DISPLAYPORT_DISCONNECTED,
	ET_EVENT_MAX,
};

struct et7480_priv {
	struct regmap *regmap;
	struct device *dev;
	struct blocking_notifier_head et7480_notifier;
	struct mutex lock;
	struct pinctrl *pinctrl;
	struct pinctrl_state *uart_enable;
	struct pinctrl_state *uart_disable;
};

static const struct regmap_config et7480_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = ET7480_RESET,
};

static struct et7480_priv *et7480_get_priv(struct device_node *node)
{
	struct i2c_client *client;
	struct et7480_priv *priv;

	if (!node)
		return NULL;
	client = of_find_i2c_device_by_node(node);
	if (!client)
		return NULL;
	priv = i2c_get_clientdata(client);
	put_device(&client->dev);
	return priv;
}

int et7480_reg_notifier(struct notifier_block *nb, struct device_node *node)
{
	struct et7480_priv *priv = et7480_get_priv(node);

	if (!priv)
		return -ENODEV;
	return blocking_notifier_chain_register(&priv->et7480_notifier, nb);
}
EXPORT_SYMBOL(et7480_reg_notifier);

int et7480_unreg_notifier(struct notifier_block *nb, struct device_node *node)
{
	struct et7480_priv *priv = et7480_get_priv(node);

	if (!priv)
		return -ENODEV;
	return blocking_notifier_chain_unregister(&priv->et7480_notifier, nb);
}
EXPORT_SYMBOL(et7480_unreg_notifier);

int et7480_switch_event(struct device_node *node, enum et_function event)
{
	struct et7480_priv *priv = et7480_get_priv(node);

	if (!priv)
		return -ENODEV;

	mutex_lock(&priv->lock);
	switch (event) {
	case ET_MIC_GND_SWAP:
		regmap_update_bits(priv->regmap, ET7480_SWITCH_CONTROL, 0x03, 0x00);
		regmap_update_bits(priv->regmap, ET7480_SWITCH_SETTINGS, 0x03, 0x03);
		break;
	case ET_USBC_ORIENTATION_CC1:
		regmap_write(priv->regmap, ET7480_SWITCH_SETTINGS, 0x98);
		regmap_write(priv->regmap, ET7480_SWITCH_CONTROL, 0x18);
		break;
	case ET_USBC_ORIENTATION_CC2:
		regmap_write(priv->regmap, ET7480_SWITCH_SETTINGS, 0x98);
		regmap_write(priv->regmap, ET7480_SWITCH_CONTROL, 0x1B);
		break;
	case ET_USBC_DISPLAYPORT_DISCONNECTED:
	default:
		regmap_write(priv->regmap, ET7480_SWITCH_SETTINGS, 0x98);
		regmap_write(priv->regmap, ET7480_SWITCH_CONTROL, 0x18);
		break;
	}
	mutex_unlock(&priv->lock);
	return 0;
}
EXPORT_SYMBOL(et7480_switch_event);

static int et7480_probe(struct i2c_client *i2c)
{
	struct et7480_priv *priv;
	unsigned int val = 0;

	priv = devm_kzalloc(&i2c->dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	priv->dev = &i2c->dev;
	mutex_init(&priv->lock);
	BLOCKING_INIT_NOTIFIER_HEAD(&priv->et7480_notifier);

	priv->regmap = devm_regmap_init_i2c(i2c, &et7480_regmap_config);
	if (IS_ERR(priv->regmap))
		return dev_err_probe(&i2c->dev, PTR_ERR(priv->regmap),
				     "failed to init regmap\n");

	i2c_set_clientdata(i2c, priv);

	/* Default safe USB mode so ADB/Type-C data stays connected */
	if (!regmap_read(priv->regmap, ET7480_SWITCH_SETTINGS, &val)) {
		regmap_write(priv->regmap, ET7480_SWITCH_SETTINGS, 0x98);
		regmap_write(priv->regmap, ET7480_SWITCH_CONTROL, 0x18);
		dev_info(&i2c->dev, "et7480 ready (initial settings=0x%02x)\n", val);
	} else {
		dev_warn(&i2c->dev, "et7480 i2c read failed, continuing\n");
	}

	priv->pinctrl = devm_pinctrl_get(&i2c->dev);
	if (!IS_ERR(priv->pinctrl)) {
		priv->uart_disable = pinctrl_lookup_state(priv->pinctrl, "uart_disable");
		if (!IS_ERR(priv->uart_disable))
			pinctrl_select_state(priv->pinctrl, priv->uart_disable);
	}

	return 0;
}

static void et7480_remove(struct i2c_client *i2c)
{
	struct et7480_priv *priv = i2c_get_clientdata(i2c);

	if (priv && priv->regmap) {
		regmap_write(priv->regmap, ET7480_SWITCH_SETTINGS, 0x98);
		regmap_write(priv->regmap, ET7480_SWITCH_CONTROL, 0x18);
	}
}

static const struct of_device_id et7480_of_match[] = {
	{ .compatible = "mediatek,et7480-audioswitch" },
	{ }
};
MODULE_DEVICE_TABLE(of, et7480_of_match);

static const struct i2c_device_id et7480_id[] = {
	{ "et7480", 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, et7480_id);

static struct i2c_driver et7480_driver = {
	.driver = {
		.name = "et7480-audioswitch",
		.of_match_table = et7480_of_match,
	},
	.probe = et7480_probe,
	.remove = et7480_remove,
	.id_table = et7480_id,
};
module_i2c_driver(et7480_driver);

MODULE_DESCRIPTION("ET7480 USB Type-C analog audio switch driver");
MODULE_LICENSE("GPL");
