/* SPDX-License-Identifier: Apache-2.0 */
/*
 * NV3041A 480x272 QSPI panel as a Zephyr display device, so that LVGL draws on
 * it when it is chosen as zephyr,display (qspi43.overlay). The QSPI Backend of
 * disp_backend.h. NOT RUN YET: the panel has not been bought; it builds.
 *
 * The protocol is the one of apps/dmis31_robot/src/lcd_nv3041a.c (which feeds
 * the robot's own screens, not LVGL). Each transaction, CS low throughout:
 *   register write  0x02 0x00 cmd 0x00, then parameters     on D0
 *   pixel write     0x32 0x00 0x2C 0x00                     on D0
 *                   then RGB565 pixels, high byte first      on D0..D3
 * The ESP32 SPI driver sends a whole transfer in one line mode, so the bus
 * runs quad throughout and every D0-only byte is spread over four quad clocks
 * (the bit on D0, D1..D3 low): 4 bytes per header or parameter byte.
 *
 * The init table holds the standard MIPI commands only. NV3041A modules
 * usually need the vendor's power/gamma table too: copy it from the panel's
 * datasheet into vendor_init[] when the panel arrives.
 */
#define DT_DRV_COMPAT dmi_nv3041a

#include <errno.h>
#include <string.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#if DT_HAS_COMPAT_STATUS_OKAY(dmi_nv3041a)	/* built only with qspi43.overlay */

LOG_MODULE_REGISTER(nv3041a, CONFIG_DISPLAY_LOG_LEVEL);

#define OP_REG 0x02
#define OP_PIXELS 0x32
#define CMD_SLPOUT 0x11
#define CMD_DISPOFF 0x28
#define CMD_DISPON 0x29
#define CMD_CASET 0x2A
#define CMD_RASET 0x2B
#define CMD_RAMWR 0x2C
#define CMD_MADCTL 0x36
#define CMD_COLMOD 0x3A
#define MAX_PARAMS 16

struct nv3041a_config {
	struct spi_dt_spec bus;
	struct gpio_dt_spec reset;
	uint16_t width, height;
	uint8_t madctl;
};

struct nv3041a_data {
	struct k_mutex lock;
	/* D0-only bytes spread to quad clocks: a 4-byte header + parameters */
	uint8_t spread[(4 + MAX_PARAMS) * 4] __aligned(4);
};

struct init_cmd {
	uint8_t cmd, n;
	uint8_t p[14];
	uint16_t delay_ms;
};

/* Vendor power/gamma table: from the panel datasheet (see the file header). */
static const struct init_cmd vendor_init[] = {
	{0, 0, {0}, 0},	/* end */
};

/* Each D0 bit becomes one quad clock: nibble 0b0001 or 0, two bits a byte. */
static size_t spread(const uint8_t *in, size_t n, uint8_t *out)
{
	for (size_t i = 0; i < n; i++) {
		uint8_t b = in[i];

		for (int k = 0; k < 4; k++) {
			int hi = 7 - 2 * k;

			out[i * 4 + k] = (uint8_t)(((b >> hi) & 1) << 4 | ((b >> (hi - 1)) & 1));
		}
	}
	return n * 4;
}

static int reg_write(const struct device *dev, uint8_t cmd, const uint8_t *param, size_t n)
{
	const struct nv3041a_config *cfg = dev->config;
	struct nv3041a_data *d = dev->data;
	uint8_t raw[4 + MAX_PARAMS] = {OP_REG, 0x00, cmd, 0x00};

	if (n > MAX_PARAMS) {
		return -EINVAL;
	}
	if (n) {
		memcpy(&raw[4], param, n);
	}
	struct spi_buf b = {d->spread, spread(raw, 4 + n, d->spread)};
	struct spi_buf_set tx = {&b, 1};

	return spi_write_dt(&cfg->bus, &tx);
}

static int set_window(const struct device *dev, uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
	uint16_t x2 = x + w - 1, y2 = y + h - 1;
	uint8_t c[4] = {x >> 8, x & 0xff, x2 >> 8, x2 & 0xff};
	uint8_t r[4] = {y >> 8, y & 0xff, y2 >> 8, y2 & 0xff};
	int err = reg_write(dev, CMD_CASET, c, sizeof(c));

	return err ? err : reg_write(dev, CMD_RASET, r, sizeof(r));
}

/* Pixels of rows already in the window: header and pixels in one transaction. */
static int pixels(const struct device *dev, const void *px, size_t bytes)
{
	static const uint8_t hdr[4] = {OP_PIXELS, 0x00, CMD_RAMWR, 0x00};
	const struct nv3041a_config *cfg = dev->config;
	struct nv3041a_data *d = dev->data;
	struct spi_buf b[2] = {
		{d->spread, spread(hdr, sizeof(hdr), d->spread)},
		{(void *)px, bytes},
	};
	struct spi_buf_set tx = {b, 2};

	return spi_write_dt(&cfg->bus, &tx);
}

