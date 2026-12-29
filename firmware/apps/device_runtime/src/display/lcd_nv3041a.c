/*
 * 4.3" 480x272 NV3041A panel on QSPI (plan 2.4, R-L01..R-L03). Built with
 * lcd43.overlay; NOT RUN YET: the panel has not been bought.
 *
 * Protocol (QSPI panels with GRAM): one transaction per command, CS low for
 * all of it:
 *   register write  0x02, 0x00, cmd, 0x00, params...   all on D0
 *   pixel write     0x32, 0x00, 0x2C, 0x00             on D0
 *                   then RGB565 pixels                  on D0..D3
 * The Zephyr ESP32 SPI driver sends a whole transfer with one line mode, so
 * the bus runs in quad mode throughout and D0-only bytes are spread out: each
 * bit becomes one quad clock whose nibble is 0 or 1, i.e. the bit sits on D0
 * (nibble bit 0) and D1..D3 stay low. That costs 4 bytes per D0 byte, only in
 * the 4-byte headers and short parameter lists.
 *
 * The init table below holds only the standard MIPI commands. NV3041A
 * modules usually need the vendor's gamma/power table in addition: copy it
 * from the panel datasheet into vendor_init[] when the panel arrives (plan
 * part B1: get the datasheet before ordering).
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#define DT_DRV_COMPAT dmi_nv3041a

#include <string.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/pwm.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/kernel.h>

#include "lcd.h"

#if DT_HAS_COMPAT_STATUS_OKAY(dmi_nv3041a)

#define NODE DT_INST(0, DT_DRV_COMPAT)
#define LCD_W DT_PROP(NODE, width)
#define LCD_H DT_PROP(NODE, height)

#define OP_REG 0x02
#define OP_PIXELS 0x32
#define CMD_SLPOUT 0x11
#define CMD_DISPON 0x29
#define CMD_CASET 0x2A
#define CMD_RASET 0x2B
#define CMD_RAMWR 0x2C
#define CMD_MADCTL 0x36
#define CMD_COLMOD 0x3A

static const struct spi_dt_spec bus = SPI_DT_SPEC_GET(
	NODE, SPI_OP_MODE_CONTROLLER | SPI_WORD_SET(8) | SPI_LINES_QUAD | SPI_TRANSFER_MSB);
static const struct gpio_dt_spec rst = GPIO_DT_SPEC_GET_OR(NODE, reset_gpios, {0});
static const struct pwm_dt_spec bl = PWM_DT_SPEC_GET(DT_NODELABEL(lcd_backlight));
static bool ok;

/* D0-only bytes, spread to quad clocks: up to 4 header + 16 parameter bytes */
static uint8_t spread_buf[(4 + 16) * 4] __aligned(4);

static int spread(const uint8_t *in, int n, uint8_t *out)
{
	for (int i = 0; i < n; i++) {
		uint8_t b = in[i];

		for (int k = 0; k < 4; k++) {
			int hi = 7 - 2 * k;

			out[i * 4 + k] = (uint8_t)(((b >> hi) & 1) << 4 | ((b >> (hi - 1)) & 1));
		}
	}
	return n * 4;
}

static int reg_write(uint8_t cmd, const uint8_t *param, int n)
{
	uint8_t raw[4 + 16] = {OP_REG, 0x00, cmd, 0x00};

	if (n > 16) {
		return -EINVAL;
	}
	memcpy(&raw[4], param, n);
	struct spi_buf b = {spread_buf, spread(raw, 4 + n, spread_buf)};
	struct spi_buf_set tx = {&b, 1};

	return spi_write_dt(&bus, &tx);
}

static int window(int x, int y, int w, int h)
{
	uint8_t c[4] = {x >> 8, x & 0xff, (x + w - 1) >> 8, (x + w - 1) & 0xff};
	uint8_t r[4] = {y >> 8, y & 0xff, (y + h - 1) >> 8, (y + h - 1) & 0xff};
	int err = reg_write(CMD_CASET, c, 4);

	return err ? err : reg_write(CMD_RASET, r, 4);
}

struct init_cmd {
	uint8_t cmd, n;
	uint8_t p[14];
	uint16_t delay_ms;
};

/* Vendor gamma/power table: from the panel datasheet (see the file header). */
static const struct init_cmd vendor_init[] = {
	{0, 0, {0}, 0},	/* end */
};

int lcd_init(void)
{
	static const uint8_t colmod = 0x55;	/* 16 bit/pixel */
	const uint8_t madctl = DT_PROP(NODE, madctl);
	int err;

	if (!spi_is_ready_dt(&bus)) {
		return -ENODEV;
	}
	if (rst.port) {
		gpio_pin_configure_dt(&rst, GPIO_OUTPUT_ACTIVE);
		k_msleep(10);
		gpio_pin_set_dt(&rst, 0);
		k_msleep(120);
	}
	err = reg_write(CMD_SLPOUT, NULL, 0);
	k_msleep(120);
	for (const struct init_cmd *c = vendor_init; !err && c->cmd; c++) {
		err = reg_write(c->cmd, c->p, c->n);
		k_msleep(c->delay_ms);
	}
	if (!err) {
		err = reg_write(CMD_COLMOD, &colmod, 1);
	}
	if (!err) {
		err = reg_write(CMD_MADCTL, &madctl, 1);
	}
	if (!err) {
		err = reg_write(CMD_DISPON, NULL, 0);
		k_msleep(20);
	}
	if (err) {
		return err;
	}
	ok = true;
	lcd_backlight(100);
	return 0;
}

bool lcd_ready(void)
{
	return ok;
}

int lcd_width(void)
{
	return LCD_W;
}

int lcd_height(void)
{
	return LCD_H;
}

bool lcd_swap(void)
{
	return true;	/* RGB565 high byte first on the wire */
}

const char *lcd_name(void)
{
	return "nv3041a";
}

void lcd_flush(void *ctx, int x, int y, int w, int h, const uint16_t *px)
{
	static const uint8_t hdr[4] = {OP_PIXELS, 0x00, CMD_RAMWR, 0x00};

	ARG_UNUSED(ctx);
	if (!ok || window(x, y, w, h)) {
		return;
	}
	struct spi_buf b[2] = {
		{spread_buf, spread(hdr, 4, spread_buf)},
		{(void *)px, (size_t)w * h * 2},
	};
	struct spi_buf_set tx = {b, 2};

	spi_write_dt(&bus, &tx);
}

void lcd_backlight(int percent)
{
	if (pwm_is_ready_dt(&bl)) {
		pwm_set_dt(&bl, PWM_KHZ(1), PWM_KHZ(1) * CLAMP(percent, 0, 100) / 100);
	}
}

#endif /* DT_HAS_COMPAT_STATUS_OKAY(dmi_nv3041a) */
