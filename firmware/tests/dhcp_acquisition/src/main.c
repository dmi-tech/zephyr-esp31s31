/* SPDX-License-Identifier: Apache-2.0 */
/* The actual patched stack runs over an in-memory Ethernet device. */
#include <zephyr/ztest.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/net_core.h>
#include <zephyr/net/dhcpv4.h>
#include <zephyr/net/dns_resolve.h>
#include <zephyr/sys/byteorder.h>
#include "dhcpv4_internal.h"
#include "lease_probe.h"

enum {
    IP = sizeof(struct net_eth_hdr),
    UDP = IP + sizeof(struct net_ipv4_hdr),
    BOOT = UDP + sizeof(struct net_udp_hdr),
    COOKIE = BOOT + sizeof(struct dhcp_msg) + SIZE_OF_SNAME + SIZE_OF_FILE,
    OPTIONS = COOKIE + SIZE_OF_MAGIC_COOKIE,
    PADDED = BOOT + 300,
};

/* RFC 5737 TEST-NET-1. These addresses never leave native_sim. */
static uint8_t hw[] = {0x02, 0, 0, 0, 0, 1};
static const uint8_t router[] = {192, 0, 2, 1};
static const uint8_t leased[] = {192, 0, 2, 44};
static atomic_t headers, matches;
static struct net_if *nic;

struct sent {
    size_t len;
    uint8_t frame[PADDED];
};
K_MSGQ_DEFINE(tx, sizeof(struct sent), 4, 4);

void dmis31_lease_frame(struct net_if *iface, const uint8_t *data, size_t n)
{
    if (iface == nic && lease_reply_header(data, n, hw, sizeof hw)) atomic_inc(&headers);
}

void dmis31_lease_match(struct net_if *iface)
{
    if (iface == nic) atomic_inc(&matches);
}

static void init(struct net_if *iface)
{
    nic = iface;
    net_if_set_link_addr(iface, hw, sizeof hw, NET_LINK_ETHERNET);
    ethernet_init(iface);
    net_eth_carrier_on(iface);
}

static int transmit(const struct device *dev, struct net_pkt *pkt)
{
    ARG_UNUSED(dev);
    if (net_pkt_ll_proto_type(pkt) != NET_ETH_PTYPE_IP) return 0;
    struct sent item = {.len = net_pkt_get_len(pkt)};
    struct net_pkt_cursor saved;
    net_pkt_cursor_backup(pkt, &saved);
    net_pkt_cursor_init(pkt);
    int err = net_pkt_read(pkt, item.frame, MIN(item.len, sizeof item.frame));
    net_pkt_cursor_restore(pkt, &saved);
    if (err || item.len < OPTIONS || item.frame[IP + 9] != NET_IPPROTO_UDP ||
        sys_get_be16(item.frame + UDP) != DHCPV4_CLIENT_PORT) return err;
    return k_msgq_put(&tx, &item, K_NO_WAIT);
}

static DEVICE_API(ethernet, api) = {.iface_api.init = init, .send = transmit};
ETH_NET_DEVICE_INIT(s31_link, "virtual", NULL, NULL, NULL, NULL,
                    CONFIG_ETH_INIT_PRIORITY, &api, NET_ETH_MTU);

static uint16_t checksum(const uint8_t *p, size_t n, uint32_t sum)
{
    while (n >= 2) {
        sum += sys_get_be16(p);
        p += 2;
        n -= 2;
    }
    if (n) sum += *p << 8;
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    return (uint16_t)~sum;
}

static uint16_t udp_checksum(const uint8_t *frame, size_t length)
{
    return checksum(frame + IP + 12, length - (IP + 12),
                    NET_IPPROTO_UDP + length - UDP);
}

static uint32_t expect_client(uint8_t type, bool padded, bool broadcast)
{
    struct sent item;
    zassert_ok(k_msgq_get(&tx, &item, K_SECONDS(12)), "missing DHCP type %u", type);
    const uint8_t *p = item.frame;
    zassert_true(item.len <= sizeof item.frame);
    zassert_equal(sys_get_be16(p + IP + 2), item.len - IP);
    zassert_equal(sys_get_be16(p + UDP + 4), item.len - UDP);
    zassert_equal(checksum(p + IP, UDP - IP, 0), 0);
    zassert_equal(udp_checksum(p, item.len), 0);
    zassert_equal(p[BOOT], DHCPV4_MSG_BOOT_REQUEST);
    zassert_mem_equal(p + BOOT + offsetof(struct dhcp_msg, chaddr), hw, sizeof hw);
    zassert_equal(sys_get_be16(p + BOOT + offsetof(struct dhcp_msg, flags)),
                  broadcast ? DHCPV4_MSG_BROADCAST : DHCPV4_MSG_UNICAST);
    zassert_equal(p[OPTIONS], DHCPV4_OPTIONS_MSG_TYPE);
    zassert_equal(p[OPTIONS + 2], type, "got %u want %u", p[OPTIONS + 2], type);
    if (padded) zassert_equal(item.len, PADDED);
    else zassert_true(item.len < PADDED);
    size_t end = item.len;
    while (end > OPTIONS && p[end - 1] == DHCPV4_OPTIONS_PAD) end--;
    zassert_equal(p[end - 1], DHCPV4_OPTIONS_END);
    return sys_get_be32(p + BOOT + offsetof(struct dhcp_msg, xid));
}

