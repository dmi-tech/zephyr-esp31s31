"""Host tests for the opt-in, direct-boot S31 Ethernet diagnostics."""
import re
import subprocess
import struct
import zlib
from scripts.read_rx_trace import sector_snapshots, snapshots
import tempfile
import unittest
from pathlib import Path

from scripts.diagnostic_config import check_extra, check_panel_clock, check_resolved


ROOT = Path(__file__).resolve().parents[1]


def run_c(code):
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "probe"
        subprocess.run(["cc", "-std=c11", "-Wall", "-Werror", "-fsanitize=undefined",
                        "-fno-sanitize-recover=all", "-I", str(ROOT / "apps/device_runtime/include/network"),
                        "-x", "c", "-", "-o", str(exe)], input=code, text=True, check=True)
        subprocess.run([exe], check=True)


class LeaseProbe(unittest.TestCase):
    def test_deployment_addresses_stay_out_of_runtime_and_board_profiles(self):
        runtime = ROOT / "apps/device_runtime"
        # Reject concrete endpoints. A wildcard address denotes an
        # unconfigured interface and format strings take the provisioned host.
        address = re.compile(
            r"(?i)\b(?!0\.0\.0\.0\b)(?:\d{1,3}\.){3}\d{1,3}\b|"
            r"\b(?:[a-f0-9]{2}:){5}[a-f0-9]{2}\b|"
            r"(?:https?|wss?)://[a-z0-9_-]+(?:\.[a-z0-9_-]+)+|"
            r"\b[a-z0-9_-]+(?:\.[a-z0-9_-]+)*\.(?:vn|com|net|org|local)\b"
        )
        for section in ("include", "src", "boards", "profiles", "config"):
            for file in (runtime / section).rglob("*"):
                if file.suffix not in (".c", ".h", ".conf", ".overlay", ".cmake") and not file.name.startswith("Kconfig"):
                    continue
                with self.subTest(file=file.relative_to(ROOT)):
                    for line in file.read_text().splitlines():
                        for literal in re.findall(r'"([^"\n]*)"', line):
                            self.assertNotRegex(literal, address)

    def test_diagnostic_clock_cannot_exceed_panel_rating(self):
        for rate in ("4000000", "10000000", "16000000"):
            check_panel_clock(rate)
        for rate in ("0", "-1000000", "16000001", "01000000", "4000000 -DOTHER"):
            with self.assertRaises(ValueError):
                check_panel_clock(rate)

    def test_no_embedded_site_or_persona_in_session_code(self):
        runtime = ROOT / "apps/device_runtime"
        for path in ("src/application/companion_main.c", "src/application/robot_demo.c",
                     "src/network/network_access.c", "src/network/voice_link.c", "src/network/rx_trace.c",
                     "src/audio/edge/local_wake.c"):
            text = (runtime / path).read_text()
            with self.subTest(path=path):
                self.assertNotRegex(text, r'(?i)(?:https?|wss?)://|(?:\d{1,3}\.){3}\d{1,3}\b')
                self.assertNotRegex(text, r'(?i)\b(?:[a-f0-9]{2}:){5}[a-f0-9]{2}\b')
                self.assertNotRegex(text, r'"[^"\n]*[^\x00-\x7f][^"\n]*"')
                self.assertNotRegex(text, r'#include "[^"]+\.inc"(?<!wake_model\.inc")')

    def test_recovery_policy_is_selected_outside_source(self):
        for losses in (1, 7):
            policy = f"CONFIG_DMIS31_LAN_LOSSES={losses}"
            options = check_extra(policy, "robot-turns")
            check_resolved("CONFIG_DMIS31_LAB_PROFILE_OFFSET=0\n" + policy, options)
            with self.assertRaises(ValueError):
                check_resolved("CONFIG_DMIS31_LAB_PROFILE_OFFSET=0", options)
        for bad in ("-1", "0", "33", "01", "y"):
            with self.assertRaises(ValueError):
                check_extra("CONFIG_DMIS31_LAN_LOSSES=" + bad, "robot-turns")

    def test_usb_scratch_strict_and_exclusive(self):
        cfg = "\n".join(["CONFIG_DMIS31_USB_CLOCK=y", "CONFIG_DMIS31_USB_CLOCK_OFFSET=0x2000",
                         "CONFIG_DMIS31_LINK_CHECK=y", "CONFIG_DMIS31_DHCP_RETRY=y",
                         "CONFIG_DMIS31_RX_SNAPSHOT=y"])
        check_extra(cfg, "robot-turns")
        for extra in ("CONFIG_DMIS31_USB_TRACE=y", 'CONFIG_DMIS31_RX_PEER="020000000002"'):
            with self.assertRaises(ValueError):
                check_extra(cfg+"\n"+extra, "robot-turns")
        sector = bytearray(bytes(16) + b"\xff"*4080)
        self.assertEqual(sector_snapshots(sector), [])
        msg = b"S31\x01" + struct.pack("!21I", 13, 10, 1, *range(18))
        block = msg + struct.pack("!I", zlib.crc32(msg))
        sector[256:348] = block
        self.assertEqual(sector_snapshots(sector)[0]["crc"], 13)
        for idx in (0, 16, 256, 345, 347, 348, 4095):
            bad = bytearray(sector)
            bad[idx] ^= 1
            with self.assertRaises(ValueError):
                sector_snapshots(bad)
        sector[768:860] = block
        with self.assertRaises(ValueError):
            sector_snapshots(sector)

    def test_one_boot_private_receiver(self):
        run_c("""
        #define CONFIG_DMIS31_RX_SECONDS 300
        #define CONFIG_DMIS31_RX_PERIOD_MS 4000
        #include "rx_trace.h"
        #include <assert.h>
        int main(void) {
            uint8_t self[6]={2,0,0,0,0,2}, addr[6]={0};
            assert(!rx_peer_valid(addr,self));
            addr[0]=1;
            assert(!rx_peer_valid(addr,self));
            addr[0]=2;
            assert(rx_peer_valid(addr,self));
            assert(!rx_peer_valid(self,self));
            assert(!rx_trace_due(0,0,false,true));
            assert(!rx_trace_due(0,0,true,false));
            assert(rx_trace_due(0,0,true,true));
            assert(!rx_trace_due(3999,4000,true,true));
            assert(rx_trace_due(4000,4000,true,true));
            assert(!rx_trace_due(300000,300000,true,true));
        }
        """)
        request = "\n".join(["CONFIG_DMIS31_USB_CLOCK=y","CONFIG_DMIS31_USB_CLOCK_OFFSET=0x2000",
                             "CONFIG_DMIS31_LINK_CHECK=y","CONFIG_DMIS31_DHCP_RETRY=y"])
        for invalid in ("010000000001", "ffffffffffff", "000000000000", "abcdef", "hello"):
            with self.assertRaises(ValueError):
                check_extra(request + f'\nCONFIG_DMIS31_RX_PEER="{invalid}"', "robot-turns")
        receiver = 'CONFIG_DMIS31_RX_PEER="020000000002"'
        with self.assertRaises(ValueError):
            check_extra(receiver, "robot-turns")
        with self.assertRaises(ValueError):
            check_extra(request + "\n" + receiver, "board-diagnostics")
        check_extra(request + "\n" + receiver, "robot-turns")

    def test_decoder_requires_exact_s31_peer_and_envelope(self):
        def block(tag, data):
            data += bytes(-len(data) % 4)
            size = len(data) + 12
            return struct.pack("<II", tag, size) + data + struct.pack("<I", size)
        head = block(0x0a0d0d0a, struct.pack("<IHHq", 0x1a2b3c4d, 1, 0, -1))
        head += block(1, struct.pack("<HHI", 1, 0, 128))
        src, dst = bytes.fromhex("020000000001"), bytes.fromhex("020000000002")
        frame = dst + src + b"\x88\xb5S31\x01" + struct.pack("!21I", 29, 10, 1, *range(18))
        def read(data):
            hdr = struct.pack("<5I", 0, 0, 0, len(data), len(data))
            return list(snapshots(head + block(6, hdr + data), src, dst))
        self.assertEqual(read(frame)[0]["bad_reply"], 17)
        for bad in (frame[:-1], frame + b"x", frame[6:12]+frame[0:6]+frame[12:],
                    frame.replace(b"S31", b"XXX"), frame[:18] + struct.pack("!I",300)+frame[22:]):
            self.assertEqual(read(bad), [])
        with self.assertRaises(ValueError):
            list(snapshots(head[:-1], src, dst))

    def test_header_bounds_and_destination(self):
        run_c("""
        #include "lease_probe.h"
        #include <assert.h>
        int main(void) {
            uint8_t client[6] = {2,1,2,3,4,5};
            uint8_t p[80] = {[12]=8, [14]=0x45, [23]=17, [35]=67, [37]=68,
                             [42]=2, [43]=1, [44]=6};
            memcpy(p+70, client, 6);
            for (size_t i=0; i<76; i++) assert(!lease_reply_header(p, i, client, 6));
            assert(lease_reply_header(p, 76, client, 6));
            assert(!lease_reply_header(p, 76, client, 5));
            int bad[] = {12,13,21,23,34,35,36,37,42,43,44,70,75};
            for (unsigned i=0; i<sizeof bad/sizeof bad[0]; i++) {
                p[bad[i]] ^= 1;
                assert(!lease_reply_header(p, 76, client, 6));
                p[bad[i]] ^= 1;
            }
            p[14]=0x46;
            memmove(p+38, p+34, 42);
            assert(!lease_reply_header(p, 79, client, 6));
            assert(lease_reply_header(p, 80, client, 6));
            p[14]=0x4f;
            assert(!lease_reply_header(p, 80, client, 6));
        }
        """)

    def test_actual_acquisition_padding_and_long_retry(self):
        src = (ROOT.parent / "zephyr/subsys/net/lib/dhcpv4/dhcpv4.c").read_text()
        def function(name):
            start = src.index(name)
            return src[start:src.index("\n}", start)+2]
        run_c("""
        #include <assert.h>
        #include <stdint.h>
        #include <stddef.h>
        #include <stdbool.h>
        #define CONFIG_DMIS31_DHCP_RETRY 1
        #define MIN(a,b) ((a)<(b)?(a):(b))
        #define DHCPV4_INITIAL_RETRY_TIMEOUT 4
        #define sys_rand8_get() 1
        #define dhcpv4_set_timeout(a,b) ((void)0)
        enum { NET_DHCPV4_MSG_TYPE_DISCOVER=1, NET_DHCPV4_MSG_TYPE_REQUEST=3,
               NET_DHCPV4_REQUESTING=4 };
        struct net_if_dhcpv4 { uint8_t attempts; int state; };
        """ + function("static size_t dmis31_bootp_padding") + "\n" +
              function("static uint32_t dhcpv4_update_message_timeout") + """
        int main(void) {
            struct net_if_dhcpv4 d = {0};
            assert(!dmis31_bootp_padding(1,&d,false,249));
            for (int n=0; n<600; n++) {
                assert(dhcpv4_update_message_timeout(&d)==(4U<<MIN(n,4)));
                assert(dmis31_bootp_padding(1,&d,false,249)==51);
            }
            assert(d.attempts==255);
            assert(!dmis31_bootp_padding(3,&d,false,261));
            d.state=4;
            assert(dmis31_bootp_padding(3,&d,false,261)==39);
            assert(!dmis31_bootp_padding(3,&d,true,261));
            assert(!dmis31_bootp_padding(3,&d,false,320));
            assert(!dmis31_bootp_padding(4,&d,false,249));
        }
        """)

    def test_refresh_requires_continuous_unanswered_discovery_and_traffic(self):
        for delay in (15000, 30000, 90000):
            run_c(f"#define CONFIG_DMIS31_DISCOVERY_REFRESH_MS {delay}\n" + """
            #define CONFIG_DMIS31_DISCOVERY_REFRESH 1
            #define CONFIG_DMIS31_LAN_LOSSES 2
            #define CONFIG_DMIS31_LAN_RECOVERY_MS 20000
            #include "lan_startup.h"
            #include <assert.h>
            int main(void) {
                struct discovery_window w = {0};
                int64_t d = CONFIG_DMIS31_DISCOVERY_REFRESH_MS;
                assert(!discovery_due(&w, 0, true, 0, 1));
                assert(!discovery_due(&w, d, true, 1, 2));
                assert(!discovery_due(&w, 2*d - 1, true, 2, 3));
                assert(!discovery_due(&w, 2*d, false, 2, 3));
                assert(!discovery_due(&w, 3*d, true, 3, 4));
                struct discovery_window no_tx = w;
                assert(!discovery_due(&w, 4*d, true, 4, 4));
                assert(!discovery_due(&no_tx, 5*d, true, 3, 6));
                struct discovery_window answered = w;
                assert(!discovery_due(&answered, 6*d, false, 5, 7));
                assert(!discovery_due(&answered, 7*d, false, 6, 8));
                assert(discovery_due(&w, 6*d, true, 5, 7));
                w.spent = true;
                assert(!discovery_due(&w, 7*d, false, 5, 7));
                assert(!discovery_due(&w, 9*d, true, 6, 8));
            }
            """)

    def test_slow_lease_does_not_change_an_established_carrier(self):
        run_c("""
        #define CONFIG_DMIS31_LAN_LOSSES 2
        #define CONFIG_DMIS31_LAN_RECOVERY_MS 20000
        #include "lan_startup.h"
        #include <assert.h>
        int main(void) {
            struct lan_startup s = {0};
            assert(lan_sample(&s,0,100,true)==LAN_KEEP);
            assert(lan_sample(&s,4000,0,true)==LAN_KEEP);
            assert(lan_sample(&s,8000,100,true)==LAN_KEEP);
            assert(lan_sample(&s,17000,0,true)==LAN_TRY_10);
            for (int now = 32000; now < 300000; now += 15000)
                assert(lan_sample(&s,now,10,true)==LAN_KEEP);
            assert(s.drops==2 && s.last==LAN_TRY_10);
            assert(lan_sample(&s,310000,0,true)==LAN_RESTORE);
        }
        """)
        for retired in ("DUPLEX_MS", "DUPLEX_ATTEMPTS", "RESTORE_MS"):
            with self.assertRaises(ValueError):
                check_extra("CONFIG_DMIS31_LAN_" + retired + "=30000", "robot-turns")

    def test_non_default_session_values_must_reach_kconfig(self):
        cfg = "\n".join(["CONFIG_DMIS31_HANDSHAKE_MS=4250",
                         "CONFIG_DMIS31_FIRST_RETRY_MS=300",
                         "CONFIG_DMIS31_MAX_RETRY_MS=5000",
                         "CONFIG_DMIS31_VOICE_RETRIES=0",
                         "CONFIG_DMIS31_LISTEN_TONE_HZ=780"])
        selected = check_extra(cfg, "robot-turns")
        resolved = "CONFIG_DMIS31_LAB_PROFILE_OFFSET=0\n" + cfg
        check_resolved(resolved, selected)
        with self.assertRaises(ValueError):
            check_resolved(resolved.replace("4250", "6000"), selected)
        with self.assertRaises(ValueError):
            check_extra(cfg.replace("4250", "0"), "robot-turns")

    def test_counter_policy_is_private_and_may_only_shorten_limits(self):
        cfg = "\n".join(["CONFIG_DMIS31_USB_CLOCK=y", "CONFIG_DMIS31_USB_CLOCK_OFFSET=0x3000",
                        'CONFIG_DMIS31_LAB_IPV4="10.22.0.8"',
                        "CONFIG_DMIS31_LAB_COUNTERS_UNTIL=1800000000"])
        for key, valid, invalid in (("PORT", 32001, 65536), ("UPTIME_S", 30, 601),
                                    ("WINDOW_S", 90, 1201)):
            prefix = f"CONFIG_DMIS31_COUNTER_{key}="
            check_extra(cfg + "\n" + prefix + str(valid), "robot-turns")
            for request in (prefix + str(valid), cfg + "\n" + prefix + str(invalid)):
                with self.assertRaises(ValueError):
                    check_extra(request, "robot-turns")

    def test_usb_trace_cannot_enable_a_shell_or_wake(self):
        request = "\n".join(["CONFIG_DMIS31_USB_CLOCK=y","CONFIG_DMIS31_USB_CLOCK_OFFSET=0x2000",
                             "CONFIG_DMIS31_LINK_CHECK=y","CONFIG_DMIS31_DHCP_RETRY=y",
                             "CONFIG_DMIS31_USB_TRACE=y"])
        with self.assertRaises(ValueError):
            check_extra("CONFIG_DMIS31_USB_TRACE=y", "robot-turns")
        chosen = check_extra(request, "robot-turns")
        resolved = request + "\nCONFIG_DMIS31_LAB_PROFILE_OFFSET=0x0\n" + "\n".join(
            "CONFIG_" + name + "=y" for name in ("NET_DHCPV4_ACCEPT_UNICAST",
            "NET_STATISTICS_PER_INTERFACE", "NET_STATISTICS_UDP", "NET_UDP_CHECKSUM",
            "CDC_ACM_SERIAL_INITIALIZE_AT_BOOT", "UART_LINE_CTRL", "USBD_CDC_ACM_CLASS"))
        check_resolved(resolved, chosen)
        for disallowed in ("SHELL", "UART_MCUMGR", "BOOTLOADER_MCUBOOT", "DMIS31_LOCAL_WAKE_IDLE"):
            with self.assertRaises(ValueError):
                check_resolved(resolved + "\nCONFIG_" + disallowed + "=y", chosen)

    def test_pre_stack_ethernet_header_classification(self):
        run_c("""
        #include "rx_observation.h"
        #include <assert.h>
        int main(void) {
            uint8_t client[] = {2,1,2,3,4,5};
            uint8_t p[84] = {[12]=8, [14]=0x45, [23]=17, [35]=67, [37]=68,
                             [42]=2, [43]=1, [44]=6};
            memset(p, 0xff, 6);
            memcpy(p+70, client, 6);
            struct rx_observation a = rx_classify(p, 76, client, sizeof client);
            assert(a.broadcast && !a.multicast && a.ipv4 && !a.tagged && !a.tagged_reply);
            for (int tag=0; tag<2; tag++) {
                memmove(p+16,p+12,64+4*tag);
                p[12]=tag?0x88:0x81;
                p[13]=tag?0xa8:0;
                size_t n = 80 + 4*tag;
                for (size_t i=0;i<n;i++)
                    assert(!rx_classify(p,i,client,sizeof client).tagged_reply);
                a=rx_classify(p,n,client,sizeof client);
                assert(a.tagged && a.tagged_reply && a.ipv4);
                client[1]++;
                assert(!rx_classify(p,n,client,sizeof client).tagged_reply);
                client[1]--;
            }
            p[0]=1; p[12]=8; p[13]=6;
            a=rx_classify(p,14,client,sizeof client);
            assert(a.multicast && !a.broadcast && !a.tagged && a.arp && !a.ipv4);
            return 0;
        }
        """)
