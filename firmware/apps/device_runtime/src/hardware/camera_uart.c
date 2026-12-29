/* SPDX-License-Identifier: Apache-2.0 */
#include <zephyr/kernel.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/sys/ring_buffer.h>
#include "card_camera.h"
#include "lesson.h"

/* ISR drains the FIFO only. QR decoding belongs to the existing session task. */
RING_BUF_DECLARE(incoming, 4096);
static K_SEM_DEFINE(ready, 0, 1);
static atomic_t lost;

static void receive(const struct device *dev, void *ctx)
{
    uint8_t bytes[64];
    uart_irq_update(dev);
    while (uart_irq_rx_ready(dev)) {
        int n = uart_fifo_read(dev, bytes, sizeof bytes);
        if (n <= 0) break;
        if (ring_buf_put(&incoming, bytes, n) != n) atomic_set(&lost, 1);
        k_sem_give(&ready);
    }
}

int camera_scan(int (*find)(const char *), bool (*cancel)(void), struct vision_card *card)
{
    const struct device *dev = DEVICE_DT_GET(DT_NODELABEL(uart2));
    struct camera_reader reader;
    if (!device_is_ready(dev)) return -ENODEV;
    if (camera_reader_init(&reader, find)) return -ENOMEM;
    ring_buf_reset(&incoming);
    k_sem_reset(&ready);
    atomic_clear(&lost);
    int err = uart_irq_callback_user_data_set(dev, receive, NULL);
    if (err) {
        camera_close(&reader);
        return err;
    }
    uart_irq_rx_enable(dev);
    int64_t end = k_uptime_get() + LESSON_SCAN_MS;
    err = -ETIMEDOUT;
    while (!cancel() && k_uptime_get() < end) {
        if (k_sem_take(&ready, K_MSEC(25))) continue;
        uint8_t chunk[256];
        size_t n;
        while ((n = ring_buf_get(&incoming, chunk, sizeof chunk))) {
            if (cancel() || k_uptime_get() >= end) goto done;
            if (atomic_clear(&lost)) reader.pos = 0;
            for (unsigned i = 0; i < n; ++i) {
                if (camera_feed(&reader, chunk[i], k_uptime_get_32(), card)) {
                    err = 0;
                    goto done;
                }
            }
        }
    }
done:
    uart_irq_rx_disable(dev);
    uart_irq_callback_user_data_set(dev, NULL, NULL);
    camera_close(&reader);
    return cancel() ? -ECANCELED : err;
}
