/* SPDX-License-Identifier: Apache-2.0 */
#include <zephyr/kernel.h>
#ifdef CONFIG_DMIS31_RX_SNAPSHOT
#include "ethernet_probe.h"
#include "rx_trace.h"

struct probe_result ethernet_result;

void probe_mark(enum probe_stage stage)
{
    if (stage > ethernet_result.stage || stage == PROBE_READY) {
        ethernet_result.at_ms[stage] = k_uptime_get_32();
        ethernet_result.stage = stage;
        ethernet_result.error = 0;
    }
}

static void measure(void)
{
    static struct robot_profile profile;
    bool ready = link_prepare(&profile);
    memset(profile.token, 0, sizeof profile.token);
    memset(profile.ssid, 0, sizeof profile.ssid);
    memset(profile.password, 0, sizeof profile.password);
    if (!ready) {
        printk("S31 probe unavailable\n");
        return;
    }
    probe_mark(PROBE_READY);
    while (!link_online() && k_uptime_get() < RX_TRACE_WINDOW_MS) {
        (void)link_wait_status();
        k_sleep(K_MSEC(CONFIG_DMIS31_LAN_POLL_MS));
    }
    if (link_online()) {
        probe_mark(PROBE_ADDRESS);
        if (link_probe_tls(&profile)) probe_mark(PROBE_TLS);
        else if (!ethernet_result.error) ethernet_result.error = -ENETDOWN;
    } else {
        ethernet_result.error = -ETIMEDOUT;
    }
    rx_trace_finish(&ethernet_result);
    printk("S31 probe stage=%u err=%d\n", ethernet_result.stage, ethernet_result.error);
}
#endif

int main(void)
{
#ifdef CONFIG_DMIS31_RX_SNAPSHOT
    measure();
#else
    printk("S31 probe disarmed\n");
#endif
    return 0;
}
