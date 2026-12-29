"""Compile the pinned MII poller against scripted PHY register reads."""
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

ZEPHYR = Path(__file__).resolve().parents[2] / "zephyr"
DRIVER = ZEPHYR / "drivers/ethernet/phy/phy_mii.c"

HEADER = r"""
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#define BIT(n) (1u << (n))
#include <zephyr/net/mii.h>
#define LOG_DBG(...) ((void)cfg)
#define LOG_INF(...) ((void)cfg)
#define K_MSEC(x) (x)
#define CONFIG_PHY_AUTONEG_TIMEOUT_MS 4000
#define sys_timepoint_calc(t) (t)
#define sys_timepoint_expired(t) (expired)
#define unlikely(x) (x)
#define MII_1KSTSR_OFFSET 2
enum phy_link_speed { LINK_HALF_10BASE=1, LINK_FULL_10BASE, LINK_HALF_100BASE,
    LINK_FULL_100BASE, LINK_HALF_1000BASE, LINK_FULL_1000BASE };
struct phy_mii_dev_config { int phy_addr; };
struct phy_link_state { int is_up; enum phy_link_speed speed; };
struct phy_mii_dev_data {
    struct phy_link_state state;
    bool autoneg_in_progress;
    int mutex, monitor_work;
    bool gigabit_supported, refresh_pending;
    int autoneg_timeout;
};
struct device { void *config; struct phy_mii_dev_data *data; };
static int expired, latched, broken;
static uint16_t control = MII_BMCR_AUTONEG_ENABLE;
static uint16_t status, partner = MII_ADVERTISE_100_FULL;
static int peer_reads, fail_second;
static int phy_mii_reg_read(const struct device *dev, int addr, uint16_t *reg)
{
    if (addr == MII_BMSR) {
        if (!latched && fail_second) return -EIO;
        *reg = latched ? 0 : status;
        latched = 0;
    } else if (addr == MII_BMCR) {
        *reg = control;
    } else if (addr == MII_ANAR || addr == MII_ANLPAR) {
        if (broken) return -EIO;
        if (addr == MII_ANAR) *reg = MII_ADVERTISE_ALL;
        else { peer_reads++; *reg = partner; }
    } else return -EIO;
    return 0;
}
#define phy_mii_get_link_speed_bmcr_reg(d,b) LINK_FULL_100BASE
static int check_autonegotiation_completion(const struct device *);
"""
REFRESH = r"""
#include <assert.h>
#define PHY_LINK_IS_SPEED_100M(x) ((x)==LINK_FULL_100BASE || (x)==LINK_HALF_100BASE)
#define K_NO_WAIT 0
#define CONFIG_PHY_MONITOR_PERIOD 500
static bool busy, reply, fail_write;
static int writes, notifications, scheduled;
static bool waiting(void) { return !reply; }
static int k_mutex_lock(int *m, int t)
{
    assert(!*m && !t);
    if (busy) return -EBUSY;
    *m = 1;
    return 0;
}
static void k_mutex_unlock(int *m) { assert(*m == 1); *m = 0; }
static void k_work_reschedule(int *w, int t) { assert(t == CONFIG_PHY_MONITOR_PERIOD); scheduled++; }
static void invoke_link_cb(const struct device *dev)
{
    assert(!dev->data->state.is_up && !dev->data->state.speed);
    notifications++;
}
static int phy_mii_reg_write(const struct device *dev, int reg, uint16_t value)
{
    assert(dev->data->mutex && reg == MII_BMCR && value == (control | MII_BMCR_AUTONEG_RESTART));
    if (fail_write) return -EIO;
    writes++;
    return 0;
}
"""

