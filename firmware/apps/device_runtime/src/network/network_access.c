/* SPDX-License-Identifier: Apache-2.0 */
/* Own the selected interface and its address acquisition for both builds.
 * DHCP remains the only authority for accepting a lease. */
#include <zephyr/kernel.h>
#include <zephyr/net/socket.h>
#include <string.h>
#include "network_access.h"
#include "link_status.h"
#include <zephyr/net/net_if.h>
#include <zephyr/net/dhcpv4.h>
#ifdef CONFIG_DMIS31_LINK_CHECK
#include <zephyr/net/ethernet.h>
#include <zephyr/net/phy.h>
#include "lan_startup.h"
#ifdef CONFIG_DMIS31_RMII_RECOVERY
#include "rmii_recovery.h"
#endif
#endif
#ifdef CONFIG_WIFI
#include <zephyr/net/wifi_mgmt.h>
#endif

BUILD_ASSERT(!IS_ENABLED(CONFIG_NET_DHCPV4_DNS_SERVER_VIA_INTERFACE) ||
             IS_ENABLED(CONFIG_NET_INTERFACE_NAME),
             "Binding DHCP DNS servers requires interface names");

static struct net_if *iface;
#ifdef CONFIG_DMIS31_DHCP_RETRY
#include "lease_probe.h"
#ifdef CONFIG_DMIS31_RX_TRACE
#include "rx_trace.h"
#endif
static atomic_t watching_lease, lease_headers, lease_matches;

/* Called by the pinned Zephyr patches. The DHCP client alone decides
 * validity. The counters stop at the first preferred address. */
void dmis31_lease_frame(struct net_if *in, const uint8_t *data, size_t n)
{
    if (!atomic_get(&watching_lease) || in != iface) return;
    const struct net_linkaddr *ll = net_if_get_link_addr(in);
    if (ll && lease_reply_header(data, n, ll->addr, ll->len))
        atomic_inc(&lease_headers);
}

void dmis31_lease_match(struct net_if *in)
{
    if (atomic_get(&watching_lease) && in == iface) atomic_inc(&lease_matches);
}
#endif

#ifdef CONFIG_DMIS31_DISCOVERY_REFRESH
BUILD_ASSERT(DT_NODE_HAS_COMPAT(DT_PHANDLE(DT_NODELABEL(eth), phy_handle), ethernet_phy));
BUILD_ASSERT(CONFIG_DMIS31_DISCOVERY_REFRESH_MS < CONFIG_DMIS31_TRIAL_TIMEOUT_MS);
extern int dmis31_mii_refresh(const struct device *phy, bool (*waiting)(void));
static struct discovery_window discovery;

/* Both counters are updated before the client can enter REQUESTING.
 * Recheck after MDIO reads so that an incoming offer wins the race. */
static bool unanswered(void)
{
    return atomic_get(&watching_lease) && net_if_is_up(iface) &&
           iface->config.dhcpv4.state == NET_DHCPV4_SELECTING &&
           !atomic_get(&lease_headers) && !atomic_get(&lease_matches);
}
#endif

const char *access_start(void)
{
    iface = net_if_get_default();
    if (!iface) return LINK_STATUS("NO IF");
#ifdef CONFIG_DMIS31_LINK_CHECK
    if (!device_is_ready(net_if_get_device(iface))) return LINK_STATUS("ETH INIT");
    if (!device_is_ready(net_eth_get_phy(iface))) return LINK_STATUS("PHY INIT");
#endif
#if defined(CONFIG_DMIS31_LAB_IPV4)
    if (CONFIG_DMIS31_LAB_IPV4[0]) {
        struct net_in_addr ip;
        BUILD_ASSERT(CONFIG_NET_IPV4_DEFAULT_NETMASK == 24);
        if (net_addr_pton(NET_AF_INET, CONFIG_DMIS31_LAB_IPV4, &ip) ||
            !net_ipv4_is_private_addr(&ip) || !ip.s4_addr[3] || ip.s4_addr[3] == 255)
            return LINK_STATUS("ADDRESS");
        /* link_online waits for the tentative address to pass ARP probes. */
        if (!net_if_ipv4_addr_add(iface, &ip, NET_ADDR_MANUAL, 0)) return LINK_STATUS("ADDRESS");
    } else
#endif
    {
#ifdef CONFIG_DMIS31_DHCP_RETRY
        atomic_set(&watching_lease, 1);
#ifdef CONFIG_DMIS31_RMII_RECOVERY
        rmii_begin(iface);
#endif
#endif
        net_dhcpv4_start(iface);
    }
    return NULL;
}

#ifdef CONFIG_DMIS31_RX_TRACE
void access_trace_start(void)
{
    if (atomic_get(&watching_lease)) rx_trace_start(iface);
}
#endif

#ifdef CONFIG_WIFI
bool access_wifi_connect(const struct robot_profile *p)
{
    struct wifi_connect_req_params req = {
        .ssid = (uint8_t *)p->ssid, .ssid_length = strlen(p->ssid),
        .psk = (uint8_t *)p->password, .psk_length = strlen(p->password),
        .channel = WIFI_CHANNEL_ANY, .band = WIFI_FREQ_BAND_UNKNOWN,
        .security = WIFI_SECURITY_TYPE_PSK, .mfp = WIFI_MFP_OPTIONAL,
        .timeout = SYS_FOREVER_MS,
    };
    if (net_mgmt(NET_REQUEST_WIFI_CONNECT, iface, &req, sizeof(req))) return false;
    return true;
}
#endif

bool access_carrier(void)
{
    return iface && net_if_is_carrier_ok(iface);
}

