/* SPDX-License-Identifier: Apache-2.0 */
#include <zephyr/kernel.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/mii.h>
#include <zephyr/net/phy.h>
#include "rmii_recovery.h"

/* One external-clock RMII interface on this board. The network thread owns
 * the policy, the PHY driver serializes page selection with its link monitor. */
BUILD_ASSERT(DT_ENUM_HAS_VALUE(DT_NODELABEL(eth), phy_connection_type, rmii));
BUILD_ASSERT(!DT_NODE_HAS_PROP(DT_NODELABEL(eth), ref_clk_output_gpios));
extern void dmis31_rx_collect(const struct device *dev, bool active);
extern int dmis31_mii_rx_adjust(const struct device *dev, unsigned step);
static struct net_if *source;
static atomic_t enabled, good_count, crc_count;
static struct rx_window window;
static uint16_t original;
static bool saved;
static unsigned attempts;

/* Called on the RX thread before the normal discard path. No packet data. */
void dmis31_rx_quality(bool error, bool crc)
{
    if (!atomic_get(&enabled)) return;
    if (crc) atomic_inc(&crc_count);
    else if (!error) atomic_inc(&good_count);
}

unsigned rmii_crc_count(void) { return (uint32_t)atomic_get(&crc_count); }
unsigned rmii_attempts(void) { return attempts; }

static int get_reg(const struct device *phy, uint16_t reg, uint16_t *value)
{
    uint32_t read = 0;
    if (phy_read(phy, reg, &read)) return -EIO;
    *value = (uint16_t)read;
    return 0;
}

static bool set_reg(const struct device *phy, uint16_t reg, uint16_t value)
{
    uint16_t actual;
    return !phy_write(phy, reg, value) && !get_reg(phy, reg, &actual) && actual == value;
}

/* Runs under the MII driver mutex. Never change a different silicon
 * revision, an unexpected page, or a non-RMII device. No nonvolatile writes. */
int dmis31_rtl_rx_offset(const struct device *phy, unsigned step)
{
    uint16_t id1, id2, page, value;
    if (step >= RTL_RX_STEPS || get_reg(phy, RTL_PAGE_SELECT, &page) || page ||
        get_reg(phy, MII_PHYID1R, &id1) || get_reg(phy, MII_PHYID2R, &id2) ||
        id1 != RTL8201F_ID1 || id2 != RTL8201F_ID2) return -ENOTSUP;
    int rc = -EIO;
    if (set_reg(phy, RTL_PAGE_SELECT, RTL_RMII_PAGE) &&
        !get_reg(phy, RTL_RMSR, &value) && value != UINT16_MAX && (value & RTL_RMII_MODE)) {
        if (!saved) {
            original = value;
            saved = true;
        }
        /* A reset or other writer can change the board setting. */
        if ((value & ~RTL_RX_MASK) == (original & ~RTL_RX_MASK)) {
            if (set_reg(phy, RTL_RMSR, rmii_setting(original, step))) rc = 0;
            else (void)set_reg(phy, RTL_RMSR, original);
        }
    }
    if (!set_reg(phy, RTL_PAGE_SELECT, page) && !set_reg(phy, RTL_PAGE_SELECT, page))
        return -EIO;
    return rc;
}

void rmii_begin(struct net_if *iface)
{
    source = iface;
    atomic_set(&enabled, 1);
    dmis31_rx_collect(net_if_get_device(source), true);
}

void rmii_finish(void)
{
    if (atomic_cas(&enabled, 1, 0)) dmis31_rx_collect(net_if_get_device(source), false);
}

void rmii_poll(int64_t now, bool link10)
{
    if (!atomic_get(&enabled)) return;
    uint32_t good = atomic_get(&good_count), crc = rmii_crc_count();
    enum rx_action action = rmii_evaluate(&window, now, link10, good, crc);
    if (action == RX_WAIT) {
        if (!link10 || (!window.step && good != window.good))
            rmii_reset_window(&window, now, good, crc);
        return;
    }
    if (action == RX_FINISH) {
        rmii_finish();
        return;
    }
    unsigned next = action == RX_RESTORE ? 0 : window.step + 1;
    const struct device *phy = net_eth_get_phy(source);
    int rc = dmis31_mii_rx_adjust(phy, next);
    if (rc == -EAGAIN) return;
    if (rc || !next) {
        if (rc && window.step) (void)dmis31_mii_rx_adjust(phy, 0);
        rmii_finish();
        return;
    }
    window.step = next;
    attempts++;
    rmii_reset_window(&window, now, atomic_get(&good_count), rmii_crc_count());
}
