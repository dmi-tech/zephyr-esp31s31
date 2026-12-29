/* SPDX-License-Identifier: Apache-2.0 */
#include <zephyr/drivers/can.h>
#include <zephyr/modbus/modbus.h>
#include <zephyr/sys/atomic.h>
#include "field_bus.h"

static atomic_t stats;

static void observe(const struct device *dev, struct can_frame *f, void *ctx)
{
    bool fd = (f->flags & (CAN_FRAME_FDF | CAN_FRAME_IDE | CAN_FRAME_RTR)) == CAN_FRAME_FDF;
    if (monitor_frame(CONFIG_DMIS31_CAN_ID, f->id, fd, f->dlc)) {
        uint16_t count = (uint32_t)atomic_get(&stats) + 1;
        atomic_set(&stats, count | ((uint32_t)can_dlc_to_bytes(f->dlc) << 16));
    }
}

static int input(uint16_t address, uint16_t *out)
{
    uint32_t snapshot = atomic_get(&stats);
    return monitor_register(address, out, snapshot, snapshot >> 16);
}

int field_bus_init(void)
{
    const struct device *can = DEVICE_DT_GET(DT_CHOSEN(zephyr_canbus));
    static const struct can_filter filter = {.id = CONFIG_DMIS31_CAN_ID, .mask = CAN_STD_ID_MASK};
    static struct modbus_user_callbacks handlers = {.input_reg_rd = input};
    const struct modbus_iface_param params = {
        .mode = MODBUS_MODE_RTU,
        .server = {.user_cb = &handlers, .unit_id = CONFIG_DMIS31_RTU_ADDRESS},
        .serial = {.baud = DT_PROP(DT_NODELABEL(uart1), current_speed),
                   .parity = UART_CFG_PARITY_NONE}
    };
    int iface = modbus_iface_get_by_name(DEVICE_DT_NAME(DT_NODELABEL(modbus0)));
    if (iface < 0 || !device_is_ready(can)) return -ENODEV;
    int rc = can_set_mode(can, CAN_MODE_FD | CAN_MODE_LISTENONLY);
    if (rc) return rc;
    int slot = can_add_rx_filter(can, observe, NULL, &filter);
    if (slot < 0) return slot;
    rc = can_start(can);
    if (!rc) {
        rc = modbus_init_server(iface, params);
        if (rc) can_stop(can);
    }
    if (rc) can_remove_rx_filter(can, slot);
    return rc;
}
