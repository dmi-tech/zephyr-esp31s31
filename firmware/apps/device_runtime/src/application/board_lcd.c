/* SPDX-License-Identifier: Apache-2.0 */
/* Check panel orientation and RGB order without enabling the audio codec. */
#include <zephyr/kernel.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/pwm.h>
#include <zephyr/sys/byteorder.h>

#define LCD DT_NODELABEL(st7735s)
#define WIDTH DT_PROP(LCD, width)
#define HEIGHT DT_PROP(LCD, height)
BUILD_ASSERT(DT_SAME_NODE(DT_CHOSEN(zephyr_display), LCD) && !IS_ENABLED(CONFIG_I2S));

int main(void)
{
    const struct device *screen = DEVICE_DT_GET(LCD);
    const struct pwm_dt_spec light = PWM_DT_SPEC_GET(DT_NODELABEL(lcd_backlight));
    uint16_t line[WIDTH];
    const uint16_t colors[] = {0xf800, 0x07e0, 0x001f, 0xffff, 0};
    const struct display_buffer_descriptor band = {
        .buf_size = sizeof line, .width = WIDTH, .height = 1, .pitch = WIDTH
    };
    if (!device_is_ready(screen) || !pwm_is_ready_dt(&light)) return -ENODEV;
    for (int x = 0; x < WIDTH; x++)
        line[x] = sys_cpu_to_be16(colors[x * ARRAY_SIZE(colors) / WIDTH]);
    for (int y = 0; y < HEIGHT; y++) {
        int rc = display_write(screen, 0, y, &band, line);
        if (rc) return rc;
    }
    int rc = display_blanking_off(screen);
    if (!rc) rc = pwm_set_pulse_dt(&light, light.period / 2);
    printk("DMIS31 ST7735S %ux%u status=%d\n", WIDTH, HEIGHT, rc);
    return rc;
}
