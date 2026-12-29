/* SPDX-License-Identifier: Apache-2.0 */
/* One supervised boot. No receive socket, command handler or IP route. */
#include <zephyr/kernel.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_pkt.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>
#ifdef CONFIG_DMIS31_RX_SNAPSHOT
#include <zephyr/storage/flash_map.h>
#include "usb_clock.h"
#include <zephyr/sys/crc.h>
#endif
#include "lease_probe.h"
#include "rx_trace.h"

extern void dmis31_dma_diagnostics(const struct device *dev, bool active);
enum { FRAMES, BAD, CRC, RECEIVE, OVERFLOW, GOOD_REPLY, BAD_REPLY, NUM_COUNTS };
static atomic_t active, counters[NUM_COUNTS];
static uint8_t client[NET_ETH_ADDR_LEN];
#ifndef CONFIG_DMIS31_RX_SNAPSHOT
static uint8_t peer[NET_ETH_ADDR_LEN];
#endif
static struct net_if *source;
#ifdef CONFIG_DMIS31_ETHERNET_PROBE
#include "rx_observation.h"
enum { BROADCAST, MULTICAST, TAGGED, ARP, IPV4, TAGGED_REPLY, LONGEST, NUM_L2 };
static atomic_t l2[NUM_L2];
#endif

/* Called on the RX thread before the driver returns ownership to DMA.
 * Only inspect headers within the first buffer. Never retain packet data. */
void dmis31_rx_sample(const uint8_t *header, uint32_t len, bool error, bool crc,
                      bool receive, bool overflow)
{
    if (!atomic_get(&active)) return;
    atomic_inc(&counters[FRAMES]);
    if (error) atomic_inc(&counters[BAD]);
    if (crc) atomic_inc(&counters[CRC]);
    if (receive) atomic_inc(&counters[RECEIVE]);
    if (overflow) atomic_inc(&counters[OVERFLOW]);
#ifdef CONFIG_DMIS31_ETHERNET_PROBE
    if (!error) {
        struct rx_observation frame = rx_classify(header, len, client, sizeof client);
        if (frame.broadcast) atomic_inc(&l2[BROADCAST]);
        if (frame.multicast) atomic_inc(&l2[MULTICAST]);
        if (frame.tagged) atomic_inc(&l2[TAGGED]);
        if (frame.arp) atomic_inc(&l2[ARP]);
        if (frame.ipv4) atomic_inc(&l2[IPV4]);
        if (frame.tagged_reply) atomic_inc(&l2[TAGGED_REPLY]);
        /* One producer, observed by the end-of-test task. */
        if (len > (uint32_t)atomic_get(&l2[LONGEST])) atomic_set(&l2[LONGEST], len);
    }
#endif
    if (lease_reply_header(header, len, client, sizeof client))
        atomic_inc(&counters[error ? BAD_REPLY : GOOD_REPLY]);
}

void rx_trace_stop(void)
{
    if (atomic_cas(&active, 1, 0))
        dmis31_dma_diagnostics(net_if_get_device(source), false);
}

static void expire(struct k_work *work)
{
    ARG_UNUSED(work);
    rx_trace_stop();
}
static K_WORK_DELAYABLE_DEFINE(deadline, expire);

void rx_trace_start(struct net_if *iface)
{
    const struct net_linkaddr *ll = net_if_get_link_addr(iface);
    if (!ll || ll->len != sizeof client || source || k_uptime_get() >= RX_TRACE_WINDOW_MS)
        return;
#ifndef CONFIG_DMIS31_RX_SNAPSHOT
    const char *dest = CONFIG_DMIS31_RX_PEER;
    if (strlen(dest) != 12 ||
        hex2bin(dest, 12, peer, sizeof peer) != sizeof peer ||
        !rx_peer_valid(peer, ll->addr)) return;
#endif
    memcpy(client, ll->addr, sizeof client);
    source = iface;
    atomic_set(&active, 1);
    dmis31_dma_diagnostics(net_if_get_device(source), true);
    if (k_work_schedule(&deadline, K_TIMEOUT_ABS_MS(RX_TRACE_WINDOW_MS)) < 0)
        rx_trace_stop();
}

#ifdef CONFIG_DMIS31_RX_SNAPSHOT
/* The clock record uses the first 16 bytes. These aligned slots are in
 * the same reserved sector. Never erase or overwrite anything here. */
enum { SAMPLE_SIZE = 92, STRIDE = 256 };
BUILD_ASSERT(CONFIG_DMIS31_SNAP_FIRST_S + (CONFIG_DMIS31_SNAP_COUNT - 1) *
             CONFIG_DMIS31_SNAP_INTERVAL_S < CONFIG_DMIS31_RX_SECONDS);
