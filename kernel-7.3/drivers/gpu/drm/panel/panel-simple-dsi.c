// SPDX-License-Identifier: GPL-2.0-only
/*
 * Generic Device-Tree driven MIPI DSI panel driver ("simple-panel-dsi").
 *
 * Compatible with Rockchip simple-panel-dsi DT bindings:
 *   dsi,flags, dsi,format, dsi,lanes, display-timings,
 *   panel-init-sequence, panel-exit-sequence,
 *   prepare-delay-ms, reset-delay-ms, init-delay-ms,
 *   enable-delay-ms, disable-delay-ms, unprepare-delay-ms.
 */

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>

#include <drm/drm_connector.h>
#include <drm/drm_mipi_dsi.h>
#include <drm/drm_modes.h>
#include <drm/drm_panel.h>

#include <video/mipi_display.h>
#include <video/of_display_timing.h>

struct panel_cmd_header {
	u8 data_type;
	u8 delay_ms;
	u8 payload_len;
} __packed;

struct panel_cmd_desc {
	struct panel_cmd_header header;
	const u8 *payload;
};

struct panel_cmd_seq {
	struct panel_cmd_desc *cmds;
	unsigned int cmd_cnt;
};

struct simple_dsi_panel {
	struct drm_panel panel;
	struct mipi_dsi_device *dsi;
	struct regulator *power;
	struct gpio_desc *enable_gpio;
	struct gpio_desc *reset_gpio;

	struct drm_display_mode mode;
	u32 width_mm;
	u32 height_mm;
	u32 bpc;

	u32 prepare_delay_ms;
	u32 reset_delay_ms;
	u32 init_delay_ms;
	u32 enable_delay_ms;
	u32 disable_delay_ms;
	u32 unprepare_delay_ms;

	struct panel_cmd_seq init_seq;
	struct panel_cmd_seq exit_seq;
};

static bool debug = IS_ENABLED(CONFIG_DRM_PANEL_SIMPLE_DSI_DEBUG);
module_param(debug, bool, 0644);
MODULE_PARM_DESC(debug, "Log power/reset timing, DSI command sequence, and DCS readback");

static int parse_cmd_seq(struct device *dev, const char *prop_name,
			 struct panel_cmd_seq *seq)
{
	const u8 *data;
	int len, cnt = 0, i = 0;
	u8 *buf;

	data = of_get_property(dev->of_node, prop_name, &len);
	if (!data || len <= 0)
		return 0;