enum scenario {
    NO_DNS, MULTIPLE_DNS, ROUTER_OPTIONS, UNICAST, BROADCAST,
    DROPPED_REPLIES, LOST_ON_DISCOVER, LOST_ON_REQUEST
};

static unsigned dns_count;
static bool vendor_option;

static void reply(uint8_t type, uint32_t xid, bool broadcast, bool bad_checksum)
{
    uint8_t frame[IP + NET_IPV4_MTU] = {0};
    if (broadcast) memset(frame, 0xff, sizeof hw);
    else memcpy(frame, hw, sizeof hw);
    memcpy(frame + sizeof hw, hw, sizeof hw);
    frame[2 * sizeof hw - 1]++;
    sys_put_be16(NET_ETH_PTYPE_IP, frame + 12);
    frame[IP] = 0x45;
    sys_put_be16(sizeof frame - IP, frame + IP + 2);
    frame[IP + 8] = 64;
    frame[IP + 9] = NET_IPPROTO_UDP;
    memcpy(frame + IP + 12, router, sizeof router);
    if (broadcast) memset(frame + IP + 16, 0xff, sizeof leased);
    else memcpy(frame + IP + 16, leased, sizeof leased);
    sys_put_be16(checksum(frame + IP, UDP - IP, 0), frame + IP + 10);
    sys_put_be16(DHCPV4_SERVER_PORT, frame + UDP);
    sys_put_be16(DHCPV4_CLIENT_PORT, frame + UDP + 2);
    sys_put_be16(sizeof frame - UDP, frame + UDP + 4);
    struct dhcp_msg *msg = (struct dhcp_msg *)(frame + BOOT);
    msg->op = DHCPV4_MSG_BOOT_REPLY;
    msg->htype = HARDWARE_ETHERNET_TYPE;
    msg->hlen = sizeof hw;
    msg->xid = net_htonl(xid);
    memcpy(msg->yiaddr, leased, sizeof leased);
    memcpy(msg->chaddr, hw, sizeof hw);
    sys_put_be32(0x63825363, frame + COOKIE);
    const uint8_t options[] = {
        DHCPV4_OPTIONS_MSG_TYPE, 1, type,
        DHCPV4_OPTIONS_SUBNET_MASK, 4, 255, 255, 255, 0,
        DHCPV4_OPTIONS_ROUTER, 4, 192, 0, 2, 1,
    };
    memcpy(frame + OPTIONS, options, sizeof options);
    size_t pos = OPTIONS + sizeof options;
    if (dns_count) {
        frame[pos++] = DHCPV4_OPTIONS_DNS_SERVER;
        frame[pos++] = dns_count * sizeof router;
        for (unsigned i = 0; i < dns_count; i++) {
            memcpy(frame + pos, router, sizeof router);
            pos += sizeof router;
            frame[pos - 1] += i;
        }
    }
    const uint8_t lease[] = {
        DHCPV4_OPTIONS_SERVER_ID, 4, 192, 0, 2, 1,
        DHCPV4_OPTIONS_LEASE_TIME, 4, 0, 0, 14, 16,
    };
    memcpy(frame + pos, lease, sizeof lease);
    pos += sizeof lease;
    if (vendor_option) {
        /* Reproduce option lengths only. Use a documentation PEN and dummy vendor data. */
        enum { vendor_identifying = 125, data_len = 28, documentation_pen = 32473 };
        frame[pos++] = vendor_identifying;
        frame[pos++] = sizeof(uint32_t) + 1 + data_len;
        sys_put_be32(documentation_pen, frame + pos);
        pos += sizeof(uint32_t);
        frame[pos++] = data_len;
        frame[pos++] = 1;
        frame[pos++] = data_len - 2;
        pos += data_len - 2;
    }
    zassert_true(pos < sizeof frame);
    frame[pos] = DHCPV4_OPTIONS_END;
    uint16_t sum = udp_checksum(frame, sizeof frame);
    sys_put_be16(sum ? sum : UINT16_MAX, frame + UDP + 6);
    if (bad_checksum) frame[sizeof frame - 1] ^= 1;
    struct net_pkt *pkt = net_pkt_rx_alloc_with_buffer(nic, sizeof frame, NET_AF_UNSPEC, 0,
                                                        K_NO_WAIT);
    zassert_not_null(pkt);
    zassert_ok(net_pkt_write(pkt, frame, sizeof frame));
    net_pkt_cursor_init(pkt);
    zassert_ok(net_recv_data(nic, pkt));
}

