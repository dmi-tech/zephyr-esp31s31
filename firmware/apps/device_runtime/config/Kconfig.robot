mainmenu "DMIS31 board integration"
# Keep the polling period when a companion panel actually has touch.
config INPUT_FT5336_PERIOD_MS
    default 25 if INPUT_FT5336 && !INPUT_FT5336_INTERRUPT

source "Kconfig.zephyr"

rsource "Kconfig.policy"
rsource "Kconfig.update"
rsource "../locales/Kconfig"

menu "DMIS31 voice session"

config DMIS31_LAB_PROFILE_OFFSET
    hex "Direct-boot Ethernet pairing offset within storage"
    depends on NETWORKING && ETH_ESP32 && !BOOTLOADER_MCUBOOT
    default 0
    help
      For a backed-up board with legacy data at the start of storage,
      select an independently verified empty 4 KiB sector. Provision the
      record separately at the same offset. Normal builds use offset zero.

config DMIS31_LAB_IPV4
    string "Direct-boot Ethernet address on a private /24 LAN"
    depends on ETH_ESP32 && NET_IPV4_ACD && !BOOTLOADER_MCUBOOT && !WIFI
    default ""
    help
      Leave empty for DHCP. Use a reserved private IPv4 address for a
      same-subnet station when DHCP is unavailable. Conflict detection
      must complete before a voice session can start. No default route.

config DMIS31_TURN_AUDIO
    bool "Alternate ES8311 capture and playback"
    depends on (!BOOTLOADER_MCUBOOT || DMIS31_AUTO_UPDATE) && ((NETWORKING && AUDIO_CODEC && I2S) || ARCH_POSIX)
    help
      Use the standalone RX and TX streams with a button-initiated session.
      Voice interruption during playback requires the duplex profile.

config DMIS31_LOCAL_WAKE_IDLE
    bool "Listen locally for the wake phrase while idle"
    depends on NETWORKING && !BOOTLOADER_MCUBOOT
    help
      Start the local keyword listener at boot. Only a button, a short
      tap or a recognized wake phrase opens a network conversation.
      Hold the talk button for 1.5 to 3 seconds to mute or re-arm.

config DMIS31_WAKE_ASSET
    string "Local wake model asset stem"
    depends on DMIS31_LOCAL_WAKE_IDLE
    default "may_vi"
    help
      Name of a bundled model in src/audio/edge. Select a model that
      matches the voice and the configured offline prompts.

config DMIS31_ETHERNET_PROBE
    bool "Direct boot Ethernet test through authenticated TLS only"
    depends on ETH_ESP32 && NET_IPV4_ACD && !BOOTLOADER_MCUBOOT && !WIFI
    depends on !DISPLAY && !I2S && !WEBSOCKET_CLIENT && !SHELL
    help
      Disarmed unless a private build selects the clock slot, link check
      and offline snapshots. No application request, identity or audio.

config DMIS31_USB_CLOCK
    bool "One-shot UTC handoff from the local flasher"
    depends on (DMIS31_TURN_AUDIO || DMIS31_ETHERNET_PROBE) && ETH_ESP32 && NET_IPV4_ACD && RTC_PCF8563
    depends on !BOOTLOADER_MCUBOOT && !WIFI && FLASH_MAP
    help
      Direct boot only. Use a separate erased scratch sector for one
      profile-bound UTC record. Never overwrite a valid RTC.

config DMIS31_USB_CLOCK_OFFSET
    hex "UTC scratch sector offset within storage"
    depends on DMIS31_USB_CLOCK
    default 0
    help
      Select a verified empty, dedicated sector outside the pairing
      record. An unset or overlapping offset is a build error.

config DMIS31_LINK_CHECK
    bool "Verify the provisioned TLS host once and display connection errors"
    depends on (DMIS31_USB_CLOCK || DMIS31_AUTO_UPDATE) && !DMIS31_LOCAL_WAKE_IDLE
    help
      Ethernet turn mode or isolated probe. Do one TLS-only readiness
      check on the session thread. No access token, HTTP or audio is
      sent by this readiness probe. Show only a stage
      and a numeric error on the local LCD.

config DMIS31_LINK_RETRY_10M
    bool "Try 10BASE-T advertisement after repeated 100BASE-T losses before DHCP"
    depends on DMIS31_LINK_CHECK && NET_DHCPV4 && PHY_GENERIC_MII
    help
      Only on this board while waiting for the initial lease. Keep
      auto-negotiation on. Restore both speeds if the partner cannot
      establish a 10BASE-T link. No change to flash or the LAN peer.

config DMIS31_DHCP_RETRY
    bool "Retry DHCPv4 acquisition across reply modes and link changes"
    depends on DMIS31_LINK_CHECK && NET_DHCPV4 && NET_UDP_CHECKSUM
    select NET_STATISTICS
    select NET_STATISTICS_PER_INTERFACE
    select NET_STATISTICS_UDP
    help
      Alternate requested unicast and broadcast delivery during acquisition.
      Start a new exchange after losing carrier. Show DHCP progress
      and interface counters on the local display while waiting for IP.