static int nv3041a_write(const struct device *dev, const uint16_t x, const uint16_t y,
			 const struct display_buffer_descriptor *desc, const void *buf)
{
	const struct nv3041a_config *cfg = dev->config;
	struct nv3041a_data *d = dev->data;
	const uint8_t *src = buf;
	int err;

	if (x + desc->width > cfg->width || y + desc->height > cfg->height ||
	    desc->pitch < desc->width) {
		return -EINVAL;
	}
	k_mutex_lock(&d->lock, K_FOREVER);
	if (desc->pitch == desc->width) {
		/* one window, one transaction (LVGL's usual case) */
		err = set_window(dev, x, y, desc->width, desc->height);
		if (!err) {
			err = pixels(dev, src, (size_t)desc->width * desc->height * 2U);
		}
	} else {
		/* rows apart in the buffer: one row at a time */
		err = 0;
		for (uint16_t row = 0; row < desc->height && !err; row++) {
			err = set_window(dev, x, y + row, desc->width, 1);
			if (!err) {
				err = pixels(dev, src + (size_t)row * desc->pitch * 2U,
					     (size_t)desc->width * 2U);
			}
		}
	}
	k_mutex_unlock(&d->lock);
	return err;
}

static int nv3041a_blanking_on(const struct device *dev)
{
	return reg_write(dev, CMD_DISPOFF, NULL, 0);
}

static int nv3041a_blanking_off(const struct device *dev)
{
	return reg_write(dev, CMD_DISPON, NULL, 0);
}

static const pixel_format_t supported_formats[] = {
	PIXEL_FORMAT_RGB_565X,
	0,
};

static void nv3041a_get_capabilities(const struct device *dev, struct display_capabilities *caps)
{
	const struct nv3041a_config *cfg = dev->config;

	memset(caps, 0, sizeof(*caps));
	caps->x_resolution = cfg->width;
	caps->y_resolution = cfg->height;
	/* high byte first on the wire: what LV_COLOR_FORMAT_RGB565_SWAPPED gives */
	caps->supported_pixel_formats = supported_formats;
	caps->current_pixel_format = PIXEL_FORMAT_RGB_565X;
	caps->current_orientation = DISPLAY_ORIENTATION_NORMAL;
}

static int nv3041a_set_pixel_format(const struct device *dev, const pixel_format_t pf)
{
	ARG_UNUSED(dev);
	return pf == PIXEL_FORMAT_RGB_565X ? 0 : -ENOTSUP;
}

static int nv3041a_init(const struct device *dev)
{
	const struct nv3041a_config *cfg = dev->config;
	struct nv3041a_data *d = dev->data;
	static const uint8_t colmod = 0x55;	/* 16 bits a pixel */
	int err;

	k_mutex_init(&d->lock);
	if (!spi_is_ready_dt(&cfg->bus)) {
		LOG_ERR("SPI bus not ready");
		return -ENODEV;
	}
	if (cfg->reset.port) {
		if (!gpio_is_ready_dt(&cfg->reset)) {
			return -ENODEV;
		}
		gpio_pin_configure_dt(&cfg->reset, GPIO_OUTPUT_ACTIVE);
		k_msleep(10);
		gpio_pin_set_dt(&cfg->reset, 0);
		k_msleep(120);
	}
	err = reg_write(dev, CMD_SLPOUT, NULL, 0);
	k_msleep(120);
	for (const struct init_cmd *c = vendor_init; !err && c->cmd; c++) {
		err = reg_write(dev, c->cmd, c->p, c->n);
		k_msleep(c->delay_ms);
	}
	if (!err) {
		err = reg_write(dev, CMD_COLMOD, &colmod, 1);
	}
	if (!err) {
		err = reg_write(dev, CMD_MADCTL, &cfg->madctl, 1);
	}
	/* the panel stays blank until blanking_off(), as LVGL expects */
	if (err) {
		LOG_ERR("init failed: %d", err);
	}
	return err;
}

static DEVICE_API(display, nv3041a_api) = {
	.blanking_on = nv3041a_blanking_on,
	.blanking_off = nv3041a_blanking_off,
	.write = nv3041a_write,
	.get_capabilities = nv3041a_get_capabilities,
	.set_pixel_format = nv3041a_set_pixel_format,
};

#define NV3041A_INIT(n)                                                                     \
	static const struct nv3041a_config nv3041a_config_##n = {                           \
		.bus = SPI_DT_SPEC_INST_GET(n, SPI_OP_MODE_CONTROLLER | SPI_WORD_SET(8) |   \
						   SPI_LINES_QUAD | SPI_TRANSFER_MSB),      \
		.reset = GPIO_DT_SPEC_INST_GET_OR(n, reset_gpios, {0}),                     \
		.width = DT_INST_PROP(n, width),                                            \
		.height = DT_INST_PROP(n, height),                                          \
		.madctl = DT_INST_PROP(n, madctl),                                          \
	};                                                                                  \
	static struct nv3041a_data nv3041a_data_##n;                                        \
	DEVICE_DT_INST_DEFINE(n, nv3041a_init, NULL, &nv3041a_data_##n, &nv3041a_config_##n, \
			      POST_KERNEL, CONFIG_DISPLAY_INIT_PRIORITY, &nv3041a_api);

DT_INST_FOREACH_STATUS_OKAY(NV3041A_INIT)

#endif /* DT_HAS_COMPAT_STATUS_OKAY(dmi_nv3041a) */