BUILD_ASSERT((CONFIG_DMIS31_SNAP_COUNT + 1) * STRIDE <= 4096);
BUILD_ASSERT(SAMPLE_SIZE <= STRIDE);

static bool save_record(size_t slot, const uint8_t *payload)
{
    const struct flash_area *area;
    if (slot < sizeof(struct usb_clock_record) || slot > 4096 - SAMPLE_SIZE ||
        flash_area_open(PARTITION_ID(storage_partition), &area)) return false;
    size_t offset = CONFIG_DMIS31_USB_CLOCK_OFFSET + slot;
    uint8_t record[SAMPLE_SIZE], check[SAMPLE_SIZE];
    memcpy(record, payload, sizeof record - 4);
    sys_put_be32(crc32_ieee(record, sizeof record - 4), record + sizeof record - 4);
    bool ok = !flash_area_read(area, offset, check, sizeof check);
    for (size_t i = 0; ok && i < sizeof check; i++) ok = check[i] == 0xff;
    ok = ok && !flash_area_write(area, offset, record, sizeof record) &&
         !flash_area_read(area, offset, check, sizeof check) &&
         !memcmp(record, check, sizeof check);
    flash_area_close(area);
    return ok;
}
#endif

void rx_trace_report(int64_t now, unsigned speed, bool full, unsigned drops,
                     unsigned headers, unsigned matches)
{
    if (!atomic_get(&active)) return;
    if (now >= RX_TRACE_WINDOW_MS || net_if_ipv4_get_global_addr(source, NET_ADDR_PREFERRED)) {
        rx_trace_stop();
        return;
    }
#ifdef CONFIG_DMIS31_RX_SNAPSHOT
    static unsigned sample;
    if (sample >= CONFIG_DMIS31_SNAP_COUNT ||
        now < (CONFIG_DMIS31_SNAP_FIRST_S + sample * CONFIG_DMIS31_SNAP_INTERVAL_S) * MSEC_PER_SEC) return;
#else
    static int64_t due;
    if (!rx_trace_due(now, due, true, speed && net_if_is_up(source))) return;
    due = now + RX_TRACE_PERIOD_MS;
#endif
    const struct net_stats *s = &source->stats;
    uint32_t values[] = {
        now / MSEC_PER_SEC, speed, full, drops, s->udp.sent, s->udp.recv,
        s->udp.chkerr, s->bytes.received, s->bytes.sent, headers, matches,
        s->ipv4.recv, s->ipv4.drop, s->udp.drop,
    };
    uint8_t data[4 + sizeof values + 4 * NUM_COUNTS] = {'S', '3', '1', 1};
    for (size_t i = 0; i < ARRAY_SIZE(values); i++)
        sys_put_be32(values[i], data + 4 + 4 * i);
    for (size_t i = 0; i < NUM_COUNTS; i++)
        sys_put_be32(atomic_get(&counters[i]), data + 4 + sizeof values + 4 * i);

#ifdef CONFIG_DMIS31_RX_SNAPSHOT
    BUILD_ASSERT(sizeof data + 4 == SAMPLE_SIZE);
    bool ok = save_record((++sample) * STRIDE, data);
    if (!ok || sample == CONFIG_DMIS31_SNAP_COUNT) rx_trace_stop();
#else
    struct net_pkt *pkt = net_pkt_alloc_with_buffer(source, sizeof data, NET_AF_UNSPEC,
                                                    0, K_NO_WAIT);
    if (!pkt) return;
    /* IEEE local experimental EtherType. Never fall back to broadcast. */
    net_pkt_set_ll_proto_type(pkt, 0x88b5);
    if (net_pkt_write(pkt, data, sizeof data) ||
        net_linkaddr_copy(net_pkt_lladdr_src(pkt), net_if_get_link_addr(source)) ||
        net_linkaddr_set(net_pkt_lladdr_dst(pkt), peer, sizeof peer) ||
        !atomic_get(&active) ||
        net_if_try_send_data(source, pkt, K_NO_WAIT) == NET_DROP)
        net_pkt_unref(pkt);
#endif
}

#ifdef CONFIG_DMIS31_ETHERNET_PROBE
#include <zephyr/net/phy.h>
#include <zephyr/net/mii.h>
#include "ethernet_probe.h"
#include <soc/cnnt_sys_struct.h>
#include <soc/emac_dma_struct.h>
#include <soc/emac_mac_struct.h>

enum { RESULT_OFFSET = 64 };