CASES = r"""
#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)
int main(void)
{
    struct phy_mii_dev_data data = {0};
    struct device dev = { .data = &data };
    status = MII_BMSR_LINK_STATUS;
    CHECK(update_link_state(&dev) == -EINPROGRESS);
    expired = 1;
    CHECK(check_autonegotiation_completion(&dev) == -ETIMEDOUT);
    status |= MII_BMSR_AUTONEG_COMPLETE;
    broken = 1;
    CHECK(update_link_state(&dev) == -EIO);
    broken = 0;
    CHECK(update_link_state(&dev) == 0 && data.state.is_up);
    CHECK(data.state.speed == LINK_FULL_100BASE);
    latched = 1;
    CHECK(update_link_state(&dev) == -EAGAIN && data.state.is_up);
    CHECK(peer_reads == 2 && !data.refresh_pending);
    CHECK(update_link_state(&dev) == -EAGAIN && peer_reads == 2);
    partner = MII_ADVERTISE_10_FULL;
    latched = 1;
    CHECK(update_link_state(&dev) == 0 && data.state.speed == LINK_FULL_10BASE);
    CHECK(data.state.is_up && !data.refresh_pending);
    partner = MII_ADVERTISE_10_HALF;
    latched = fail_second = 1;
    CHECK(update_link_state(&dev) == -EIO && data.refresh_pending);
    fail_second = 0;
    broken = 1;
    CHECK(update_link_state(&dev) == -EIO && data.refresh_pending);
    broken = 0;
    CHECK(update_link_state(&dev) == 0 && data.state.speed == LINK_HALF_10BASE);
    partner = MII_ADVERTISE_100_HALF;
    latched = 1;
    expired = 0;
    status = MII_BMSR_LINK_STATUS;
    CHECK(update_link_state(&dev) == -EINPROGRESS && data.refresh_pending);
    expired = 1;
    CHECK(check_autonegotiation_completion(&dev) == -ETIMEDOUT && data.refresh_pending);
    status |= MII_BMSR_AUTONEG_COMPLETE;
    CHECK(update_link_state(&dev) == 0 && data.state.speed == LINK_HALF_100BASE);
    latched = 1;
    partner = MII_ADVERTISE_100_FULL;
    CHECK(update_link_state(&dev) == 0 && data.state.speed == LINK_FULL_100BASE);
    CHECK(!data.refresh_pending && data.state.is_up);
    status = 0;
    CHECK(update_link_state(&dev) == 0 && !data.state.is_up);
    CHECK(update_link_state(&dev) == -EAGAIN);
    status = MII_BMSR_LINK_STATUS | MII_BMSR_AUTONEG_COMPLETE;
    CHECK(update_link_state(&dev) == 0 && data.state.is_up);
    busy = true;
    CHECK(dmis31_mii_refresh(&dev, waiting) == -EBUSY);
    busy = false;
    reply = true;
    CHECK(dmis31_mii_refresh(&dev, waiting) == -EALREADY);
    reply = false;
    control = 0;
    CHECK(dmis31_mii_refresh(&dev, waiting) == -EALREADY);
    control = MII_BMCR_AUTONEG_ENABLE | MII_BMCR_ISOLATE;
    CHECK(dmis31_mii_refresh(&dev, waiting) == -EALREADY);
    control = MII_BMCR_AUTONEG_ENABLE | MII_BMCR_DUPLEX_MODE;
    data.state.speed = LINK_FULL_10BASE;
    CHECK(dmis31_mii_refresh(&dev, waiting) == -EALREADY);
    data.state.speed = LINK_FULL_100BASE;
    fail_write = true;
    CHECK(dmis31_mii_refresh(&dev, waiting) == -EIO && data.state.is_up);
    fail_write = false;
    CHECK(!writes && !notifications && !scheduled);
    CHECK(!dmis31_mii_refresh(&dev, waiting));
    CHECK(notifications == 1 && writes == 1 && scheduled == 1 && !data.mutex);
    CHECK(update_link_state(&dev) == 0 && data.state.speed == LINK_FULL_100BASE);
    return 0;
}
"""


class PhyRecovery(unittest.TestCase):
    def test_latch_loss_timeout_read_error_and_reconnect(self):
        src = DRIVER.read_text()
        code = src[src.index("static int update_link_state("):
                   src.index("static void monitor_work_handler(")]
        start = src.index("int dmis31_mii_refresh(")
        code += src[start:src.index("\n}", start) + 2]
        with tempfile.TemporaryDirectory() as temp:
            exe = Path(temp) / "phy"
            subprocess.run([os.environ.get("HOSTCC", "cc"), "-std=c11", "-I",
                            str(ZEPHYR / "include"), "-x", "c", "-", "-o", str(exe)],
                           input=HEADER + REFRESH + code + CASES, text=True, check=True)
            subprocess.run([exe], check=True)
