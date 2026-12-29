#!/usr/bin/env bash
set -euo pipefail
app="$PWD/apps/device_runtime"
id=$DMIS31_PROFILE
board=dmis31/esp32s31/hpcore
out="build/dmis31/$id"
profile=$(printf '%s' "$id" | sed 's/-ota$//')
base="$profile"
if [[ "$profile" == robot-dialogue ]]; then base=robot-companion; fi
cfg="$app/profiles/$base/profile.conf"
layers=""
panel_flags=""
unset DMIS31_SYSBUILD_PROFILE
if [[ -n "${DMIS31_UPDATE_HOST:-}${DMIS31_SIGNED_CLOCK_OFFSET:-}" && "$id" != robot-dialogue-ota ]]; then
    echo 'Separate update site requires a signed dialogue image' >&2
    exit 2
fi
if [[ -n "${DMIS31_SIGNED_SPI_HZ:-}" && "$id" != robot-dialogue-ota ]]; then
    echo 'Signed panel rate requires a dialogue image' >&2
    exit 2
fi
panel_rate() {
   python3 -B scripts/diagnostic_config.py --panel-hz "$1"
   layers+=";$app/boards/robot_panel_diagnostic.overlay"
   panel_flags="-DDMIS31_PANEL_SPI_HZ=$1"
}
private_config() {
   local extra
   umask 077
   extra=$(realpath -e -- "$1")
   if [[ "$extra" == "$PWD"/* || "$extra" == *';'* || ! -f "$extra" || ! -O "$extra" ||
         "$(stat -c %a "$extra")" != 600 ]] ||
      git -C "$(dirname "$extra")" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
      echo 'Use a private owner-only configuration outside Git' >&2; exit 2
   fi
   python3 -B scripts/diagnostic_config.py "$extra" "$profile"
   cfg+=";$extra"
}
if [[ -n "${DMIS31_TURNS_CONFIG:-}" && "$id" != robot-turns ]]; then
   echo 'DMIS31_TURNS_CONFIG is only valid for direct-boot robot-turns' >&2; exit 2
fi
if [[ -n "${DMIS31_ETHERNET_CONFIG:-}" && "$id" != board-ethernet ]]; then
   echo 'Ethernet overrides require board-ethernet' >&2; exit 2
fi
network="$app/config/robot_network.conf;$app/config/robot_dhcp.conf;$app/config/robot_tls.conf"
case "$profile" in
 board-ethernet)
   umask 077
   layers="$app/boards/ethernet_probe.overlay"
   cfg+=";$network"
   cfg+=";$app/config/provisioned_host.conf;$app/profiles/robot-turns/lan.conf"
   if [[ -n "${DMIS31_ETHERNET_CONFIG:-}" ]]; then
     private_config "$DMIS31_ETHERNET_CONFIG"
   fi ;;
 board-check|board-lcd) ;;
 board-diagnostics)
   umask 077
   layers="$app/boards/st7796s.overlay;$app/boards/diagnostics.overlay"
   if [[ -n "${DMIS31_DIAGNOSTIC_CONFIG:-}" ]]; then
     private_config "$DMIS31_DIAGNOSTIC_CONFIG"
   fi ;;
 robot-panel|robot-demo|robot-companion|robot-turns|robot-dialogue|robot-qspi|robot-wifi|robot-mini|robot-edge|robot-qspi-touch)
   cfg+=";$app/config/robot_screen.conf"
   layers="$app/boards/st7796s.overlay"
   if [[ "$profile" != robot-panel ]]; then
     layers+=";$app/boards/robot_audio.overlay"
     cfg+=";$app/config/robot_audio.conf"
     if [[ "$profile" == robot-demo ]]; then
       cfg+=";$app/profiles/robot-demo/lab.conf"
     else
       cfg+=";$network;$app/config/robot_talk.conf"
     fi
   fi
   if [[ "$profile" == robot-dialogue ]]; then
     test "$id" = robot-dialogue-ota
     cfg+=";$app/config/provisioned_host.conf"
     layers+=";$app/boards/robot_boot_talk.overlay"
   elif [[ "$profile" == robot-turns ]]; then
     cfg+=";$app/config/provisioned_host.conf"
     layers+=";$app/boards/robot_boot_talk.overlay"
     if [[ -n "${DMIS31_TURNS_CONFIG:-}" ]]; then
       cfg+=";$app/profiles/robot-turns/lan.conf"
       private_config "$DMIS31_TURNS_CONFIG"
       if grep -qx 'CONFIG_DMIS31_USB_TRACE=y' "$DMIS31_TURNS_CONFIG"; then
         layers+=";$app/boards/robot_usb_trace.overlay"
         cfg+=";$app/profiles/robot-turns/usb_trace.conf"
       fi
       if [[ -n "${DMIS31_DIAGNOSTIC_SPI_HZ:-}" ]]; then
         panel_rate "$DMIS31_DIAGNOSTIC_SPI_HZ"
       elif grep -qx 'CONFIG_DMIS31_RX_SNAPSHOT=y' "$DMIS31_TURNS_CONFIG"; then
         layers+=";$app/boards/robot_panel_diagnostic.overlay"
       fi
     fi
   elif [[ "$profile" == robot-wifi ]]; then
     layers+=";$app/boards/robot_wifi.overlay"
   elif [[ "$profile" == robot-edge ]]; then
     layers+=";$app/boards/edge.overlay"
   elif [[ "$profile" == robot-mini ]]; then
     layers="$app/boards/robot_audio.overlay;$app/boards/mini.overlay"
   elif [[ "$profile" == robot-qspi* ]]; then
     layers+=";$app/boards/nv3041a.overlay"
     cfg+=";$app/config/robot_qspi.conf"
     if [[ "$profile" == robot-qspi-touch ]]; then
       layers+=";$app/boards/nv3041a_touch.overlay"
     fi
   fi ;;
 *) echo 'Unknown DMIS31 profile' >&2; exit 2;;
esac
if [[ -n "${DMIS31_DIAGNOSTIC_SPI_HZ:-}" && -z "$panel_flags" ]]; then
    echo 'Panel override requires a private robot-turns configuration' >&2
    exit 2
fi
if [[ "$id" != "$profile" ]]; then
    test "$1" = dmis31-ota
    key=$(realpath -e -- "$DMIS31_SIGNING_KEY")
    if git -C "$(dirname "$key")" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
        echo 'Keep the signing key outside Git' >&2
        exit 2
    fi
    if [[ ! -f "$key" || "$key" == "$PWD"/* || "$(stat -c %a "$key")" != 600 || ! -O "$key" ]]; then
        echo 'Use a private, owner-only signing key outside firmware' >&2
        exit 2
    fi
    umask 077
    export DMIS31_SYSBUILD_PROFILE="$profile"
    extra=()
    if [[ "$profile" == robot-dialogue ]]; then
        site=${DMIS31_UPDATE_HOST:-}
        if [[ -n "$site" ]]; then
            [[ ${#site} -le 127 && "$site" =~ ^([a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?\.)+[a-z]{2,63}$ ]] ||
                { echo 'Invalid OTAFleet hostname' >&2; exit 2; }
        fi
        extra+=("-Ddevice_runtime_CONFIG_DMIS31_UPDATE_HOST=\"$site\"")
        # Always give sysbuild a fresh version, including after an explicit override.
        if [[ -z "${OTAFLEET_RELEASE_VERSION:-}" ]]; then
            OTAFLEET_RELEASE_VERSION=$(awk '/^VERSION_MAJOR /{a=$3} /^VERSION_MINOR /{b=$3}
                /^PATCHLEVEL /{c=$3} END{print a "." b "." c}' "$app/VERSION")
        fi
        [[ "$OTAFLEET_RELEASE_VERSION" =~ ^(0|[1-9][0-9]{0,2})(\.(0|[1-9][0-9]{0,2})){2}$ ]] ||
            { echo 'Invalid release version' >&2; exit 2; }
        if [[ -n "${DMIS31_AUDIO_CHECK_PLAN:-}" ]]; then
            extra+=("-Ddevice_runtime_CONFIG_DMIS31_AUDIO_CHECK=y")
        else
            # sysbuild caches -D options across incremental releases.
            extra+=("-Ddevice_runtime_CONFIG_DMIS31_AUDIO_CHECK=n")
        fi
        export OTAFLEET_RELEASE_VERSION
        extra+=("-Ddevice_runtime_CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION=\"$OTAFLEET_RELEASE_VERSION+0\"")
        if [[ -n "${DMIS31_SIGNED_SPI_HZ:-}" ]]; then
            panel_rate "$DMIS31_SIGNED_SPI_HZ"
        fi
        extra+=("-Ddevice_runtime_DTS_EXTRA_CPPFLAGS=$panel_flags")
        offset=${DMIS31_SIGNED_PROFILE_OFFSET:-0x0}
        [[ "$offset" =~ ^0x[0-9a-fA-F]{1,8}$ && $((offset % 4096)) -eq 0 ]] ||
            { echo 'Invalid provisioned sector' >&2; exit 2; }
        extra+=("-Ddevice_runtime_CONFIG_DMIS31_SIGNED_PROFILE_OFFSET=$offset")
        utc=${DMIS31_SIGNED_CLOCK_OFFSET:-0x0}
        [[ "$utc" =~ ^0x[0-9a-fA-F]{1,8}$ && $((utc % 4096)) -eq 0 &&
           ( $((utc)) -eq 0 || $((utc)) -ne $((offset)) ) ]] ||
            { echo 'Invalid or overlapping factory clock sector' >&2; exit 2; }
        extra+=("-Ddevice_runtime_CONFIG_DMIS31_SIGNED_CLOCK_OFFSET=$utc")
    fi
    cfg+=";$app/config/robot_update.conf;$app/profiles/$id/profile.conf"
    west build --sysbuild -p auto -d "$out" -b "$board" "$app" -- \
       -DBOARD_ROOT="$app" -DDTS_ROOT="$app" -DSB_CONF_FILE="$app/sysbuild.conf" \
       -DSB_CONFIG_BOOT_SIGNATURE_KEY_FILE=\"$key\" -Ddevice_runtime_CONF_FILE="$cfg" \
       -Ddevice_runtime_DTC_OVERLAY_FILE="$layers" "${extra[@]}"
    imgtool verify -k "$key" "$out/device_runtime/zephyr/zephyr.signed.bin"
    if [[ "$profile" == robot-dialogue ]]; then
        python3 -B scripts/verify_runtime_version.py --build-dir "$out" --version "$OTAFLEET_RELEASE_VERSION"
    fi
else
    test "$1" = dmis31-robot
    west build --no-sysbuild -p auto -d "$out" -b "$board" "$app" -- \
      -DBOARD_ROOT="$app" -DDTS_ROOT="$app" -DDMIS31_LAB="$profile" \
      -DCONF_FILE="$cfg" -DDTC_OVERLAY_FILE="$layers" -DDTS_EXTRA_CPPFLAGS="$panel_flags" \
      -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
fi
if [[ "$profile" == board-ethernet ]]; then
    python3 -B scripts/diagnostic_config.py --resolved "$out/zephyr/.config" "$profile" "${DMIS31_ETHERNET_CONFIG:-}"
    python3 -B scripts/check_dmis31.py --ethernet
elif [[ "$profile" == board-diagnostics ]]; then
    python3 -B scripts/check_dmis31.py --diagnostics
elif [[ "$profile" == robot-turns ]]; then
    python3 -B scripts/diagnostic_config.py --resolved "$out/zephyr/.config" "$profile" "${DMIS31_TURNS_CONFIG:-}"
    python3 -B scripts/check_dmis31.py --turns
fi