static void acquire(enum scenario test)
{
    vendor_option = test == ROUTER_OPTIONS;
    dns_count = vendor_option ? 2 : 1;
    if (test == NO_DNS) dns_count = 0;
    if (test == MULTIPLE_DNS) dns_count = CONFIG_DNS_RESOLVER_MAX_SERVERS + 1;
    atomic_clear(&headers);
    atomic_clear(&matches);
    net_dhcpv4_start(nic);
    uint32_t xid = expect_client(NET_DHCPV4_MSG_TYPE_DISCOVER, false, false);
    bool retry = test == BROADCAST || test == DROPPED_REPLIES || test == ROUTER_OPTIONS;
    if (test == ROUTER_OPTIONS) {
        xid = expect_client(NET_DHCPV4_MSG_TYPE_DISCOVER, true, true);
    } else if (retry) {
        reply(NET_DHCPV4_MSG_TYPE_OFFER, xid, true, true);
        reply(NET_DHCPV4_MSG_TYPE_OFFER, xid ^ 1, true, false);
        xid = expect_client(NET_DHCPV4_MSG_TYPE_DISCOVER, true, true);
        zassert_equal(atomic_get(&headers), 2);
        zassert_equal(atomic_get(&matches), 0);
    }
    if (test == LOST_ON_DISCOVER || test == LOST_ON_REQUEST) {
        if (test == LOST_ON_REQUEST) {
            reply(NET_DHCPV4_MSG_TYPE_OFFER, xid, false, false);
            xid = expect_client(NET_DHCPV4_MSG_TYPE_REQUEST, true, true);
        }
        net_eth_carrier_off(nic);
        k_sleep(K_MSEC(200));
        zassert_false(net_if_is_up(nic));
        net_eth_carrier_on(nic);
        uint32_t old = xid;
        xid = expect_client(NET_DHCPV4_MSG_TYPE_DISCOVER, false, false);
        zassert_not_equal(xid, old);
        atomic_clear(&headers);
        atomic_clear(&matches);
        reply(NET_DHCPV4_MSG_TYPE_ACK, old, true, false);
    }
    if (test == DROPPED_REPLIES) {
        zassert_equal(xid, expect_client(NET_DHCPV4_MSG_TYPE_DISCOVER, true, false));
    }
    reply(NET_DHCPV4_MSG_TYPE_OFFER, xid, test == BROADCAST || test == ROUTER_OPTIONS, false);
    xid = expect_client(NET_DHCPV4_MSG_TYPE_REQUEST, true, true);
    if (test == DROPPED_REPLIES) {
        zassert_equal(xid, expect_client(NET_DHCPV4_MSG_TYPE_REQUEST, true, false));
    }
    reply(NET_DHCPV4_MSG_TYPE_ACK, xid, test != DROPPED_REPLIES, false);
    for (int i = 0; i < 120 && !net_if_ipv4_get_global_addr(nic, NET_ADDR_PREFERRED); i++)
        k_sleep(K_MSEC(100));
    struct net_in_addr *addr = net_if_ipv4_get_global_addr(nic, NET_ADDR_PREFERRED);
    zassert_not_null(addr);
    zassert_mem_equal(addr->s4_addr, leased, sizeof leased);
    unsigned stale = (test == LOST_ON_DISCOVER || test == LOST_ON_REQUEST);
    zassert_equal(atomic_get(&headers), retry && !vendor_option ? 4 : 2 + stale);
    zassert_equal(atomic_get(&matches), 2);
    if (dns_count) {
        const struct dns_resolve_context *ctx = dns_resolve_get_default();
        for (unsigned i = 0; i < MIN(dns_count, CONFIG_DNS_RESOLVER_MAX_SERVERS); i++) {
            const struct dns_server_info *server = &ctx->servers[i];
            zassert_equal(server->if_index, net_if_get_by_iface(nic));
            zassert_true(server->sock >= 0);
            zassert_equal(net_sin(&server->dns_server)->sin_addr.s4_addr[3], router[3] + i);
        }
    }
    net_dhcpv4_stop(nic);
    struct sent released;
    while (k_msgq_get(&tx, &released, K_NO_WAIT) == 0) {
        zassert_equal(released.frame[OPTIONS + 2], NET_DHCPV4_MSG_TYPE_RELEASE);
    }
}

ZTEST(acquisition, test_offer_without_dns) { acquire(NO_DNS); }
ZTEST(acquisition, test_more_dns_servers_than_slots) { acquire(MULTIPLE_DNS); }
ZTEST(acquisition, test_broadcast_two_dns_and_vendor_data) { acquire(ROUTER_OPTIONS); }
ZTEST(acquisition, test_unicast_offer) { acquire(UNICAST); }
ZTEST(acquisition, test_retry_broadcast) { acquire(BROADCAST); }
ZTEST(acquisition, test_replies_lost) { acquire(DROPPED_REPLIES); }
ZTEST(acquisition, test_link_lost_during_discovery) { acquire(LOST_ON_DISCOVER); }
ZTEST(acquisition, test_link_lost_before_ack) { acquire(LOST_ON_REQUEST); }
ZTEST_SUITE(acquisition, NULL, NULL, NULL, NULL, NULL);
