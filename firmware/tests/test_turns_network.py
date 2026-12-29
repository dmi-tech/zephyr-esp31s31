"""Private addresses and microphone policy are checked without access to a board."""

import re
import struct
import subprocess
import tempfile
import unittest
import zlib
from pathlib import Path

from scripts.diagnostic_config import check_extra, check_resolved
from scripts.dmis31_clock import check_reservation, utc_block

ROOT = Path(__file__).resolve().parents[1]
PROFILE = "robot-turns"
OFFSET = "CONFIG_DMIS31_LAB_PROFILE_OFFSET=0x2000"
ADDRESS = 'CONFIG_DMIS31_LAB_IPV4="10.42.0.17"'
IDLE = "CONFIG_DMIS31_VOICE_IDLE_SECONDS=45"
ACD = "CONFIG_NET_IPV4_ACD=y"


class TurnsNetwork(unittest.TestCase):
    def test_internet_capture_covers_write_stall(self):
        app = ROOT / "apps/device_runtime"
        profile = (app / "profiles/robot-dialogue-ota/profile.conf").read_text()
        policy = (app / "config/Kconfig.policy").read_text()
        frame = (app / "include/face/lcd/interaction.g.h").read_text()
        def value(name):
            setting = re.search(rf"^CONFIG_{name}=(\d+)$", profile, re.M)
            if setting:
                return int(setting[1])
            stanza = policy.split(f"config {name}\n", 1)[1].split("\n\n", 1)[0]
            return int(re.search(r"default (\d+)", stanza)[1])
        period = int(re.search(r"#define IX_FRAME_MS (\d+)", frame)[1])
        capacity = period * value("DMIS31_INPUT_FRAMES")
        self.assertGreaterEqual(capacity, value("DMIS31_SEND_MS") + period * value("DMIS31_UPLINK_FRAMES"))
        self.assertGreater(value("DMIS31_SEND_MS"), 1001)
        for size in (64, 128):
            check_extra(OFFSET + f"\nCONFIG_DMIS31_INPUT_FRAMES={size}", PROFILE)

    def test_dns_socket_binding_requires_interface_names(self):
        resolved = OFFSET + "\nCONFIG_NET_DHCPV4_DNS_SERVER_VIA_INTERFACE=y"
        with self.assertRaisesRegex(ValueError, "interface names"):
            check_resolved(resolved, check_extra(OFFSET, PROFILE))
        check_resolved(resolved + "\nCONFIG_NET_INTERFACE_NAME=y", check_extra(OFFSET, PROFILE))

    def test_policy_is_effective_and_ordered(self):
        for label, lesson, extended in (("Unit-A", 1800, 4400), ("Desk_2", 5400, 6700)):
            profile = "\n".join((OFFSET, f'CONFIG_DMIS31_STATUS_LABEL="{label}"',
                                 f"CONFIG_DMIS31_LESSON_HOLD_MS={lesson}",
                                 f"CONFIG_DMIS31_EXTENDED_HOLD_MS={extended}"))
            requested = check_extra(profile, PROFILE)
            check_resolved(profile, requested)
            with self.assertRaises(ValueError):
                check_resolved(profile.replace(label, "old"), requested)
        for invalid in ('STATUS_LABEL="bad%s"', 'STATUS_LABEL="longer_than_limit"',
                        'STATUS_LABEL=""', 'OFFLINE_IDLE=0', 'OFFLINE_IDLE=65',
                        'LESSON_HOLD_MS=5000', 'FIRST_RETRY_MS=9000',
                        'TRIAL_TIMEOUT_MS=40000', 'INPUT_FRAMES=129', 'MIC_SETTLE_BLOCKS=0',
                        'MIC_START_RETRIES=4', 'MIC_RETRY_MS=251', 'MIC_FILTER_DB=21',
                        'I2S_RX_MS=1', 'I2S_TX_MS=0'):
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                check_extra(OFFSET + "\nCONFIG_DMIS31_" + invalid, PROFILE)

    def test_dhcp_fallback_needs_private_link_check_and_checksum_validation(self):
        retry = "CONFIG_DMIS31_DHCP_RETRY=y"
        clock = "CONFIG_DMIS31_USB_CLOCK=y\nCONFIG_DMIS31_USB_CLOCK_OFFSET=0x3000"
        link = "CONFIG_DMIS31_LINK_CHECK=y"
        config = "\n".join((OFFSET, clock, link, retry))
        required = ("CONFIG_NET_STATISTICS_PER_INTERFACE=y", "CONFIG_NET_STATISTICS_UDP=y",
                    "CONFIG_NET_DHCPV4_ACCEPT_UNICAST=y", "CONFIG_NET_UDP_CHECKSUM=y")
        resolved = "\n".join((config, *required))
        requested = check_extra(config, PROFILE)
        check_resolved(resolved, requested)
        for bad in (retry, clock + "\n" + retry, config + "\n" + ADDRESS):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                check_extra(bad, PROFILE)
        for remove in (retry, *required):
            with self.subTest(remove=remove), self.assertRaises(ValueError):
                check_resolved(resolved.replace(remove, ""), requested)
        with self.assertRaises(ValueError):
            check_resolved(resolved + "\nCONFIG_NET_UDP_MISSING_CHECKSUM=y", requested)
        with self.assertRaises(ValueError):
            check_resolved(resolved, check_extra(config.replace("\n" + retry, ""), PROFILE))

    def test_dhcp_broadcast_bit_only_during_acquisition(self):
        # Exercise the actual flag encoding from the pinned, patched Zephyr.
        text = (ROOT.parent / "zephyr/subsys/net/lib/dhcpv4/dhcpv4.c").read_text()
        start = text.index("msg->flags = IS_ENABLED(CONFIG_NET_DHCPV4_ACCEPT_UNICAST)")
        fragment = text[start:text.index("if (ciaddr) {", start)]
        source = """
        #include <assert.h>
        #include <arpa/inet.h>
        #define IS_ENABLED(x) 1
        #define net_htons htons
        #define DHCPV4_MSG_UNICAST 0
        #define DHCPV4_MSG_BROADCAST 0x8000
        enum { NET_DHCPV4_MSG_TYPE_DISCOVER=1, NET_DHCPV4_MSG_TYPE_REQUEST=3,
               NET_DHCPV4_REQUESTING=4 };
        static int flags(int type, unsigned attempts, int state, int ciaddr) {
            struct { struct { struct {unsigned attempts; int state;} dhcpv4; } config; }
                data = {{{attempts, state}}}, *iface = &data;
            struct {uint16_t flags;} out, *msg = &out;
            (void)iface;
        """ + fragment + """
            return ntohs(msg->flags);
        }
        int main(void) {
            assert(flags(1, 0, 3, 0) == 0);
            assert(flags(1, 1, 3, 0) == EXPECT);
            assert(flags(1, 2, 3, 0) == 0);
            assert(flags(1, 3, 3, 0) == EXPECT);
            assert(flags(3, 1, 4, 0) == EXPECT);
            assert(flags(3, 2, 4, 0) == 0);
            assert(flags(3, 3, 4, 0) == EXPECT);
            assert(flags(3, 2, 5, 1) == 0);
            assert(flags(3, 2, 6, 1) == 0);
            assert(flags(3, 1, 2, 0) == 0);
            assert(flags(4, 1, 4, 0) == 0);
        }
        """
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "flags"
            for options in (["-DEXPECT=0"], ["-DCONFIG_DMIS31_DHCP_RETRY=1", "-DEXPECT=0x8000"]):
                subprocess.run(["cc", "-std=c11", "-Wall", "-Werror", *options,
                                "-x", "c", "-", "-o", str(exe)], input=source,
                               text=True, check=True)
                subprocess.run([exe], check=True)

    def test_recovery_requires_opt_in_and_dhcp(self):
        clock = "CONFIG_DMIS31_USB_CLOCK=y\nCONFIG_DMIS31_USB_CLOCK_OFFSET=0x3000"
        link = "CONFIG_DMIS31_LINK_CHECK=y"
        retry = "CONFIG_DMIS31_LINK_RETRY_10M=y"
        full = "\n".join((OFFSET, clock, link, retry))
        check_resolved(full, check_extra(full, PROFILE))
        for bad in (retry, clock + "\n" + retry, full + "\n" + ADDRESS):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                check_extra(bad, PROFILE)
        with self.assertRaises(ValueError):
            check_resolved(full, check_extra(full.replace("\n" + retry, ""), PROFILE))

    def test_no_unwanted_speed_change_during_startup(self):
        source = """
        #define CONFIG_DMIS31_LAN_LOSSES 2
        #define CONFIG_DMIS31_LAN_RECOVERY_MS 20000
        #include "lan_startup.h"
        #include <assert.h>
        int main(void) {
            struct lan_startup state = {0};
            for (int i = 0; i < 90; i++)
                assert(lan_sample(&state, i * 500, 0, true) == LAN_KEEP);
            assert(lan_sample(&state, 46000, 100, true) == LAN_KEEP);
            assert(lan_sample(&state, 90000, 100, true) == LAN_KEEP);
            assert(lan_sample(&state, 91000, 0, true) == LAN_KEEP);
            assert(lan_sample(&state, 92000, 100, true) == LAN_KEEP);
            struct lan_startup disabled = state;
            assert(lan_sample(&disabled, 93000, 0, false) == LAN_KEEP);
            assert(lan_sample(&state, 93000, 0, true) == LAN_TRY_10);
            assert(state.drops == 2);
            assert(lan_sample(&state, 94000, 0, true) == LAN_KEEP);
            struct lan_startup recovered = state;
            assert(lan_sample(&recovered, 114000, 10, true) == LAN_KEEP);
            assert(lan_sample(&state, 114000, 0, true) == LAN_RESTORE);
            assert(lan_sample(&state, 115000, 100, true) == LAN_KEEP);
            assert(lan_sample(&state, 116000, 0, true) == LAN_KEEP);
        }
        """
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "startup"
            subprocess.run(
                ["cc", "-std=c11", "-Wall", "-Werror", "-I",
                 str(ROOT / "apps/device_runtime/include/network"),
                 "-x", "c", "-", "-o", str(exe)],
                input=source, check=True, text=True,
            )
            subprocess.run([exe], check=True)

    def test_clock_scratch_must_be_reserved_and_erased(self):
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp)
            settings = (
                "CONFIG_DMIS31_USB_CLOCK=y\nCONFIG_DMIS31_TURN_AUDIO=y\n"
                "CONFIG_SOC_ESP32S31_HPCORE=y\nCONFIG_DMIS31_LAB_PROFILE_OFFSET=0x0\n"
                "CONFIG_DMIS31_USB_CLOCK_OFFSET=0x1000\n"
            )
            header = build / "include/generated/zephyr/devicetree_generated.h"
            header.parent.mkdir(parents=True)
            header.write_text(
                "#define DT_N_NODELABEL_storage_partition PART\n"
                "#define PART_REG_IDX_0_VAL_ADDRESS 4096\n"
                "#define PART_REG_IDX_0_VAL_SIZE 8192\n"
            )
            config = build / ".config"
            config.write_text(settings)
            record = b"S31P"
            image = bytes(4096) + record.ljust(4096, b"\xff") + b"\xff" * 4096
            self.assertEqual(check_reservation(build, record, image), 8192)
            for damaged in (image[:-1], image[:-1] + b"\x00", bytes(len(image))):
                with self.assertRaises(ValueError):
                    check_reservation(build, record, damaged)
            for offset in ("0x0", "0x1001", "0x2000", "-0x1000"):
                config.write_text(settings.replace("0x1000", offset))
                with self.assertRaises(ValueError):
                    check_reservation(build, record, image)
            config.write_text(settings + "CONFIG_BOOTLOADER_MCUBOOT=y\n")
            with self.assertRaises(ValueError):
                check_reservation(build, record, image)

    def test_usb_clock_explicit_direct_boot_only(self):
        clock = "CONFIG_DMIS31_USB_CLOCK=y\nCONFIG_DMIS31_USB_CLOCK_OFFSET=0x3000"
        counters = "CONFIG_DMIS31_LAB_COUNTERS_UNTIL=1800000000"
        settings = f"{clock}\n{counters}\n{ADDRESS}\n{OFFSET}"
        check_resolved(settings + "\n" + ACD, check_extra(settings, PROFILE))
        with self.assertRaises(ValueError):
            check_resolved(
                settings + "\n" + ACD, check_extra(OFFSET + "\n" + ADDRESS, PROFILE)
            )
        for config in (
            counters,
            clock + "\n" + counters,
            counters + "\n" + ADDRESS,
            clock[:-1] + "1",
            settings.replace("0x3000", "0x2000"),
            clock.splitlines()[0],
            clock.splitlines()[1],
            settings.replace(counters, counters + "0"),
        ):
            with self.subTest(config=config), self.assertRaises(ValueError):
                check_extra(config, PROFILE)
        for profile in ("board-diagnostics", "robot-companion", "robot-turns-ota"):
            with self.assertRaises(ValueError):
                check_extra(clock, profile)

    def test_link_check_is_an_explicit_choice_and_never_a_beacon(self):
        flag = "CONFIG_DMIS31_LINK_CHECK=y"
        clock = "CONFIG_DMIS31_USB_CLOCK=y\nCONFIG_DMIS31_USB_CLOCK_OFFSET=0x3000"
        full = clock + "\n" + flag
        for suffix in ('CONFIG_DMIS31_LAB_IPV4=""', ADDRESS):
            cfg = full + "\n" + suffix
            check_resolved(cfg + "\n" + ACD + "\n" + OFFSET,
                           check_extra(cfg + "\n" + OFFSET, PROFILE))
        for bad in (flag, full.replace("CHECK=y", "CHECK=n"),
                    full + "\n" + ADDRESS + "\nCONFIG_DMIS31_LAB_COUNTERS_UNTIL=1800000000"):
            with self.assertRaises(ValueError):
                check_extra(bad, PROFILE)
        with self.assertRaises(ValueError):
            check_extra(full)
        with self.assertRaises(ValueError):
            check_resolved(full + "\n" + OFFSET, check_extra(clock + "\n" + OFFSET, PROFILE))

    def test_clock_handoff_to_firmware_once(self):
        profile = b"S31P-test"
        tag = zlib.crc32(profile)
        record = profile + struct.pack(">I", tag)
        epoch = 1800000000
        with self.assertRaises(ValueError):
            utc_block(record[:-1], epoch)
        with self.assertRaises(ValueError):
            utc_block(record, 0)
        block = utc_block(record, epoch)
        self.assertEqual(len(block), 16)
        source = r"""
            #include "usb_clock.h"
            #include <assert.h>
            #include <stdio.h>
            #include <zlib.h>
            static uint32_t crc(const uint8_t *data, size_t n) {
                return crc32(0, data, n);
            }
            int main(void) {
                struct usb_clock_record slot, original;
                assert(fread(&original, sizeof(original), 1, stdin) == 1);
                slot = original;
                assert(!usb_clock_take(&slot, original.profile ^ 1, crc));
                assert(!usb_clock_take(&slot, original.profile, crc));
                slot = original;
                slot.utc++;
                assert(!usb_clock_take(&slot, original.profile, crc));
                slot = original;
                assert(usb_clock_take(&slot, original.profile, crc) == 1800000000);
                assert(!usb_clock_take(&slot, original.profile, crc));
                assert(!(slot.magic | slot.utc | slot.profile | slot.checksum));
                return 0;
            }
        """
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "usb-clock"
            subprocess.run(
                [
                    "cc",
                    "-std=c11",
                    "-Wall",
                    "-Werror",
                    "-I",
                    ROOT / "apps/device_runtime/include/network",
                    "-x",
                    "c",
                    "-",
                    "-lz",
                    "-o",
                    binary,
                ],
                input=source.encode(),
                check=True,
                cwd=tmp,
            )
            subprocess.run([binary], input=block, check=True, cwd=tmp)

    def test_requested_lan_is_effective(self):
        requested = f"{OFFSET}\n{ADDRESS}\n{IDLE}"
        expected = check_extra(requested, PROFILE)
        check_resolved(requested + "\n" + ACD, expected)
        for wrong in (
            requested,
            requested.replace(".17", ".18") + "\n" + ACD,
            requested.replace("45", "15") + "\n" + ACD,
            requested.replace("0x2000", "0x0") + "\n" + ACD,
        ):
            with self.subTest(wrong=wrong), self.assertRaises(ValueError):
                check_resolved(wrong, expected)

    def test_default_build_cannot_retain_private_settings(self):
        plain = "CONFIG_DMIS31_LAB_PROFILE_OFFSET=0"
        check_resolved(plain, {})
        check_resolved(plain, check_extra('CONFIG_DMIS31_LAB_IPV4=""', PROFILE))
        for config in (OFFSET, plain + "\n" + ADDRESS + "\n" + ACD):
            with self.subTest(config=config), self.assertRaises(ValueError):
                check_resolved(config, {})

    def test_invalid_and_unrelated_options(self):
        for invalid in (
            "",
            OFFSET + "\n" + OFFSET,
            OFFSET.replace("0x2000", "0x2001"),
            ADDRESS.replace(".17", ".255"),
            ADDRESS.replace(".17", ".0"),
            ADDRESS.replace("10.42", "203.0"),
            ADDRESS.replace("10.42", "127.0"),
            IDLE.replace("45", "0"),
            IDLE.replace("45", "901"),
            "CONFIG_DMIS31_LOCAL_WAKE_IDLE=y",
            "CONFIG_SHELL=y",
            "CONFIG_BOOTLOADER_MCUBOOT=y",
            ACD,
        ):
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                check_extra(invalid, PROFILE)

    def test_profile_boundaries(self):
        for profile in ("board-diagnostics", "robot-turns-ota", "robot-companion"):
            with self.subTest(profile=profile), self.assertRaises(ValueError):
                check_extra(IDLE, profile)
        check_extra(OFFSET + "\n" + ADDRESS, "board-diagnostics")
        for seconds in (1, 900):
            check_extra(IDLE.replace("45", str(seconds)), PROFILE)
        self.assertIn(
            ACD,
            (ROOT / "apps/device_runtime/profiles/robot-turns/lan.conf")
            .read_text()
            .splitlines(),
        )