	buf = devm_kmemdup(dev, data, len, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;

	/* First pass: validate and count commands */
	while (i < len) {
		const struct panel_cmd_header *hdr;

		if (len - i < sizeof(*hdr)) {
			dev_err(dev, "%s: truncated header at offset %d\n",
				prop_name, i);
			return -EINVAL;
		}
		hdr = (const struct panel_cmd_header *)(buf + i);
		i += sizeof(*hdr);
		if (len - i < hdr->payload_len) {
			dev_err(dev, "%s: truncated payload at offset %d\n",
				prop_name, i);
			return -EINVAL;
		}
		i += hdr->payload_len;
		cnt++;
	}

	seq->cmds = devm_kcalloc(dev, cnt, sizeof(*seq->cmds), GFP_KERNEL);
	if (!seq->cmds)
		return -ENOMEM;
	seq->cmd_cnt = cnt;

	/* Second pass: populate descriptors */
	i = 0;
	cnt = 0;
	while (i < len) {
		const struct panel_cmd_header *hdr =
			(const struct panel_cmd_header *)(buf + i);

		seq->cmds[cnt].header = *hdr;
		i += sizeof(*hdr);
		seq->cmds[cnt].payload = buf + i;
		i += hdr->payload_len;
		cnt++;
	}

	return 0;
}

static int send_cmd_seq(struct mipi_dsi_device *dsi,
			const struct panel_cmd_seq *seq)
{
	unsigned int i;
	ssize_t ret;

	for (i = 0; i < seq->cmd_cnt; i++) {
		const struct panel_cmd_desc *cmd = &seq->cmds[i];
		u8 dt = cmd->header.data_type;
		u8 len = cmd->header.payload_len;

		switch (dt) {
		case MIPI_DSI_DCS_SHORT_WRITE:
		case MIPI_DSI_DCS_SHORT_WRITE_PARAM:
		case MIPI_DSI_DCS_LONG_WRITE:
			ret = mipi_dsi_dcs_write_buffer(dsi, cmd->payload, len);
			break;
		case MIPI_DSI_GENERIC_SHORT_WRITE_0_PARAM:
		case MIPI_DSI_GENERIC_SHORT_WRITE_1_PARAM:
		case MIPI_DSI_GENERIC_SHORT_WRITE_2_PARAM:
		case MIPI_DSI_GENERIC_LONG_WRITE:
			ret = mipi_dsi_generic_write(dsi, cmd->payload, len);
			break;
		default:
			dev_err(&dsi->dev, "unsupported DSI cmd type 0x%02x\n", dt);
			return -EINVAL;
		}

		if (ret < 0) {
			dev_err(&dsi->dev,
				"failed to send DSI cmd[%u] type 0x%02x: %zd\n",
				i, dt, ret);
			return ret;
		}

		if (debug)
			dev_info(&dsi->dev,
				 "DSI cmd[%u]: type=0x%02x delay=%ums payload=%*ph (ret=%zd)\n",
				 i, dt, cmd->header.delay_ms, len, cmd->payload, ret);

		if (cmd->header.delay_ms)
			msleep(cmd->header.delay_ms);
	}

	return 0;
}

static void simple_dsi_log_readback(struct mipi_dsi_device *dsi)
{
	static const u8 regs[] = { MIPI_DCS_GET_POWER_MODE, 0xb0, 0xb1 };
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(regs); i++) {
		u8 val = 0;
		ssize_t ret = mipi_dsi_dcs_read(dsi, regs[i], &val, sizeof(val));

		if (ret == sizeof(val))
			dev_info(&dsi->dev, "DCS read 0x%02x: 0x%02x\n",
				 regs[i], val);
		else
			dev_warn(&dsi->dev, "DCS read 0x%02x failed: %zd\n",
				 regs[i], ret);
	}
}

static int simple_dsi_prepare(struct drm_panel *panel)
{
	struct simple_dsi_panel *ctx =
		container_of(panel, struct simple_dsi_panel, panel);
	int ret;

	if (ctx->reset_gpio)
		gpiod_set_value_cansleep(ctx->reset_gpio, 1);

	if (ctx->power) {
		ret = regulator_enable(ctx->power);
		if (ret)
			return ret;
	}

	if (ctx->enable_gpio)
		gpiod_set_value_cansleep(ctx->enable_gpio, 1);

	if (ctx->prepare_delay_ms) {
		if (debug)
			dev_info(panel->dev, "power enabled, waiting %u ms\n",
				 ctx->prepare_delay_ms);
		msleep(ctx->prepare_delay_ms);
	}

	if (ctx->reset_gpio) {
		gpiod_set_value_cansleep(ctx->reset_gpio, 1);
		if (ctx->reset_delay_ms) {
			if (debug)
				dev_info(panel->dev, "reset asserted for %u ms\n",
					 ctx->reset_delay_ms);
			msleep(ctx->reset_delay_ms);
		}
		gpiod_set_value_cansleep(ctx->reset_gpio, 0);
	}

	if (ctx->init_delay_ms) {
		if (debug)
			dev_info(panel->dev, "reset released, waiting %u ms before init\n",
				 ctx->init_delay_ms);
		msleep(ctx->init_delay_ms);
	}

	ret = send_cmd_seq(ctx->dsi, &ctx->init_seq);
	if (ret) {
		if (ctx->reset_gpio)
			gpiod_set_value_cansleep(ctx->reset_gpio, 1);
		if (ctx->enable_gpio)
			gpiod_set_value_cansleep(ctx->enable_gpio, 0);
		if (ctx->power)
			regulator_disable(ctx->power);
		return ret;
	}

	if (debug)
		simple_dsi_log_readback(ctx->dsi);

	return 0;
}