config DMIS31_RMII_RECOVERY
    bool "Recover a CRC-only RTL8201F receiver before the first lease"
    depends on DMIS31_DHCP_RETRY && DMIS31_LINK_RETRY_10M && ETH_ESP32
    depends on SOC_SERIES_ESP32S31 && !DMIS31_ETHERNET_PROBE && !DMIS31_RX_TRACE
    help
      Preserve speed, duplex, TX and clock direction.
      Test volatile RMII receive offsets only on a confirmed CRC burst.
      Stop at a clean window, timeout, or the first preferred address.

config DMIS31_RX_SW_CHECKSUM
    bool "Check receive IP and transport checksums in Zephyr only"
    depends on ETH_ESP32 && DMIS31_DHCP_RETRY && NET_TCP_CHECKSUM && NET_UDP_CHECKSUM
    depends on !NET_UDP_MISSING_CHECKSUM && !NET_CHECKSUM_OFFLOAD
    help
      Diagnostic A/B setting. The native IP stack must validate the
      received IPv4, UDP and TCP checksums. Do not accept missing UDP
      checksums or change the Ethernet frame error policy.

config DMIS31_USB_TRACE
    bool "Send local connection and voice counters on a dedicated USB OTG port"
    depends on DMIS31_DHCP_RETRY && CDC_ACM_SERIAL_INITIALIZE_AT_BOOT && UART_LINE_CTRL
    depends on !SHELL && !BOOTLOADER_MCUBOOT
    help
      Optional direct-boot diagnostics with no command handler. Never send
      network addresses, device identifiers, speech, captions or credentials.

config DMIS31_RX_PEER
    string "Local unicast receiver for one boot of Ethernet diagnostics"
    depends on DMIS31_DHCP_RETRY && ETH_ESP32 && NET_STATISTICS_IPV4
    depends on !SHELL && !BOOTLOADER_MCUBOOT && !DMIS31_LOCAL_WAKE_IDLE
    default ""
    help
      Twelve hexadecimal digits for a supervised measurement on the
      same Ethernet switch. Leave empty for normal builds. A consumed
      USB clock record permits at most five minutes before first IP.

config DMIS31_RX_SNAPSHOT
    bool "Capture one boot of descriptor counts in the reserved UTC scratch sector"
    depends on DMIS31_DHCP_RETRY && ETH_ESP32 && NET_STATISTICS_IPV4
    depends on !SHELL && !BOOTLOADER_MCUBOOT && !DMIS31_LOCAL_WAKE_IDLE
    depends on DMIS31_RX_PEER = ""
    help
      Offline hardware diagnosis when CDC and Ethernet are unavailable.
      Use only with a verified, erased clock sector. One use per USB
      clock record. Read over ROM USB and restore the scratch sector
      before any further deployment. Uses the low-speed panel overlay.

config DMIS31_RX_TRACE
    def_bool y
    depends on (DMIS31_RX_PEER != "" || DMIS31_RX_SNAPSHOT) && DMIS31_DHCP_RETRY && ETH_ESP32
    depends on !SHELL && !BOOTLOADER_MCUBOOT && !DMIS31_LOCAL_WAKE_IDLE

config DMIS31_LAB_COUNTERS_UNTIL
    int "Direct-boot test counters, absolute UTC expiry (seconds)"
    depends on (DMIS31_LOCAL_WAKE_IDLE || DMIS31_USB_CLOCK) && ETH_ESP32 && NET_IPV4_ACD && NET_UDP && !WIFI
    default 0
    help
      Explicit, short-lived LAN diagnostics. Send counters only to the
      paired IPv4 endpoint on the configured counter port for at most
      ten minutes after boot. The private LAN policy may shorten this.
      Zero disables the code. No control interface, audio, text or keys.

endmenu

menu "DMIS31 optional edge hardware"

config DMIS31_FIELD_BUS
    bool "CAN FD monitor and read-only Modbus RTU"
    depends on CAN_FD_MODE && MODBUS_SERVER

config DMIS31_CAN_ID
    hex "CAN FD standard frame identifier"
    range 0x0 0x7ff
    default 0x321
    depends on DMIS31_FIELD_BUS

config DMIS31_RTU_ADDRESS
    int "Modbus RTU unit address"
    range 1 247
    default 1
    depends on DMIS31_FIELD_BUS

config DMIS31_CAMERA_UART
    bool "Local QR camera bridge over H1 UART2"
    depends on UART_INTERRUPT_DRIVEN

config DMIS31_STORY_MODEL
    bool "Optional SD-backed offline story model"

endmenu
