"""Exercise the DMIS31 receive-only workaround without a network or MDIO bus."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from scripts.diagnostic_config import check_extra, check_resolved

ROOT = Path(__file__).resolve().parents[1]
APP = ROOT / "apps/device_runtime"


class RmiiRecovery(unittest.TestCase):
    def test_controls_require_the_private_dhcp_build(self):
        request = """CONFIG_DMIS31_LAB_PROFILE_OFFSET=0x4000
CONFIG_DMIS31_USB_CLOCK=y
CONFIG_DMIS31_USB_CLOCK_OFFSET=0x5000
CONFIG_DMIS31_LINK_CHECK=y
CONFIG_DMIS31_DHCP_RETRY=y
CONFIG_DMIS31_LINK_RETRY_10M=y
CONFIG_DMIS31_RMII_RECOVERY=y
"""
        for limit in (8, 30):
            config = request + f"CONFIG_DMIS31_RMII_SAMPLES={limit}\n"
            values = check_extra(config, "robot-turns")
            text = config + "".join("CONFIG_" + key + "=y\n" for key in (
                "ETH_ESP32", "SOC_SERIES_ESP32S31", "PHY_GENERIC_MII",
                "NET_STATISTICS", "NET_STATISTICS_PER_INTERFACE", "NET_STATISTICS_UDP",
                "NET_DHCPV4_ACCEPT_UNICAST", "NET_UDP_CHECKSUM"))
            check_resolved(text, values)
            with self.assertRaises(ValueError):
                check_resolved(text.replace("CONFIG_PHY_GENERIC_MII=y", ""), values)
        for bad in ("CONFIG_DMIS31_RMII_SAMPLES=0", "CONFIG_DMIS31_RX_SNAPSHOT=y",
                    "CONFIG_DMIS31_LAB_IPV4=\"192.168.1.2\""):
            with self.assertRaises(ValueError):
                check_extra(request + bad, "robot-turns")
        with self.assertRaises(ValueError):
            check_extra(request.replace("CONFIG_DMIS31_LINK_RETRY_10M=y", ""), "robot-turns")

    def test_crc_qualification_and_masked_writes(self):
        driver = (APP / "src/network/rmii_recovery.c").read_text()
        code = r"""
#include <assert.h>
#include <errno.h>
#include <stddef.h>
#include <zephyr/net/mii.h>
#include "rmii_recovery.h"
struct device { int unused; };
static uint16_t page, reg, original;
static bool saved, unsupported, fail_read, corrupt_write;
static unsigned writes;
static int phy_read(const struct device *d, uint16_t n, uint32_t *v) {
    if (n == RTL_PAGE_SELECT) *v = page;
    else if (n == MII_PHYID1R) *v = RTL8201F_ID1;
    else if (n == MII_PHYID2R) *v = RTL8201F_ID2 + unsupported;
    else if (page == RTL_RMII_PAGE && n == RTL_RMSR && !fail_read) *v = reg;
    else return -EIO;
    return 0;
}
static int phy_write(const struct device *d, uint16_t n, uint32_t v) {
    if (n == RTL_PAGE_SELECT) page = v;
    else {
        assert(n == RTL_RMSR && page == RTL_RMII_PAGE);
        reg = v ^ (corrupt_write ? 0x10 : 0);
        corrupt_write = false;
        writes++;
    }
    return 0;
}
""" + driver[driver.index("static int get_reg"):driver.index("void rmii_begin")] + r"""
int main(void) {
    struct rx_window w = {0};
    const unsigned n = CONFIG_DMIS31_RMII_SAMPLES, ms = CONFIG_DMIS31_RMII_WINDOW_MS;
    assert(rmii_evaluate(&w,ms,true,0,0) == RX_WAIT);
    assert(rmii_evaluate(&w,ms,false,0,817) == RX_WAIT);
    assert(rmii_evaluate(&w,ms,true,1,817) == RX_WAIT);
    assert(rmii_evaluate(&w,ms-1,true,0,817) == RX_WAIT);
    assert(rmii_evaluate(&w,ms,true,0,n-1) == RX_WAIT);
    assert(rmii_evaluate(&w,ms,true,0,n) == RX_NEXT);
    w.step = 1;
    rmii_reset_window(&w, ms, 0, n);
    assert(rmii_evaluate(&w,ms+1,false,0,n) == RX_RESTORE);
    assert(rmii_evaluate(&w,2*ms,true,0,n) == RX_RESTORE);
    assert(rmii_evaluate(&w,2*ms,true,n,n) == RX_FINISH);
    assert(rmii_evaluate(&w,CONFIG_DMIS31_RMII_LIMIT_MS,true,0,n+1) == RX_RESTORE);
    w.step = RTL_RX_STEPS - 1;
    assert(rmii_evaluate(&w,2*ms,true,0,2*n) == RX_RESTORE);
    unsupported = true;
    assert(dmis31_rtl_rx_offset(NULL,1) == -ENOTSUP && !writes);
    unsupported = false;
    fail_read = true;
    assert(dmis31_rtl_rx_offset(NULL,1) != 0 && !page && !writes);
    fail_read = false;
    assert(dmis31_rtl_rx_offset(NULL,1) != 0 && !page && !writes);
    for (unsigned start = 0; start < RTL_RX_STEPS; ++start) {
        reg = 0x7f0b | start << RTL_RX_SHIFT;
        saved = false;
        uint16_t prior = reg;
        unsigned mask = 0;
        for (unsigned step = 1; step < RTL_RX_STEPS; ++step) {
            assert(!dmis31_rtl_rx_offset(NULL,step) && !page);
            assert((reg & ~RTL_RX_MASK) == (prior & ~RTL_RX_MASK));
            mask |= 1u << ((reg & RTL_RX_MASK) >> RTL_RX_SHIFT);
        }
        assert(!dmis31_rtl_rx_offset(NULL,0) && !page && reg == prior);
        assert((mask | (1u << start)) == 0xffff);
        corrupt_write = true;
        assert(dmis31_rtl_rx_offset(NULL,1) != 0 && !page && reg == prior);
    }
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            for samples, ms in ((8, 1200), (16, 2500)):
                exe = Path(tmp) / "rmii"
                subprocess.run(["cc", "-std=c11", "-Wall", "-Werror", "-fsanitize=undefined",
                                "-fno-sanitize-recover=all", f"-DCONFIG_DMIS31_RMII_SAMPLES={samples}",
                                f"-DCONFIG_DMIS31_RMII_WINDOW_MS={ms}",
                                "-DCONFIG_DMIS31_RMII_LIMIT_MS=90000",
                                "-I", APP / "include/network", "-I", ROOT.parent / "zephyr/include",
                                "-x", "c", "-", "-o", exe], input=code, text=True, check=True)
                subprocess.run([exe], check=True)