static int simple_dsi_enable(struct drm_panel *panel)
{
	struct simple_dsi_panel *ctx =
		container_of(panel, struct simple_dsi_panel, panel);

	if (ctx->enable_delay_ms)
		msleep(ctx->enable_delay_ms);

	return 0;
}

static int simple_dsi_disable(struct drm_panel *panel)
{
	struct simple_dsi_panel *ctx =
		container_of(panel, struct simple_dsi_panel, panel);

	if (ctx->disable_delay_ms)
		msleep(ctx->disable_delay_ms);

	return 0;
}

static int simple_dsi_unprepare(struct drm_panel *panel)
{
	struct simple_dsi_panel *ctx =
		container_of(panel, struct simple_dsi_panel, panel);

	if (ctx->exit_seq.cmd_cnt)
		send_cmd_seq(ctx->dsi, &ctx->exit_seq);

	if (ctx->reset_gpio)
		gpiod_set_value_cansleep(ctx->reset_gpio, 1);

	if (ctx->enable_gpio)
		gpiod_set_value_cansleep(ctx->enable_gpio, 0);

	if (ctx->power)
		regulator_disable(ctx->power);

	if (ctx->unprepare_delay_ms)
		msleep(ctx->unprepare_delay_ms);

	return 0;
}

static int simple_dsi_get_modes(struct drm_panel *panel,
				struct drm_connector *connector)
{
	struct simple_dsi_panel *ctx =
		container_of(panel, struct simple_dsi_panel, panel);
	struct drm_display_mode *mode;

	mode = drm_mode_duplicate(connector->dev, &ctx->mode);
	if (!mode)
		return -ENOMEM;

	drm_mode_set_name(mode);
	mode->type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED;
	drm_mode_probed_add(connector, mode);

	connector->display_info.width_mm = ctx->width_mm;
	connector->display_info.height_mm = ctx->height_mm;
	connector->display_info.bpc = ctx->bpc;

	return 1;
}

static const struct drm_panel_funcs simple_dsi_panel_funcs = {
	.prepare = simple_dsi_prepare,
	.enable = simple_dsi_enable,
	.disable = simple_dsi_disable,
	.unprepare = simple_dsi_unprepare,
	.get_modes = simple_dsi_get_modes,
};