static uint32_t read_mii(const struct device *phy, uint16_t reg)
{
    uint32_t v = 0;
    return phy && device_is_ready(phy) && !phy_read(phy, reg, &v) ? v : UINT32_MAX;
}

/* Snapshot only while this isolated probe still owns the initialized MAC.
 * The missed-frame register is read-to-clear. Read it exactly once. */
static bool save_mac_observation(const struct device *phy)
{
    enum { MAC_OFFSET = 160, VERSION = 1 };
    BUILD_ASSERT(MAC_OFFSET >= RESULT_OFFSET + SAMPLE_SIZE);
    BUILD_ASSERT(MAC_OFFSET + SAMPLE_SIZE <= STRIDE);
    const uint32_t fields[] = {
        VERSION, read_mii(phy, MII_PHYID1R), read_mii(phy, MII_PHYID2R),
        EMAC_MAC.gmacconfig.rx,
        EMAC_MAC.gmacconfig.mii ? (EMAC_MAC.gmacconfig.fespeed ? 100 : 10) : 1000,
        EMAC_MAC.gmacconfig.duplex, !EMAC_MAC.gmacff.dbf, EMAC_MAC.gmacconfig.rxipcoffload,
        !EMAC_DMA.dmaoperation_mode.dis_drop_tcpip_err_fram,
        CNNT_SYS_REG.sys_gmac_ctrl0.sys_phy_intf_sel,
        CNNT_SYS_REG.sys_hp_emac_rmii_ctrl.sys_emac_rmii_clk_sel,
        CNNT_SYS_REG.sys_hp_emac_rmii_pad_ctrl.sys_emac_rmii_pad_clk_en,
        CNNT_SYS_REG.sys_hp_emac_rmii_ctrl.sys_emac_rxtx_clk_div_num,
        EMAC_DMA.dmamissedfr.val,
    };
    uint8_t data[SAMPLE_SIZE - 4] = {'S', '3', '1', 'E'};
    BUILD_ASSERT(sizeof data == 4 + sizeof fields + NUM_L2 * sizeof(uint32_t));
    for (size_t i = 0; i < ARRAY_SIZE(fields); i++)
        sys_put_be32(fields[i], data + 4 + i * sizeof(uint32_t));
    for (size_t i = 0; i < NUM_L2; i++)
        sys_put_be32(atomic_get(&l2[i]), data + 4 + sizeof fields + i * sizeof(uint32_t));
    return save_record(MAC_OFFSET, data);
}

/* Page zero after the consumed clock. Read BMSR only at the end, because
 * reading the latched link bit during the run can hide losses from MII. */
void rx_trace_finish(const struct probe_result *r)
{
    if (!source) return;
    rx_trace_stop();
    const struct device *phy = net_eth_get_phy(source);
    struct phy_link_state state = {0};
    bool valid = phy && device_is_ready(phy) && phy_get_link_state(phy, &state) == 0;
    const uint16_t registers[] = {MII_BMCR, MII_BMSR, MII_BMSR, MII_ANAR, MII_ANLPAR};
    const struct net_stats *stats = &source->stats;
    uint32_t fields[] = {
        1, r->stage, (uint32_t)r->error, k_uptime_get_32(),
        r->at_ms[PROBE_READY], r->at_ms[PROBE_ADDRESS], r->at_ms[PROBE_DNS],
        r->at_ms[PROBE_TCP], r->at_ms[PROBE_TLS],
        valid && state.is_up ? (PHY_LINK_IS_SPEED_100M(state.speed) ? 100 : 10) : 0,
        valid && state.is_up && PHY_LINK_IS_FULL_DUPLEX(state.speed),
        source->config.dhcpv4.state, stats->udp.sent, stats->udp.recv,
        atomic_get(&counters[FRAMES]), atomic_get(&counters[CRC]),
    };
    BUILD_ASSERT(RESULT_OFFSET + SAMPLE_SIZE <= STRIDE);
    BUILD_ASSERT(sizeof fields + sizeof(uint32_t) * ARRAY_SIZE(registers) + 8 == SAMPLE_SIZE);
    uint8_t data[SAMPLE_SIZE - 4] = {'S', '3', '1', 'N'};
    for (size_t i = 0; i < ARRAY_SIZE(fields); i++)
        sys_put_be32(fields[i], data + 4 + sizeof(uint32_t) * i);
    for (size_t i = 0; i < ARRAY_SIZE(registers); i++) {
        uint32_t v = read_mii(phy, registers[i]);
        sys_put_be32(v, data + 4 + sizeof fields + sizeof(uint32_t) * i);
    }
    if (!save_record(RESULT_OFFSET, data) || !save_mac_observation(phy))
        printk("S31 probe result incomplete\n");
}
#endif
