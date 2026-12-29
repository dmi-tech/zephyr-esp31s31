/* SPDX-License-Identifier: Apache-2.0 */
/* Native SPI target below the unmodified ST7796S, MIPI-DBI and board
 * backlight drivers. Decode only what reaches MOSI, D/C, reset and PWM. */
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/drivers/pwm/pwm_fake.h>
#include <zephyr/drivers/spi_emul.h>
#include <zephyr/sys/byteorder.h>
#include <stdlib.h>
#include <string.h>
#include "panel.h"

DEFINE_FFF_GLOBALS;

#define LCD DT_CHOSEN(zephyr_display)
#define DBI DT_PARENT(LCD)
#define SPI_BUS DT_PHANDLE(DBI, spi_dev)
static const struct gpio_dt_spec dc = GPIO_DT_SPEC_GET(DBI, dc_gpios);
static const struct gpio_dt_spec rst = GPIO_DT_SPEC_GET(DBI, reset_gpios);
static struct gpio_callback reset_event;

/* Independent, wire-level checks for the S31 landscape RGB565 profile. */
enum {
    SLEEP_OUT = 0x11, INVERT_OFF = 0x20, INVERT_ON = 0x21, DISPLAY_ON = 0x29,
    COLUMN = 0x2a, ROW = 0x2b, RAM_WRITE = 0x2c, ACCESS = 0x36, FORMAT = 0x3a
};
enum window_state { IDLE, X_DATA, Y_CMD, Y_DATA, WRITE_CMD, PIXELS };
static enum window_state window;
static uint16_t x, y, width, height;
static uint8_t command;
static bool reset_low, reset_done, inversion_set, rgb565, landscape, awake, lit;
static uint32_t reset_at, sleep_out_at, enables;
static const char *fault;

static bool inject(const char *name)
{
    /* A queued final band of the dark frame can reach SPI after PWM enable.
     * Corrupt the first band of the requested post-enable repaint itself. */
    if (!lit || x || y || width != DT_PROP(LCD, width) || !fault || strcmp(name, fault))
        return false;
    fault = NULL; /* Damage one write, then resume normal transfers. */
    return true;
}

static void reset_changed(const struct device *port, struct gpio_callback *cb, gpio_port_pins_t pins)
{
    int level = gpio_emul_output_get_dt(&rst);
    REQUIRE(level >= 0 && !lit);
    if (level == 0) {
        reset_low = true;
        reset_at = k_uptime_get_32();
    } else if (reset_low) {
        REQUIRE(k_uptime_get_32() - reset_at >= 100);
        reset_low = false;
        reset_done = true;
    }
}

static int light(const struct device *dev, uint32_t channel, uint32_t period,
                 uint32_t pulse, pwm_flags_t flags)
{
    REQUIRE(!lit && enables >= 2 && period && pulse && pulse <= period);
    lit = true;
    printk("SPI reset=1 rgb565=1 landscape=1 display_on=%u pwm=%u/%u at=%u\n",
           enables, pulse, period, k_uptime_get_32());
    panel_light();
    return 0;
}

static void select_command(uint8_t next)
{
    REQUIRE(reset_done && !reset_low);
    if (window == Y_CMD) {
        REQUIRE(next == ROW);
        window = Y_DATA;
    } else if (window == WRITE_CMD) {
        REQUIRE(next == RAM_WRITE);
        window = PIXELS;
    } else {
        REQUIRE(window == IDLE);
        switch (next) {
        case INVERT_OFF:
        case INVERT_ON:
            REQUIRE((next == INVERT_ON) == DT_PROP(LCD, color_invert));
            inversion_set = true;
            break;
        case SLEEP_OUT:
            REQUIRE(inversion_set && rgb565 && landscape);
            awake = true;
            sleep_out_at = k_uptime_get_32();
            break;
        case DISPLAY_ON:
            REQUIRE(awake && k_uptime_get_32() - sleep_out_at >= 120);
            ++enables;
            break;
        case COLUMN:
            REQUIRE(enables);
            window = X_DATA;
            break;
        default:
            REQUIRE(next != ROW && next != RAM_WRITE && !awake);
        }
    }
    command = next;
}

static void receive_bytes(const uint8_t *bytes, size_t length)
{
    if (window == X_DATA || window == Y_DATA) {
        REQUIRE(length == 4);
        uint16_t start = sys_get_be16(bytes), end = sys_get_be16(bytes + 2);
        REQUIRE(start <= end);
        if (window == X_DATA) {
            REQUIRE(end < DT_PROP(LCD, width));
            x = start;
            width = end - start + 1;
            window = Y_CMD;
        } else {
            REQUIRE(end < DT_PROP(LCD, height));
            y = start;
            height = end - start + 1;
            window = WRITE_CMD;
        }
    } else if (window == PIXELS) {
        window = IDLE;
        if (inject("short")) --length;
        size_t expected = (size_t)width * height * 2;
        if (length != expected) {
            printk("SPI_INCOMPLETE expected=%zu received=%zu\n", expected, length);
            REQUIRE(length == expected);
        }
        if (inject("missing")) return;
        if (inject("repeat_band")) y = height;
        panel_window(x, y, width, height, bytes, length);
    } else {
        REQUIRE(!awake && window == IDLE);
        if (command == FORMAT) {
            REQUIRE(length == 1 && bytes[0] == 0x05);
            rgb565 = true;
        } else if (command == ACCESS) {
            REQUIRE(length == 1 && bytes[0] == DT_PROP(LCD, madctl) && (bytes[0] & BIT(5)));
            landscape = true;
        }
    }
}

static int transfer(const struct emul *dev, const struct spi_config *cfg,
                    const struct spi_buf_set *tx, const struct spi_buf_set *rx)
{
    REQUIRE(SPI_WORD_SIZE_GET(cfg->operation) == 8);
    REQUIRE(cfg->frequency == DT_PROP(LCD, mipi_max_frequency));
    REQUIRE(!rx && tx && tx->count == 1 && tx->buffers->buf && tx->buffers->len);
    int data = gpio_emul_output_get_dt(&dc);
    const uint8_t *bytes = tx->buffers->buf;
    if (data == 0) {
        REQUIRE(tx->buffers->len == 1);
        select_command(*bytes);
    } else {
        REQUIRE(data == 1);
        receive_bytes(bytes, tx->buffers->len);
    }
    return 0;
}

static int attach(void)
{
    static const struct emul target = {.dev = DEVICE_DT_GET(LCD)};
    static const struct spi_emul_api api = {.io = transfer};
    static struct spi_emul controller = {
        .target = &target, .api = &api, .chipsel = DT_REG_ADDR(LCD)
    };
    fault = getenv("S31_SPI_FAULT");
    fake_pwm_set_cycles_fake.custom_fake = light;
    gpio_init_callback(&reset_event, reset_changed, BIT(rst.pin));
    REQUIRE(gpio_add_callback(rst.port, &reset_event) == 0);
    return spi_emul_register(DEVICE_DT_GET(SPI_BUS), &controller);
}

BUILD_ASSERT(CONFIG_SPI_INIT_PRIORITY < CONFIG_EMUL_INIT_PRIORITY);
BUILD_ASSERT(CONFIG_GPIO_INIT_PRIORITY < CONFIG_EMUL_INIT_PRIORITY);
BUILD_ASSERT(CONFIG_EMUL_INIT_PRIORITY < CONFIG_MIPI_DBI_INIT_PRIORITY);
SYS_INIT(attach, POST_KERNEL, CONFIG_EMUL_INIT_PRIORITY);