static int simple_dsi_probe(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	struct device_node *np = dev->of_node;
	struct simple_dsi_panel *ctx;
	u32 val, bus_flags = 0;
	int ret;

	ctx = devm_drm_panel_alloc(dev, struct simple_dsi_panel, panel,
				   &simple_dsi_panel_funcs,
				   DRM_MODE_CONNECTOR_DSI);
	if (IS_ERR(ctx))
		return PTR_ERR(ctx);

	ctx->dsi = dsi;
	ctx->panel.prepare_prev_first = true;

	ret = of_get_drm_display_mode(np, &ctx->mode, &bus_flags,
				      OF_USE_NATIVE_MODE);
	if (ret)
		return dev_err_probe(dev, ret,
				     "failed to parse display-timings from DT\n");

	ctx->power = devm_regulator_get_optional(dev, "power");
	if (IS_ERR(ctx->power)) {
		if (PTR_ERR(ctx->power) == -ENODEV)
			ctx->power = NULL;
		else
			return dev_err_probe(dev, PTR_ERR(ctx->power),
					     "failed to get power supply\n");
	}

	ctx->enable_gpio = devm_gpiod_get_optional(dev, "enable",
						   GPIOD_OUT_LOW);
	if (IS_ERR(ctx->enable_gpio))
		return dev_err_probe(dev, PTR_ERR(ctx->enable_gpio),
				     "failed to get enable gpio\n");

	ctx->reset_gpio = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(ctx->reset_gpio),
				     "failed to get reset gpio\n");

	ret = drm_panel_of_backlight(&ctx->panel);
	if (ret)
		return dev_err_probe(dev, ret, "failed to get backlight\n");

	of_property_read_u32(np, "prepare-delay-ms", &ctx->prepare_delay_ms);
	of_property_read_u32(np, "reset-delay-ms", &ctx->reset_delay_ms);
	of_property_read_u32(np, "init-delay-ms", &ctx->init_delay_ms);
	of_property_read_u32(np, "enable-delay-ms", &ctx->enable_delay_ms);
	of_property_read_u32(np, "disable-delay-ms", &ctx->disable_delay_ms);
	of_property_read_u32(np, "unprepare-delay-ms", &ctx->unprepare_delay_ms);

	if (of_property_read_u32(np, "width-mm", &ctx->width_mm))
		of_property_read_u32(np, "size,width", &ctx->width_mm);
	if (of_property_read_u32(np, "height-mm", &ctx->height_mm))
		of_property_read_u32(np, "size,height", &ctx->height_mm);
	ctx->mode.width_mm = ctx->width_mm;
	ctx->mode.height_mm = ctx->height_mm;

	ctx->bpc = 8;
	of_property_read_u32(np, "bpc", &ctx->bpc);

	dsi->lanes = 4;
	if (!of_property_read_u32(np, "dsi,lanes", &val))
		dsi->lanes = val;

	dsi->format = MIPI_DSI_FMT_RGB888;
	if (!of_property_read_u32(np, "dsi,format", &val))
		dsi->format = val;

	dsi->mode_flags = MIPI_DSI_MODE_VIDEO | MIPI_DSI_MODE_VIDEO_BURST |
			  MIPI_DSI_MODE_NO_EOT_PACKET | MIPI_DSI_MODE_LPM;
	if (!of_property_read_u32(np, "dsi,flags", &val))
		dsi->mode_flags = val;

	ret = parse_cmd_seq(dev, "panel-init-sequence", &ctx->init_seq);
	if (ret)
		return ret;

	ret = parse_cmd_seq(dev, "panel-exit-sequence", &ctx->exit_seq);
	if (ret)
		return ret;

	mipi_dsi_set_drvdata(dsi, ctx);
	drm_panel_add(&ctx->panel);

	ret = mipi_dsi_attach(dsi);
	if (ret) {
		drm_panel_remove(&ctx->panel);
		return dev_err_probe(dev, ret, "failed to attach DSI panel\n");
	}

	dev_info(dev, "simple-panel-dsi attached: %ux%u, %u kHz, %u lanes, flags %#lx, %u init cmds\n",
		 ctx->mode.hdisplay, ctx->mode.vdisplay, ctx->mode.clock,
		 dsi->lanes, dsi->mode_flags, ctx->init_seq.cmd_cnt);

	return 0;
}

static void simple_dsi_remove(struct mipi_dsi_device *dsi)
{
	struct simple_dsi_panel *ctx = mipi_dsi_get_drvdata(dsi);

	mipi_dsi_detach(dsi);
	drm_panel_remove(&ctx->panel);
}

static const struct of_device_id simple_dsi_of_match[] = {
	{ .compatible = "simple-panel-dsi" },
	{ }
};
MODULE_DEVICE_TABLE(of, simple_dsi_of_match);

static struct mipi_dsi_driver simple_dsi_driver = {
	.probe = simple_dsi_probe,
	.remove = simple_dsi_remove,
	.driver = {
		.name = "panel-simple-dsi",
		.of_match_table = simple_dsi_of_match,
	},
};
module_mipi_dsi_driver(simple_dsi_driver);

MODULE_DESCRIPTION("Generic DT-driven MIPI DSI panel driver");
MODULE_LICENSE("GPL");