bool link_online(void)
{
    bool preferred = access_carrier() &&
                     net_if_ipv4_get_global_addr(iface, NET_ADDR_PREFERRED);
#ifdef CONFIG_DMIS31_DHCP_RETRY
    if (preferred && atomic_get(&watching_lease)) {
        atomic_clear(&watching_lease);
#ifdef CONFIG_DMIS31_RMII_RECOVERY
        rmii_finish();
#endif
#ifdef CONFIG_DMIS31_RX_TRACE
        rx_trace_stop();
#endif
    }
#endif
    return preferred;
}

#ifdef CONFIG_DMIS31_LINK_CHECK
#ifdef CONFIG_DMIS31_DHCP_RETRY
/* A diagnostic snapshot only. Never use a sampled DHCP state for authorization. */
static const char *lease_stage(enum net_dhcpv4_state state)
{
    switch (state) {
    case NET_DHCPV4_DISABLED: return "DHCP OFF";
    case NET_DHCPV4_INIT: return "DHCP INIT";
    case NET_DHCPV4_SELECTING: return "DISCOVER";
    case NET_DHCPV4_REQUESTING: return "REQUEST";
    case NET_DHCPV4_BOUND: return "IP CHECK";
    case NET_DHCPV4_DECLINE: return "DECLINE";
    default: return "DHCP";
    }
}
#endif

const char *link_wait_status(void)
{
    static struct lan_startup boot;
    static char text[160];
    struct phy_link_state state = {0};
    const struct device *phy = net_eth_get_phy(iface);
    if (phy_get_link_state(phy, &state)) {
#ifdef CONFIG_DMIS31_DISCOVERY_REFRESH
        discovery.deadline = 0;
#endif
        return LINK_STATUS("PHY READ");
    }
    const bool carrier = net_if_is_carrier_ok(iface);
    const int64_t now = k_uptime_get();
    const unsigned speed = !state.is_up ? 0 : PHY_LINK_IS_SPEED_100M(state.speed) ? 100 : 10;
    bool allow_retry = IS_ENABLED(CONFIG_DMIS31_LINK_RETRY_10M);
#ifdef CONFIG_DMIS31_DHCP_RETRY
    allow_retry = allow_retry && atomic_get(&watching_lease);
#endif
    enum lan_action action = lan_sample(&boot, now, speed, allow_retry);
    /* Only physical losses can narrow the advertised modes. */
    if (action != LAN_KEEP) {
        enum phy_link_speed speeds = LINK_HALF_10BASE | LINK_FULL_10BASE;
        if (action == LAN_RESTORE) speeds |= LINK_HALF_100BASE | LINK_FULL_100BASE;
        int rc = phy_configure_link(phy, speeds, 0);
        if (rc && rc != -EALREADY) return LINK_STATUS("PHY CONFIG");
    }
#ifdef CONFIG_DMIS31_DISCOVERY_REFRESH
    if (discovery_due(&discovery, now, speed == 100 && carrier && unanswered(),
                      iface->stats.udp.sent, iface->stats.bytes.received)) {
        int rc = dmis31_mii_refresh(phy, unanswered);
        discovery.spent = rc != -EBUSY;
        if (!rc) {
            /* Do not count our own carrier-down notification as a cable loss. */
            boot.speed = 0;
            discovery.restarted = true;
            return LINK_STATUS("LAN");
        }
    }
#endif
#ifdef CONFIG_DMIS31_RMII_RECOVERY
    rmii_poll(now, speed == 10 && carrier && net_if_is_up(iface));
#endif
    const char *stage = !net_if_is_admin_up(iface) ? "IF DOWN" :
                        !speed ? "LAN" : !carrier ? "CARRIER" :
#ifdef CONFIG_DMIS31_LAB_IPV4
                        CONFIG_DMIS31_LAB_IPV4[0] ? "ADDRESS" :
#endif
                        "DHCP";
#ifdef CONFIG_DMIS31_DHCP_RETRY
    if (speed && carrier && net_if_is_admin_up(iface))
        stage = net_if_is_up(iface) ? lease_stage(iface->config.dhcpv4.state) : "IF WAIT";
#ifdef CONFIG_DMIS31_RX_TRACE
    rx_trace_report(now, speed, PHY_LINK_IS_FULL_DUPLEX(state.speed), boot.drops,
                    atomic_get(&lease_headers), atomic_get(&lease_matches));
#endif
    snprintk(text, sizeof text, LINK_STATUS("%s\n%us %uM%s L%u\nT%u R%u E%u B%u\n")
#ifdef CONFIG_DMIS31_RMII_RECOVERY
             "C%u A%u H%u X%u",
#else
             "S%u H%u X%u",
#endif
             stage,
             (unsigned)(now / MSEC_PER_SEC), speed,
             !speed ? "" : PHY_LINK_IS_FULL_DUPLEX(state.speed) ? "F" : "H", boot.drops,
             (unsigned)iface->stats.udp.sent, (unsigned)iface->stats.udp.recv,
             (unsigned)iface->stats.udp.chkerr, (unsigned)iface->stats.bytes.received,
#ifdef CONFIG_DMIS31_RMII_RECOVERY
             rmii_crc_count(), rmii_attempts(),
#else
             (unsigned)iface->stats.bytes.sent,
#endif
             (unsigned)atomic_get(&lease_headers),
             (unsigned)atomic_get(&lease_matches));
#ifdef CONFIG_DMIS31_DISCOVERY_REFRESH
    size_t used = strlen(text);
    snprintk(text + used, sizeof text - used, " N%u", (unsigned)discovery.restarted);
#endif
#else
    snprintk(text, sizeof text, LINK_STATUS("%s\n%us  %uM  L%u"), stage,
             (unsigned)(now / MSEC_PER_SEC), speed, boot.drops);
#endif
    return text;
}
#endif
