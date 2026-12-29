# DMIS31 integration and recovery

The software targets the HP core. Match the panel, amplifier and pin assignments to the physical board before flashing. All IDs start with `dmis31-`.

| Profile suffix | Display | Audio, input and network |
| --- | --- | --- |
| `board-check` | None | Read reset reason and last declared flash word. Write and read 256 KiB of PSRAM. No flash write. |
| [`board-ethernet`](#board-ethernet) | None | USB-only return of Ethernet, MDIO and verified TLS results. No session or audio. |
| [`board-diagnostics`](#board-diagnostics) | ST7796S, 480 × 320 | PC build. Local status via LCD and UART. No audio or voice transport. |
| `board-lcd` | Onboard ST7735S, 160 × 80 | Color bars. GPIO44 is LCD DC. I2S disabled. |
| `robot-panel` | ST7796S, 480 × 320 | LVGL and FT6336 via FT5336 driver. Diagnostic console only. |
| `robot-demo` | ST7796S, 480 × 320 | Offline playback on ES8311, amplifier enable on GPIO37. Replay via GPIO60 or a compatible touch panel. |
| [`robot-turns`](#robot-turns) | ST7796S | Ethernet, ES8311, button GPIO61, separate recording and playback, no OTA |
| `robot-companion` | ST7796S | FT6336, ES8311, NS4150B enable on GPIO37, Ethernet |
| `robot-wifi` | ST7796S | Same controls, Wi-Fi station with reconnect, Ethernet disabled |
| `robot-qspi` | NV3041A, 480 × 272 | Ethernet. QSPI D1 uses GPIO37. GPIO46 for amplifier enable is provisional. Touch disabled. |
| `robot-mini` | Onboard ST7735S, 160 × 80 | Ethernet, GPIO44 LCD DC, GPIO35 BCLK, GPIO37 amplifier, UART2 disabled |
| `robot-qspi-touch` | NV3041A, 480 × 272 | As QSPI with optional FT6336 at 0x38 and reset on GPIO47 |
| `robot-edge` | ST7796S, 480 × 320 | Ethernet, FT6336, UART camera adapter, CAN FD, RTU and optional SD model |
| [`robot-dialogue-ota`](#automatic-ota) | ST7796S | Signed Ethernet turn-taking, muted automatic updates. No direct-boot counterpart. |
| Append `-ota` to the six duplex IDs only | Same panel and wiring as its lab profile | MCUboot test swap and confirmation required |

## <a id="offline-demo"></a>Offline display and speaker test

Build from the firmware root with the pinned environment. The optional local file must be the utterance “Xin chào, mình là Mây!” in signed 16-bit little-endian mono PCM at 16 kHz, 10 ms to 2 s, without a WAV header. Keep the voice file outside Git. Without `DMIS31_DEMO_PCM`, the speaker plays a 250 ms test tone instead.

```bash
source ../.venv/bin/activate
bash scripts/build_target.sh --firmware dmis31-robot-demo
python -B -m unittest discover -s tests/host
```

The direct-boot lab image starts at `0x2000`. Check the physical layout and verified backup before use. For the tested layout the exclusive end of the erased sectors must be at most `0xc4000`. Never use this profile as an OTA image. Verify the complete expected flash contents before reset.

On boot, the test reads the last flash word and checks 256 KiB of PSRAM. Look for the face on black, then a single greeting with a caption and moving mouth. During the cycle, check the six expressions. Press the GPIO60 button or tap the face to replay. The test opens no microphone stream, mounts no card and starts no network connection. UART0 at 115200 baud reports panel, codec and playback results. A successful flash alone does not establish visible pixels or audible sound.

## <a id="driver-checks"></a>Verify driver selection and pin routing

Board DTS and overlays select the hardware. The [wiring contract](../apps/device_runtime/boards/dmi/dmis31/wiring.json)
describes the expected routes independently for the base board and each
overlay combination. Change the applicable feature when approving a new
harness. Keep addresses, pin assignments and polarity in the board definitions.
Runtime wire measurements and button reporting read the effective devicetree.
In particular, the mini profile moves I2S BCLK away from LCD DC. The H1
ES8311 uses BCLK as its clock source. No separate MCLK is wired.

Run from this repository with a host C compiler and the pinned parent Zephyr
workspace, after building the appropriate targets.

```bash
source ../.venv/bin/activate
python -B scripts/check_pinmap.py --zephyr-only
python -B scripts/check_dmis31.py --turns --drivers
python -B scripts/check_dmis31.py --ethernet --drivers
python -B -m unittest discover -s tests
python -B apps/device_runtime/tests/host/robot/run.py
```

- The base audit reads the actual board-check tree. Omit `--zephyr-only`
  and set `DMIS31_LINUX_DTS` to cross-check a separate Linux BSP.
- The image audit decodes active phandles, pad function, bank, flags, bus
  address and controller channel. It rejects pin collisions, including
  conflicts between a peripheral and plain GPIO. It checks external-clock
  RMII, MDIO, PHY reset, both audio data directions, display, amplifier,
  touch, buttons, UART, SD, RTC, fuel gauge, CAN, RMT and PWM routes.
- The [driver inventory](../apps/device_runtime/boards/dmi/dmis31/drivers.json)
  maps Kconfig selections to defined ELF functions. Both missing and
  unexpected drivers fail. The full audit below additionally requires that
  every inventory entry appears in at least one application. An ELF check
  proves inclusion only. It cannot verify a connected peripheral.
- The portable test resolves the bundled wake model into a temporary
  include directory. If the board supplies multiple models, pass
  `--wake-asset STEM` matching the intended selection. There is no training,
  microphone access or network enrollment in this test.

## Pins and use

- UART0 uses GPIO58/59. I2C0 uses GPIO0/1. Check the RTC, ES8311 address and MAX17048 before using audio. Except for the mini BCLK change, I2S uses GPIO44/42/34/33 for BCLK, WS, output and input. GPIO33/34 overlap USB-JTAG. Use the confirmed board console path for hardware tests.
- Short press and release GPIO60 or tap the face to start or stop. Release after 1.5 to less than 3 s to arm wake recognition. From idle, release after 3 to less than 5 s to open local learning. Reserve 5 s and longer for a provisioned signed build. During a session, the button stops the mic. The wake model and commands are local. Check detection in real acoustic conditions. Never hold GPIO60 through reset.
- Local speech uses 16 kHz mono Opus with 20 ms frames over authenticated WSS. Bearer credentials are per device. The server must offer `may.opus.v1`. The UI supports 64 local poses and six tints. The R1 audio extension admits pose IDs 1–48. Negotiated interaction v2 admits 1–64. A valid six-digit `X-DMI-Avatar` at handshake applies the trusted admin policy for the session.
- The physical pin map for every profile still needs inspection. `src/hardware/pin_guard.c` rejects simultaneous use of the same H1 signal, including the previous GPIO44 DC/BCLK conflict. Before using `robot-mini` the amplifier and I2S wiring must match the overlay. Never connect two outputs together.

## Local learning

Long press the face or use the idle button gesture above. Tap or press briefly to advance. Hold to select. Choose Exit or leave a menu idle for 30 s to cancel. During playback or recording a short press cancels. The same menu works with the button or touch. It has separate robot captions for chat and lessons plus one shared font size.

### Conversation LCD

On 480 × 320, center the neutral artwork at (239.5, 159.5). Reserve space below the canvas for the largest subtitle. On full-size layouts, refresh the combined old and new bounds of each changed sprite. The mouth can change without transferring the entire panel. Compact panels keep area sampling and full canvas refresh.

On all three panels the conversation surface is the animated face on black and a single centered line of robot speech. Listening and thinking have no text. The user transcript is used for routing only. The menu, speaker labels and settings indicators stay off this surface. Longer utterances advance in place by glyph width and word boundaries. An overlong word breaks on a complete UTF-8 character. The local atlas contains 64 poses in six tints. R1 voice metadata selects poses 1–48. The decoded PCM envelope controls mouth opening even when no pose arrives.

The playback callback publishes one snapshot per 20 ms frame. In turn audio, a cue starts on the first released codec block of a source frame, including a silent source frame. Priming, gap fill and drain silence never advance the cue. Duplex still uses its dequeue clock. The LCD estimates intermediate page boundaries from character counts within that cue. No word timestamps are available. Local lessons use their estimated synthesis duration. Mute, interruption and reconnect clear pending speech. A missing next frame ends the visual hold after 140 ms by default. Verify physical A/V timing separately on the target.

A valid `/ROBOT/CC.BIN` takes precedence over the provisioned octet. New unconfigured devices use robot captions in both modes at 16 px. Bits 0–1 are chat, bits 2–3 are lesson. Legacy AI and BOTH show the robot only. OFF and USER stay off. Bits 4–5 choose 14, 16 or 19 px, bits 6–7 are binary 10. Use `149` (`0x95`) for both enabled at 16 px. Existing `156` (`0x9c`) leaves chat off. To enable it from idle, hold the button for 3 to under 5 seconds or long press the face, advance to chat captions, then hold to toggle. Check the save result. Keep the existing user setting when upgrading.

Edit [layout.json](../apps/device_runtime/assets/lcd/layout.json) to adjust margins, font default, ink, timing and compact layout. [robot_lcd.py](../scripts/robot_lcd.py) validates values and generates the same header for CMake and the host test. Rebuild the relevant profile after edits. To preview without a board, run `bash apps/device_runtime/tests/host/robot/lcd.sh "$OUT"` from the firmware root with an empty local output directory. Use `LCD_STYLE` for an alternate host layout. The test emits PPM previews and a raw 64-pose RGB565 gallery per panel. Its `lcd WIDTH HEIGHT --replay` mode reads synthetic caption groups and decoded reply audio on stdin and logs only counts. See the input description in [lcd.c](../apps/device_runtime/tests/host/robot/lcd.c).

| Mode | Session behavior |
| --- | --- |
| Flashcards | Select the least-seen word from 106 cards, or a scanned word. |
| Story | Read one of the three supplied English stories. All 24 sentences require speech clips. |
| Repeat | Play the word and explicitly enter local mic mode. VAD indicates the presence of speech. No audio is saved and no pronunciation score is inferred. |
| Quiz | Listen to the question. Choose one of three answers or scan a word card on the edge build. |
| AI story | Select on the edge build to run TinyStories locally. Each sentence plays only when the pack covers every token. Otherwise display the complete text in pages. |

The session task owns lesson state and queues UI updates to the display task. No online entitlement, document or household profile is copied to the deck. A missing voice pack, timeout, cancelled exercise or read failure must not count as a successful exercise. Travel through the menu alone does not earn progress.

On a FAT card `/ROBOT/` holds `WORDS.VPK`, optional `STORY.BIN`, `DMIWORDS.BIN` and `CC.BIN`. Never format the user's card. Only a completely absent new progress set allows import of legacy `PROGRESS.BIN` or a valid `.TMP` / `.BAK` alternative. Validate length, unique terminated keys, RPG1 and CRC-32. Preserve all legacy files. Use a valid fallback of a damaged new set read-only until recovery, and fail closed on an I/O error. Back up the original card before real testing.

### Prepare private assets and run PC tests

Use authorized recordings and models. Keep media and models outside Git. `scripts/gen_robot_voice.py pack WAVDIR -o WORDS.VPK` builds the card-only pack. The comprehensive pack builder accepts `--wavdir` with clip keys from `robot_lessons.clips`, or an explicitly supplied local Piper voice and adjacent JSON. `--extended` adds the vocabulary from `word_freq.csv`. No training or network service is needed for synthesis.

```bash
# Run from firmware. Select a new private directory and local model files first.
umask 077
mkdir -p "$PRIVATE/ROBOT"
"$PIPER_PYTHON" -B scripts/robot_voice_sd.py --model "$PIPER_MODEL" --extended \
  --output "$PRIVATE/ROBOT/WORDS.VPK"
source ../.venv/bin/activate
python -B apps/device_runtime/tests/host/robot/run.py \
  --pack "$PRIVATE/ROBOT/WORDS.VPK" --story-model "$MODEL_BIN"
# Only for an authorized local AI story build after verification.
cp -n "$MODEL_BIN" "$PRIVATE/ROBOT/STORY.BIN"
bash apps/device_runtime/tests/host/robot/lcd.sh "$PRIVATE/lcd"
# Requires the mini and qspi-touch lab builds.
python -B apps/device_runtime/tests/host/robot/pins.py
```

The PC comparison uses libcrypto development headers and the upstream resident model with seed 1. The LCD test uses the pinned LVGL, CMake, Ninja, xz and a memory display. Boot tests use independent test keys.

### Edge interfaces

- `CONFIG_DMIS31_CAMERA_UART` enables only the external UART2 camera bridge, TX GPIO46, RX GPIO47 at 921600 8N1. A scan starts only after selection, lasts at most 30 s and stores no image. Send a stream of `DQR1`, little-endian CRC-32 and 160 × 120 unsigned grayscale pixels in row order. [Frame encoder](../scripts/robot_camera_frame.py) reads raw Y8 from stdin. Accept one unambiguous `W:<word>` or `M:story|cards|repeat|quiz|menu` across two frames within 400 ms. A mode card still requires confirmation. A directly connected parallel DVP sensor needs its own driver, pins and timing tests.
- `CONFIG_DMIS31_FIELD_BUS` selects CAN FD listen-only on TWAI0 (TX4, RX5, standby 3) and RS485 Modbus RTU on UART1 (TX6, RX7, DE2). The default standard ID is `0x321`. Count nonempty FD frames only. Input registers 0 and 1 expose the low 16 bits of the count and last payload length. No raw payload, sensor interpretation, write callbacks or actuator commands. Set `DMIS31_CAN_ID` and `DMIS31_RTU_ADDRESS` in the board profile. Default unit 1, 9600 baud, no parity. Do not attach to a live bus until addressing and electrical conditions are verified.
- `CONFIG_DMIS31_STORY_MODEL` compiles the local generator only into `robot-edge`. The original source references `slvDev/esp32-ai-tinystories` model.bin, 14,912,348 bytes, SHA-256 `1d8326c05c383ccfa615f5455575802817cb453dbc7ab28875d41a9dbb45477e`. Use the exact matching vocabulary and prompts. The reader verifies the file before binding any tensors, keeps the decoder and cache in external RAM and verifies each SD page before using its PLE row. The engine has a compile-time 3.5 MiB ceiling, excluding other subsystems. A missing, modified or mismatched file stops the operation. No flash at `0x110000` is allocated. Retain both OTA slots. Evaluate language, suitability, memory pressure and latency before release.
- `apps/device_runtime/third_party` contains the licensed quirc and esp32-ai sources shared by device and PC. Their guards are namespaced. The two `DMIS31_SD_PLE` branches bind and select one resident row. The original full-image path is the PC reference.

## Listening and recovery

The optional direct-boot setting `CONFIG_DMIS31_LOCAL_WAKE_IDLE=y` enables local keyword detection after a valid profile and audio initialization. Say “Mây ơi” alone, pause for the listening cue, then ask the question. A short talk-button press also starts a conversation. The GPIO61 trial disables touch in the device tree because this specific panel produced repeated releases. The production touch profile is unchanged. Press briefly again to close the session and return to local standby. Hold the button for 1.5 to under 3 seconds and release to disable the local microphone until re-armed or rebooted. The same hold re-arms local detection. The trial uses the BOOT switch on GPIO61, a 60 s idle limit and a separate static LAN profile. Leave BOOT released during reset.

In the GPIO61 direct-boot trial, the curious face indicates activity near the mic. It does not confirm that a network session opened. The high beep follows HELLO. During capture without playback, frame gain is capped at 4× and limited by the input peak. Echo cancellation and interruption levels during playback stay unchanged. From local standby only, hold BOOT for at least five seconds and release to teach the phrase. Say “Mây ơi” once per prompt. Three consistent examples must arrive within 30 seconds. A short press cancels. Only normalized features remain in RAM. Muting standby or rebooting discards them. The signed OTA gesture is unchanged.

The trial uses a Vietnamese binary classifier in `src/audio/edge/may_vi.inc`. Its inputs are 12 × 16 log-spectrum features after 70% temporal mean removal per band and L2 normalization. It has 32 quantized ReLU units, a signed output sum and a threshold of 50. User examples can also match by cosine similarity of at least 0.86 to two local examples or 0.80 to all three. During enrollment require at least 0.75 similarity to each earlier example. This is a phrase trigger, never identity verification. Calibration used synthetic Vietnamese Piper vais1000 audio with changes in pitch, timing, level, background and reflections. Synthetic results cannot establish a real-world false activation rate. The standard build retains the R1 command classifier.

The optional `CONFIG_DMIS31_LAB_COUNTERS_UNTIL` is zero by default. For a short diagnostic with the owner's agreement, set an absolute UTC expiry in seconds on the direct-boot, static Ethernet lab build only. The configured private station must be on the same /24. The board sends a one-way packet with cumulative event counts on UDP 18794 at most once per second, never audio, features, text, credentials or remote commands. Reporting ends at the earlier of ten minutes of uptime and the UTC deadline. Disable for a normal build.

Local standby discards audio before opening a connection. On this profile the local noise gate runs without the additional FFT filter. I2S queues both 10 ms output blocks before reading input. Refill the clock lead only in silence. When input arrives late during playback, zero the late microphone half-period instead of delaying the speaker. Echo cancellation and interruption detection still depend on acoustic testing.

The button or wake word authorizes listening. After a completed reply the robot
waits for voice onset on the same connection. The 30 s audio stall timer applies
only while receiving speech. A pause between turns does not create a new turn.

The firmware clears the audio and caption queues after a disconnect. It waits for
carrier and an address, then starts a fresh session. Even after a delayed first
connection, new speech is required before START and AUDIO. A complete, drained
reply restores the retry count and the initial 500 ms delay. Repeated failures
double the delay up to 8 s. The client can retry a transport loss or server
close 1001, 1011, 1012 or 1013. Other explicit closures, current session errors
and user mute end listening. A new session requires another user action.

| Kconfig option | Default | Purpose |
| --- | ---: | --- |
| `DMIS31_VOICE_IDLE_SECONDS` | 900 | Upper bound for waiting between turns or waiting for reconnection. A new socket does not renew it. |
| `DMIS31_VOICE_ANSWER_SECONDS` | 65 | Maximum gap while waiting for a response before playback. |
| `DMIS31_VOICE_RETRIES` | 3 | Extra online attempts after consecutive failures. |

Run the [Zephyr session suite](../apps/device_runtime/tests/host/robot/session/run.py)
with the west environment. It uses a 40 s local idle ceiling and an accelerated
clock. No network, physical audio or flash is needed.

## PC conversation and LCD simulation

Run from the firmware root in the pinned west environment, with a writable output directory outside Git.

```sh
python -B apps/device_runtime/tests/host/robot/session/panel.py "$HOME/.cache/dmis31-simulation" --compare-spi
```

[panel.py](../apps/device_runtime/tests/host/robot/session/panel.py) with `--compare-spi` runs the same button, half-duplex voice session, companion UI and LVGL tasks in two native_sim executables. Both use a 480 × 320 display. Neither opens a physical device, connects to a network or writes firmware.

Append `--dialogue-build build/dmis31/robot-dialogue-ota` to reproduce the resolved clock and display scheduling of a local signed build. This reads only the ST7796S bus speed and nine numeric display, TX slab, queue and scheduling settings for export. Both emulators retain simulated I/O and reject networking. Omit this argument to return to the board overlay clock and ordinary simulator settings. Payload time does not account for driver overhead on the chip.

- `turns` observes the RGB565X buffers from the Zephyr flush thread.
- `spi` compiles the [S31 panel node](../apps/device_runtime/boards/st7796s.overlay), [SPI display backend](../apps/device_runtime/src/display/disp_backend_spi.c), Zephyr ST7796S and MIPI-DBI drivers. The [SPI target](../apps/device_runtime/tests/host/robot/session/panel_spi.c) observes reset and D/C on emulated GPIOs, display configuration, wake delays, display enable during initialization and again in the application, and the backlight PWM request. It reconstructs address windows from the SPI data. One window is one rectangular transfer, potentially only a part of a frame.

Both paths discard pixels until the backlight request. This deliberately exercises the post-enable redraw, even if a physical controller would retain earlier writes. The first redraw must cover every distinct pixel and show ink on both sides. Two turns, two brief replies, interruption, reconnect, captions off, a stalled stream, 24 timed turns and 100 consecutive turns produce 48 matching snapshots under `proof/{turns,spi}/<case>/` in big-endian RGB565. Both runs reject a black screen. The SPI path also rejects a short transfer, a missing band and an address repeated in place of another band. These faults target the first full-width band at the origin after enable. The tail of an earlier queued frame can reach the wire after the backlight turns on.

The timed cases use the selected build clock or the overlay default for all pixel transfers, including the full image sent before the backlight. At 16 MHz the payload costs one microsecond per pixel before Zephyr tick rounding. The test operator waits for the startup tone to finish before pressing the button. Command transfer time, physical DMA, scheduling on the chip and electrical faults are outside the model. Caption delay spans the first simulated block release to the first observation of subtitle pixels on the virtual clock. The gap case holds the second half until three caption hold intervals after the final presentation event of the first half. It checks for premature clearing, expiry and resumption. Measuring the pause from network arrival can leave enough audio in the pre-roll and TX FIFO to hide the entire gap.

From the ecosystem checkout, `make check-s31-speech` additionally feeds two synthesized questions through an inherited local stream to the SPI build. The PC harness owns disposable identities, loopback WSS, the firmware Opus codec, speech recognition, the selected lesson and speech synthesis. The virtual clock pauses while the host waits for speech processing. The recorder checks both sides of the face at 40 ms intervals, the startup sequence and the captions before publishing `proof/s31-lesson-spi.mp4`. Use hardware for real latency, microphone, amplifier and panel acceptance.

## Provisioning

The platform's `tools/dmis31_pair.py` issues a per-robot grant and calls `scripts/provision_dmis31.py` offline. Supply `--state` for an existing private household, matching `--tenant`, `--robot-id`, `--ca` (PEM CA), `--config` (private JSON) and a new `--output` in a private directory outside Git. The same tool with the identity arguments and `--forget` revokes access. The standalone encoder accepts a private token file with `--token`. Never copy the legacy S3 NVS blob. A trusted clock and valid certificate name are required.

| JSON fields | Allowed values |
| --- | --- |
| `network`, `host`, `port` | `ethernet` or `wifi`, lowercase DNS hostname matching server certificate, TCP 1–65535 |
| `ssid`, `password` | Wi-Fi only. 1–32 and 8–63 bytes |
| `mode`, `idle`, `tint`, `style` | 0–2, 1–64, 0–5, 0–2 |
| `voice`, `speed`, `volume` | 0–3, 0–4, 0–100 |
| `language`, `activity` | 0 Vietnamese, 1 English. Activity 0–2. Activity 1 requires English. |
| `subtitles` | R1 caption settings octet 128–175, recommended 149 for robot speech in both modes |

S31P is a 3,384-byte private record at the start of the storage partition by default. CRC32 detects corruption. It provides no encryption or authentication. Secure storage, RTC preparation and factory injection need separate hardware qualification before release. Neither tool writes to a device.

### <a id="ethernet-lab"></a>Direct-boot Ethernet trial

For a board with legacy data in storage, first verify a complete flash backup and the direct-boot layout. Build `robot-companion` in a separate west build directory with a private `EXTRA_CONF_FILE`. The lab options do not change the partition map.

- `CONFIG_DMIS31_LAB_PROFILE_OFFSET` selects an aligned sector relative to `storage_partition`. Check that the full sector is erased and write S31P separately at the selected location. On the 16 MiB test board, storage starts at `0xfb0000` and offset `0x11000` selects `0xfc1000`. Do not reuse this choice without inspecting the target.
- DHCP remains the default. On a private /24 with a reserved address, enable `CONFIG_NET_IPV4_ACD=y` and set `CONFIG_DMIS31_LAB_IPV4` to the board address. The station must be on the same subnet. Wait for address conflict detection to finish. The station's certificate must cover the provisioned host, including an IP SAN for a numeric address.
- Check the PCF8563 against trusted UTC before pairing. Invalid time stops setup. Keep the station running and test a short tap or GPIO60 press, a spoken question, reply playback, another turn and mute. A successful synthetic request alone only verifies the downstream path and protocol. Keep the backup, private record and station state outside Git.
- For a board with BOOT on GPIO61 and no separate GPIO60 switch, append `boards/robot_boot_talk.overlay` after `boards/robot_audio.overlay` in the direct-boot `robot-companion` build only. A low tone indicates that the local profile was loaded. After boot, briefly press and release BOOT. This overlay disables FT6336 input and keeps the ST7796S display. A higher tone after the authenticated HELLO precedes microphone capture. Repeat the short press to end the session. With local wake enabled, use the two-second hold to mute standby. A failed display probe leaves button control available. Holding BOOT through RESET enters the ROM loader.

## Locked update path

MCUboot occupies 56 KiB from `0x2000`. Equal slots start at `0x20000` and `0x7e0000` with 7,936 KiB each. Storage starts at `0xfb0000` with 192 KiB. A 32 KiB margin is reserved in each application slot. The signed image contains the exact catalog ID in protected TLV `0xa0`. Version increments use `apps/device_runtime/VERSION`. Only higher major/minor/patch versions qualify. Use the matching trusted public key. Never send the signing key to a server or device.

```bash
source ../.venv/bin/activate
# Set DMIS31_SIGNING_KEY to a protected RSA-2048 file outside Git, mode 0600.
for variant in companion wifi qspi mini qspi-touch edge; do
  bash scripts/build_target.sh --firmware "dmis31-robot-$variant-ota" || exit 1
done
# Requires all 13 direct builds and all seven signed builds.
python -B scripts/check_dmis31.py --key "$VERIFY_KEY" --drivers
python scripts/package_dmis31.py --build build/dmis31/robot-companion-ota \
  --key "$VERIFY_KEY" --out "$NEW_PRIVATE_DIRECTORY"
```

The offline package contains only `release.json` and `zephyr.signed.bin`. The private voice listener exposes `/v1/robots/{profile}/update` only when `DMI_ROBOT_RELEASES` is configured. A separately approved package goes in `$DMI_ROBOT_RELEASES/<tenant>/robot-<id>/` with directories 0700 and files 0600. There is no upload endpoint. The server checks the scope, digest and target. Signature verification belongs to the packaging tool and MCUboot. Do not publish test images.

On a confirmed signed duplex image, the operator can request a pull with the mic off by holding the button at least five seconds and releasing. Download goes to the inactive slot only. The firmware checks length, read-back digest, version and target before requesting a test boot. With a pending trial, an operator must start an authorized session within 120 seconds. Confirmation requires a valid HELLO and a real I2S receive period. With no confirmation the application requests a reboot and MCUboot can revert on reset. A hung application needs an independent reset. Power cuts, reset paths, recovery from a bad bootloader and hardware protection against downgrade remain unverified.

### <a id="automatic-ota"></a>Automatic pull during quiet time

Use the ecosystem release target `make build-s31-ota` for the paired deployment. The local build and packaging commands below remain offline. The release target runs [the native recovery test](../apps/device_runtime/tests/host/robot/recovery/run.py) with `--signed-pair INSTALLED_IMAGE CANDIDATE_IMAGE PUBLIC_KEY`. This checks the actual signed bytes using a simulated MCUboot flash, including a direct jump over an uninstalled release. The fixture takes the baseline version from its signed header and uses the current writer implementation. The test covers rollback, replay refusal, confirmation, interrupted writes, and slot boundaries. It cannot demonstrate that a physical board booted. Without this option the test still uses isolated ephemeral keys and exercises cross-profile refusal.

With the on-demand update change, hold and release the physical button for at least `DMIS31_EXTENDED_HOLD_MS` while muted and idle to wake the existing poller once. The default is five seconds. The button does not start capture or bypass confirmation, pairing, image verification or rollback. Voice takes precedence if already requested. An unavailable link discards the request. The normal background interval remains unchanged. Versions through 1.0.25 lack this shortcut on the automatic profile.

The `dmis31-robot-dialogue-ota` build uses the [signed update policy](../apps/device_runtime/config/Kconfig.update), Ethernet with DHCP, ES8311 and the turn-taking session. An end user starts voice explicitly. No update gesture is required. Direct-boot `robot-turns` does not contain a receiver and cannot switch itself to MCUboot. Provision the correct boot chain once on a verified programmer with a reviewed partition map and release key. Preserve existing storage and any occupied ranges. Never write a test-key build to a customer device.

Set `DMIS31_SIGNING_KEY` to an owner-only signing file outside Git. Set `DMIS31_SIGNED_PROFILE_OFFSET` to the confirmed sector offset within storage (hexadecimal, aligned to 4096 bytes). The optional `DMIS31_SIGNED_SPI_HZ` selects the panel clock up to the Devicetree ceiling. Without overrides a newly provisioned board uses offset zero and the base panel clock. Keep these values consistent with the target installation. If an approved handoff sector exists, set `DMIS31_SIGNED_CLOCK_OFFSET` separately. Keep both offsets within storage, on distinct erase units. The clock record is consumed once.

Set `DMIS31_UPDATE_HOST` to the bare DNS name from the approved OTAFleet public HTTPS origin. TLS uses the CA in the provisioned record. The device derives a download credential scoped to the update protocol, host and target. An empty host selects the paired endpoint and is unsuitable for a separate public origin. Supply `OTAFLEET_RELEASE_VERSION` as three increasing-release version components, for example `1.0.1`. The build defaults to [VERSION](../apps/device_runtime/VERSION) and uses the same value for the signed header and running client. Verify both before publishing. Preserve the installed boot key and partition map across releases.

The dialogue preset enables the ES8311 microphone filter via `CONFIG_DMIS31_MIC_FILTER_DB`. Its 9 dB setting is independent of the ADC gain. Initial discarded microphone periods also feed the noise estimator. Talk and playback alternate. A synthetic attenuation check cannot demonstrate acoustic echo cancellation or speech quality on the physical board.

```bash
bash scripts/build_target.sh --firmware dmis31-robot-dialogue-ota
python3 -B scripts/package_dmis31.py --build build/dmis31/robot-dialogue-ota \
    --key "$TRUSTED_PUBLIC_KEY" --out "$NEW_RELEASE_DIRECTORY"
```

- The session worker exclusively owns WSS. The [signed dialogue preset](../apps/device_runtime/profiles/robot-dialogue-ota/profile.conf) selects a 60-second poll interval. The first check requires 60 uninterrupted seconds muted. The later of the idle deadline and the next poll deadline wins. A pending voice request takes priority, an in-progress transfer is cancellable before commit and an offline board skips the check. Older images using the 1800-second Kconfig default keep their schedule until they install the new preset. Publishing a signed image cannot wake an offline board or shorten a timer already running on it.
- Use `dmi.update.v1` and `X-DMI-Image-Version` over verified WSS. A 36-byte zero packet means no newer image. Otherwise expect a four-byte big-endian length and a 32-byte SHA-256 followed by binary image fragments. Enforce a packet deadline and a total transfer deadline. Check version before the first write and verify the read-back digest, target and version before requesting a test boot. Do not reapply the same bytes left in the inactive slot by a revert.
- A trial needs a configured codec, I2S TX and RX, a display and a successful output cue. The muted check validates an authorized HELLO and its epoch without START or microphone reads. A user-initiated session can still confirm on first capture. Failure to confirm by the trial deadline requests reset when the boot pin is released. A muted check cannot prove acoustic input, speaker loudness or caption timing on real hardware.
- The build runs [the version check](../scripts/verify_runtime_version.py) after signature verification. It resolves the generated dialogue header before comparing the advertised string, numeric components and signed version. A missing override stops the build.
- Run [version checks](../tests/test_runtime_version.py), [idle scheduling](../tests/test_idle_update.py), the native recovery test below and the paired service tests before enabling delivery. The automatic route and private manual distribution are distinct. Only a separately approved release belongs on an operator volume.

### <a id="discovery-refresh"></a>Unanswered discovery on an active link

The signed dialogue profile enables `CONFIG_DMIS31_DISCOVERY_REFRESH`.
Before the first lease the session task watches continuous SELECTING at
100 Mb/s, with carrier and the interface up. The policy requires another
UDP transmission and additional ingress bytes during the observation
window. Its default is 30 seconds, set by `CONFIG_DMIS31_DISCOVERY_REFRESH_MS`.
The window must be shorter than the trial deadline. A lost link or a failed
PHY state read cancels the window. Any matching BOOTREPLY header or DHCP
transaction suppresses the restart for the rest of this boot.

The MII driver checks auto-negotiation, current speed and the pending
request under the monitor lock. It changes only the restart bit in BMCR.
The monitor republishes carrier even if the negotiated speed is unchanged.
The resulting carrier drop does not count towards the 10BASE-T fallback.
Lock contention defers the attempt. Register errors consume it. At most one
restart is issued per boot. `N1` indicates the write succeeded, not a lease.
No network settings are persisted. An older image waiting for DHCP must
first get online to download a release that includes this policy.

### <a id="standby-wss"></a>Automatic update from idle through confirmation

The first authenticated check receives an empty update header. Only the next check receives the new image. The quiet delay before retry is the greater of the resolved poll and idle intervals. The simulated client must reach a test swap without input and without invoking capture or microphone level adjustment. Both poll and idle durations are included in the result.

Run `python3 -B apps/device_runtime/tests/host/robot/recovery/standby.py` in the west environment after building the automatic dialogue target. The check needs OpenSSL, imgtool and Python with cryptography and websockets.asyncio. It uses a temporary directory outside Git and accepts no real user profile, endpoint or signing key.

The [fixture](../apps/device_runtime/tests/host/robot/recovery/standby.py) signs the compiled payload twice with an ephemeral test key. The second header advances the test patch version only. The simulator consumes an isolated S31P record and a temporary TLS root. A server bound to loopback checks the scoped update grant, path, installed version and voice credential. The client runs the actual companion scheduler, Zephyr TLS and WebSocket code, writer and HELLO parser. The host supplies TCP, the emulated RTC, display and codec readiness. Its simulated clock runs four times faster than wall time. The fixture sends no button input. A microphone call, speaker stream or application message from the muted client fails the run.

Restore the same pending flash for two trials. An invalid zero epoch must let the trial deadline expire and MCUboot select the previous image. A valid HELLO must confirm the new slot across a subsequent boot. Both checks guard the bytes outside the slots. This tests host code paths and image selection. Physical flash, Ethernet, audio and the RISC-V application still require a board observation.

### Native recovery test

After all seven OTA builds, run `python -B apps/device_runtime/tests/host/robot/recovery/run.py` from `firmware/` in the west environment on Linux x86-64. Use a temporary directory outside Git. The test creates and discards its own RSA key and re-signs each compiled payload with a baseline and a higher **test header**. It never updates the release directory or connects to a device.

The test compiles the actual Zephyr writer and pinned MCUboot for `native_sim/native/64`. It feeds the writer a file instead of a socket, replaces the CPU jump with an image selection check and interrupts flash writes at predefined points. The simulator shares the target partition include. Each process checks both non-slot guard regions. The cases cover size, EOF, digest, version, protected target, cancellation, bad signature, pending updates, confirmation and interrupted moves in both directions. An interrupted process preserves its flash image for the next boot.

The test checks image selection and byte integrity. It does not execute RISC-V instructions, measure physical flash, model partial sector erase, or exercise the microphone-based health check. A reset on the board is still required to verify electrical recovery.

**Hardware gate.** Identify the physical board and panel, verify straps and power, inspect the live partition map, and create a separately verified backup with approval before any write. Do not overwrite custom storage with this layout. Trial verification must cover a successful update, a rejected image and a reset before confirmation. Restore only the authenticated backup for that exact board under operator control.

## Interaction v2 on S31

An authenticated device can request `X-DMI-Interaction: 2` on the existing voice socket. Empty HELLO keeps the R1 five-byte START and wire range. A valid 21-byte HELLO supplies the session display settings. Echo its last four bytes unchanged after START. Reject malformed payloads before playback. A receipt confirms a revision, never a physical display measurement.

The playback cursor drives the pose and optional, centered assistant caption. User transcripts are never painted. Clear queued work on cancellation and reset session overrides when the socket closes. Reconnect to pick up a changed profile. To roll back, restore the approved profile or serve R1, then reconnect at a turn boundary. Never replay old microphone data.

The generated `IX_REQUEST` also requests `{"captionsMode":"ai"}` in the single `X-DMI-Interaction-Options` header. This is an upper bound for this connection. An administrator can still turn captions off. The server verifies the authenticated lease before reading the options. It rejects invalid or duplicate options and never accepts profile, family, application or billing identifiers in this header. The host test reads the actual HELLO values and the acknowledged revision at START over an isolated loopback connection.

Keep `apps/device_runtime/include/face/lcd/interaction.g.h` in this repository. Regenerate from the ecosystem with `python3 -B tools/sync_interaction.py --s31` and verify with `--check --s31`. Building this firmware does not require a sibling source checkout. Native simulation, lab builds and test signing do not certify a board, production signing key, microphone or physical speaker.

The host-only LVGL check `bash apps/device_runtime/tests/host/robot/lcd.sh` compares the pixels above the caption area for every pair of poses, separately for each tint and panel. Its temporary frame history is allocated only in the PC test. The exported `poses.rgb565` contains the first tint in pose order.

## <a id="board-ethernet"></a>Isolated Ethernet measurement

Use this direct-boot image only for a supervised measurement with an available
USB ROM port and a prepared matching return image. The panel stays dark.
The source allowlist excludes display, microphone, speaker, model, HTTP,
WebSocket and update code. The [network configuration](../apps/device_runtime/config/robot_tls.conf)
is shared with [button turns](#turns-internet). DHCP, the provisioned host,
CA, SNI and mandatory peer verification stay in effect.

```bash
bash scripts/build_target.sh --firmware dmis31-board-ethernet
python -B scripts/check_dmis31.py --ethernet
```

By default this builds a disarmed image. For a measurement, supply
`DMIS31_ETHERNET_CONFIG` outside Git with owner-only mode 600, using the
existing private profile and separate verified UTC offsets. Select USB_CLOCK,
LINK_CHECK, DHCP_RETRY and RX_SNAPSHOT with the `CONFIG_DMIS31_` prefix.
The static IPv4 value must be empty. Optional LINK_RETRY_10M, LAN, RX and SNAP
policies follow [Kconfig](../apps/device_runtime/config/Kconfig.policy).
The final sample must precede RX_SECONDS. No profile file or token enters the
image. A valid one-use clock record must be consumed before sampling or dialing.

1. Check chip, full previous contents and scratch reservation. Flash only
   the intended image and UTC sector. Verify before resetting.
2. Wait through RX_SECONDS and the configured DNS and socket deadlines.
   The first preferred address triggers a DNS lookup and an empty TCP
   connection, then a separate authenticated TLS connection to that endpoint.
   No application data is sent. Use the ROM port again to read the verified
   scratch sector. Never start a new flash blindly after a lost connection.
3. Run `python -B scripts/read_rx_trace.py --sector "$SECTOR"` on the one
   sector. S31N v1 at byte 64 records the furthest successful step (0 ready,
   1 preferred IPv4, 2 DNS, 3 TCP, 4 TLS), signed error, monotonic timestamps,
   link mode, DHCP state, UDP counters, frame and CRC totals and five final
   Clause 22 register reads. Read BMCR, BMSR twice, ANAR and ANLPAR only
   after measurement so latched losses remain visible to the normal poller.
   The existing per-interval records start at page one. No S31N record means
   no conclusive result. Missing interval records can also mean early DHCP.
   The optional S31E v1 record occupies bytes 160–251 of the same page.
   The writer checks that the range is erased, includes a CRC and reads
   the result back. Missing S31E means no MAC evidence. Preserve a valid
   earlier S31N result in that case. A damaged extension fails validation.
   Per-interval samples still begin at byte 256.

   * Read PHY IDs before interpreting vendor-specific bits. Compare the
     [RTL8201 identifiers and link mode](https://github.com/espressif/esp-eth-drivers/blob/97a8b6d5070313f191069e6f9eb72d8c74b9f2ea/rtl8201/src/esp_eth_phy_rtl8201.c)
     only on a positive match. The probe does not change PHY registers.
   * Compare MAC RX enable, speed and duplex with the negotiated mode.
     Record the PHY interface, RMII clock source, pad gate, divider, broadcast
     filter and checksum settings. Expected divider values follow the
     [Espressif EMAC implementation](https://github.com/espressif/esp-idf/blob/8b02bb0caf82d78220da9e776d8fba8aa391f375/components/esp_eth/src/mac/esp_eth_mac_esp.c).
     Registers cannot verify clock quality. Take a single final read of the
     read-to-clear DMA missed frame and FIFO overflow counters and their wrap bits.
   * The RX callback counts broadcast, other multicast, ARP, IPv4, tagged frames
     and tagged BOOTREPLY headers matching the device, including nested VLAN
     headers. Categories can overlap. The maximum inspected header length
     can be smaller than a frame. No payload, MAC address or IP is retained.
     Compare a transaction at the robot's switch port in both directions
     with [the offline capture reader](#dhcp-observation) before assigning
     a failure to a component.
4. Verify both regions outside the scratch sector, record checksums and all
   unused bytes. Restore the spent scratch image, verify the full baseline,
   then return to the approved voice build. Confirm the profile still matches
   and use the physical button for a two-turn test.

For a previously patched workspace follow the [MII migration](../patches/zephyr/README.md).
An IP lease alone does not establish TLS. Success at TLS does not demonstrate
a working microphone, session, subtitle, or speaker.

## <a id="board-diagnostics"></a>Read-only board diagnostics

Build on the PC with the pinned SDK. This direct-boot image is ineligible for OTA. It shares a flash address with the bootloader. Building, inspecting or distributing the source never authorizes writing the device.

```bash
source ../.venv/bin/activate
bash scripts/build_target.sh --firmware dmis31-board-diagnostics
python -B scripts/check_dmis31.py --diagnostics
python -B -m esptool --chip esp32s31 image-info build/dmis31/board-diagnostics/zephyr/zephyr.bin
bash apps/device_runtime/tests/host/robot/diagnostics.sh "$(mktemp -d)"
```

- With no override, use DHCP and the first storage sector. An optional owner-only file outside the checkout (mode 0600) selected by `DMIS31_DIAGNOSTIC_CONFIG` may supply `CONFIG_DMIS31_LAB_PROFILE_OFFSET` (hex, aligned 4096-byte sector in storage) and `CONFIG_DMIS31_LAB_IPV4` (quoted private /24 host address, or empty for DHCP). Reserve static addresses before device use. Invalid fields, duplicate keys, misalignment, public and network addresses fail closed. Never put a profile, identifier, secret or certificate in this file.
- The diagnostic profile's [settings](../apps/device_runtime/profiles/board-diagnostics/diagnostics.json) control observation intervals in milliseconds, brightness, panel layout, colors and ASCII operator labels. The [validator](../scripts/diagnostic_layout.py) enforces ranges and required keys. The refresh interval uses the [shared LCD layout](../apps/device_runtime/assets/lcd/layout.json). Rebuild to apply changes. Unset the override and rebuild to restore defaults.
- If separately installed, Ethernet requests an address independently from storage and RTC. Static IPv4 requires ARP conflict detection. DHCP can send local discovery packets. A preferred address does not demonstrate Internet or server access. The other checks inspect the profile structure and CRC, read the clock without setting it, and parse the CA's DER, basic constraint and validity window against that clock. Missing time prevents a validity verdict. No remote TLS, account or token validation occurs.
- The five states appear on the LCD and as UART status at boot, on change and periodically. Only the status and address mode are printed. The diagnostic target excludes touch, shell, session, audio sources, microphone capture, local wake, Wi-Fi, TCP, flash updates and provisioning. The post-build audit checks the resolved device tree, configuration, source list, linked driver tables and banner. The memory-display example uses synthetic clock loss. A successful PC test is not a board measurement.

## <a id="robot-turns"></a>Button-controlled alternating audio

The optional `dmis31-robot-turns` direct-boot target reuses the ES8311 path from Mầm & Mít revision `ce3fc00`. Use the registered builder and [profile](../apps/device_runtime/profiles/robot-turns/profile.conf). Its owned sources and dependencies live inside the pinned S31 workspace. There is no runtime dependency on a sibling checkout.

```bash
source ../.venv/bin/activate
bash scripts/build_target.sh --firmware dmis31-robot-turns
python -B scripts/check_dmis31.py --turns
python -B apps/device_runtime/tests/host/robot/run.py
python -B apps/device_runtime/tests/host/robot/session/run.py
```

- The board overlay selects GPIO61 after boot, no touch, no power-on microphone warmup or automatic wake listener. This is a voice-capable build, separate from the microphone-free diagnostic target. Firmware build and host tests do not authorize device operation. Use the approved network, clock and WSS profile for this unit. The default build uses DHCP and the standard storage offset. The image contains no device token.
- The [stream adapter](../apps/device_runtime/src/audio/turn_stream.c) runs `hw_mic_stream` while listening. The amplifier stays off. The [capture policy](#audio-period) selects how the driver supplies the clock. On endpoint, the worker finishes RX before any playback. A reply starts `hw_spk_stream` in TX-only mode. Each validated frame passes its cue and expression to the display once. Two 10 ms blocks consume a 20 ms mono frame. A temporary queue gap inserts silence. DONE closes playback only after the last samples and hardware drain. Another capture requires the server to allow a next turn. Disconnect, mute or queue failure ends the current stream. A long press can explicitly request local wake mode.
- The transport remains DMI WSS and Opus. The legacy LAN WebSocket implementation is not linked. Speech interruption is unavailable during TX. The default `dmis31-robot-companion` retains simultaneous RX/TX and interruption. Selecting that profile and rebuilding restores the original mode. The catalog does not allow a signed turns variant.
- [Native simulation](../apps/device_runtime/tests/host/robot/session/run.py) runs the application threads with simulated I2S, WSS and display boundaries. Both modes cover playback, cues, mute, session expiry and reconnect. The duplex mode also covers voice interruption and cancel denial. PC results do not qualify microphone sensitivity, amplifier output, acoustic feedback or physical button behavior.

### <a id="turns-lan"></a>Use a verified pairing on a private LAN

For an authorized unit that already boots directly, inspect the partition layout, verify the full recovery image against flash and check that the S31P sector belongs to this board. Reuse the paired grant only after checking its digest, certificate, LAN host and tenant. Never write a direct-boot image over MCUboot or put a credential in Kconfig.

Set `DMIS31_TURNS_CONFIG` to the path of an owner-only file (mode 0600) outside Git. Each line must be a single assignment. The [validator](../scripts/diagnostic_config.py) accepts these optional fields only.

| Field | Value |
| --- | --- |
| `CONFIG_DMIS31_LAB_PROFILE_OFFSET` | Aligned hexadecimal offset within the storage partition. Match the existing S31P record. |
| `CONFIG_DMIS31_LAB_IPV4` | Quoted host address on the same private /24 as the listener, or an empty quoted string for DHCP. Static addresses need a reservation and address conflict detection. |
| `CONFIG_DMIS31_VOICE_IDLE_SECONDS` | Integer from 1 to 900 seconds. The button can stop a session earlier. |
| `CONFIG_DMIS31_USB_CLOCK` | Optional `y` for a local ROM handoff on an authorized direct-boot unit. Defaults off. |
| `CONFIG_DMIS31_USB_CLOCK_OFFSET` | Required with USB clock. Aligned nonzero hexadecimal offset within storage, in a separate sector from S31P. |
| `CONFIG_DMIS31_LINK_CHECK` | Optional `y`, off by default. Requires USB clock and excludes the UDP telemetry service. Probe the S31P TLS host while muted. |
| `CONFIG_DMIS31_LINK_RETRY_10M` | Optional `y`, off by default. Requires the link check and DHCP. Advertise 10BASE-T on repeated 100BASE-T loss before the first lease. |
| `CONFIG_DMIS31_DHCP_RETRY` | Optional `y`, off by default. Requires the link check and DHCP. Request broadcast replies on retry and display local counters. |
| `CONFIG_DMIS31_RX_SW_CHECKSUM` | Optional `y` with DHCP diagnostics. Default off. Compare software validation to the hardware pre-DMA filter. |
| `CONFIG_DMIS31_USB_TRACE` | Optional `y`, off by default. Requires DHCP diagnostics. Read local counters over the dedicated high-speed USB OTG port during a supervised test. |
| `CONFIG_DMIS31_RX_PEER` | Optional unicast MAC as a quoted string of twelve hex digits in a private direct-boot configuration. Empty by default. Enables [descriptor counters](#rx-trace) during one supervised boot. Keep the build and override private. |
| `CONFIG_DMIS31_RX_SNAPSHOT` | Optional offline capture in the consumed clock scratch sector on the verified direct-boot target. Cannot be combined with a local receiver or CDC. Off by default. |
| `CONFIG_DMIS31_LAB_COUNTERS_UNTIL` | Optional UTC expiry in seconds. Requires the clock option and static private IPv4. Only event counts go to the paired address for up to ten minutes after boot, within the last twenty minutes before expiry. |

Run the registered build above. The builder checks the resolved Zephyr configuration against the requested address, offset and idle override, and rejects the variable on other profiles. Run `python -B -m unittest discover -s tests -p test_turns_network.py` to exercise these boundaries. Unset the variable and rebuild to restore default networking. The resulting binary can contain the LAN address. Keep it outside source control.

#### <a id="turns-internet"></a>Check the paired Internet endpoint

On a direct-boot unit use an empty quoted IPv4 override, a separately provisioned
S31P hostname, port, device grant and DER trust root. A private grant cannot
activate public access. Do not embed a host, address, password or grant in the
image. Select the profile and clock sectors independently. Verify the whole
device before any write and keep the pairing sector unchanged on upgrades.
Use the USB handoff below. A build, reset or successful probe never pairs a unit.

The optional boot check runs on the network thread. It waits for carrier and
the initial address, resolves IPv4 records and tries each with a new socket
and the same TLS hostname and required certificate verification. No HTTP,
credential or audio is sent during this check. TLS OK lasts two seconds.
The short button press still controls voice. Only after a valid WSS upgrade,
Opus negotiation and HELLO can an interactive turn proceed.

| LCD | Meaning and next check |
| --- | --- |
| NO IF, ETH INIT, PHY INIT, PHY READ | Check interface selection, MAC and RTL8201F readiness before troubleshooting DHCP. |
| LAN, CARRIER, IF DOWN | Check physical negotiation, carrier propagation and administrative state. The next line shows uptime in seconds, speed in Mbit/s and sampled drops since boot. A drop is a speed transition from nonzero to zero. |
| DHCP, ADDRESS | Wait for a preferred lease or the private static address. A lit port LED does not establish a lease. |
| IF WAIT, DHCP OFF, DHCP INIT | Check operational state, client start and the initial delay respectively. |
| DISCOVER, REQUEST | The client is selecting an offer or requesting an address from the chosen server. |
| IP CHECK, DECLINE | Check whether the bound address becomes preferred or conflict detection rejected it. |
| DNS, SOCKET, TLS SETUP, CONNECT | Resolve names, check socket limits, TLS settings, gateway, clock and certificate chain. CONNECT covers both TCP and TLS. |
| WSS, HTTP, PROTOCOL, OPUS, HELLO | Check the upgrade, status, negotiated subprotocol, decoder and session greeting. |
| SPEAKER, PLAY | Listen cue or reply playback failed. Read the signed error number. |
| MIC INIT, I2S DROP, I2S PRIME, I2S START, I2S CLOCK, CODEC | Audio readiness, reset, TX priming, clock start, clock settling or codec open. |
| WARM TX, MIC TX | Feeding a silent playback block to clock a microphone period. Only possible with the shared DMA path. Check the deployed version first. |
| WARM RX, MIC RX, MIC QUEUE | Reading the microphone during warm-up or capture, then handoff to the network. A number is the local error code. |
| AUDIO, STREAM, REPLY | Other audio worker failure, packet flow or response failure. |

`CONFIG_DMIS31_DHCP_RETRY=y` requires the private boot check and DHCP.
The first DISCOVER requests unicast delivery. Retries alternate broadcast
and unicast. A selecting REQUEST asks for broadcast first, then alternates.
The client still accepts both kinds of replies and pads all but the first
DISCOVER to 300 BOOTP bytes during selection. Carrier loss in SELECTING
or REQUESTING starts a new transaction on the next link. Lost replies on
an uninterrupted link retain the transaction ID and standard backoff.
Saturation starts a fresh exchange. Renewing and rebinding are unchanged.
Apply the [complete patch stack](../patches/zephyr/README.md).

### <a id="rx-guard"></a>CRC-only link recovery

The signed dialogue profile uses `CONFIG_DMIS31_RMII_RECOVERY=y` alongside
link recovery and DHCP retry. The direct-boot voice profile can opt in.
The driver starts DMA after the first speed selection and pauses the
receiver while the negotiated mode changes. Ethernet FCS errors always
discard the frame. Only aggregate counts enter the pre-lease policy.
An active 10 Mb/s link with a consecutive window of CRC failures and
zero clean frames qualifies for a bounded receive timing trial.
A slow server, silence or a good link cannot trigger it.

The H1 board must use RMII and an external reference. Verify the RTL8201F
revision before selecting page 7. Change only the receive field of register
16 under the PHY monitor lock. Verify each write and return to page zero.
See the [Realtek RMII timing specification](https://atta.szlcsc.com/upload/public/pdf/source/20230111/0A7B8DFCF34CFC72D8D907AFD3A59BDF.pdf#page=58).
The original setting is tried first. The [policy](../apps/device_runtime/config/Kconfig.policy)
limits the observation period, minimum frame count and total time.
A full clean window or a preferred address ends the trial. Exhaustion,
silence after an adjustment, loss of carrier or timeout without a clean
window calls for restoring the original setting. A bus failure can prevent
restoration. A hardware reset reinitializes the PHY. No offset is persisted.
Other images and the one-shot USB measurement keep this feature disabled.

To reproduce address acquisition on a workstation, activate the board
venv, set `ZEPHYR_BASE` to the pinned workspace Zephyr directory and run
these commands from the firmware directory.

```sh
ZEPHYR_TOOLCHAIN_VARIANT=host west build -b native_sim/native/64 --no-sysbuild \
  -d build/dmis31-host/dhcp tests/dhcp_acquisition
build/dmis31-host/dhcp/zephyr/zephyr.exe
python3 -B -m unittest discover -s tests -p 'test_*.py'
```

This test uses a memory-only Ethernet interface, the real patched Zephyr
client, 590-byte server replies, IPv4 and UDP checksums and address
conflict detection. Test fixtures use TEST-NET-1. No host TAP is created.
A simulated lease cannot qualify the physical RMII path.

[Network access](../apps/device_runtime/src/network/network_access.c)
owns carrier, address acquisition and pre-lease observations for the probe
and voice builds. TLS and WebSocket setup remain in
[voice_link.c](../apps/device_runtime/src/network/voice_link.c).
The builds and native test share [robot_dhcp.conf](../apps/device_runtime/config/robot_dhcp.conf).
Keep interface names enabled when DHCP installs interface-bound resolvers.
With names disabled the resolver cannot bind its socket and Zephyr can
discard an otherwise matching OFFER before sending REQUEST. The compiler
and resolved-config check both reject this combination.

The eight acquisition scenarios cover unicast, loss, invalid checksums
and transactions, carrier changes, no DNS, excess servers and a broadcast
OFFER with two DNS servers and opaque option 125. Check the assigned address,
resolver interface, server addresses and open sockets. Do not use an IP
literal or skip peer verification to mask a resolver failure.

Use a private build override to set `CONFIG_DMIS31_STATUS_LABEL`
(1–10 letters, digits, underscores or hyphens), button hold thresholds,
polling periods, tones, queue depths and reconnect delays. Units, bounds
and defaults live in [Kconfig.policy](../apps/device_runtime/config/Kconfig.policy).
The lesson threshold must precede the extended action, and the first delay
cannot exceed the retry ceiling. The [validator](../scripts/diagnostic_config.py)
rejects ignored overrides, inconsistent timings and attempts to override the
signed boot deadline in a direct build. Rebuild before examining the effective
Zephyr configuration. Pairing data and endpoint selection stay in the device
profile outside the image.

While waiting for an address the LCD shows speed and duplex (F or H),
sampled link losses and cumulative counts. These are observations only.

| Field | Meaning |
| --- | --- |
| T, R, E | UDP packets submitted, delivered successfully to a receiver and rejected during UDP validation respectively. A DHCP rejection by the client need not increase R or E. |
| B, S | Interface bytes entering the stack and passed to a successful transmit path, low 32 bits. Includes unrelated traffic. Neither proves wire delivery. |
| C, A | With receive recovery enabled, replace S with the CRC error count and the number of volatile timing trials. Counters stop when monitoring ends. |
| H | Candidate untagged Ethernet BOOTREPLY headers for this client before L2 processing. The first buffer must contain the complete client address. No checksum or option validation at this point. |
| X | Replies that reached the DHCP client and matched the operation, transaction and client address. A match can still fail length, state, options or lease validation. |

H and X stop at the first preferred address. If B grows but H stays zero,
check whether a discover and its reply are both visible on the same LAN.
If H grows without X, inspect IP and UDP validation and the transaction.
If X grows without a lease, check options, REQUEST, ACK and conflicts.
If DISCOVER persists with T increasing and B still zero, verify the cable
and switch port on the same LAN first. A missing offer alone cannot explain
whether the interface received any other traffic. Check for increasing B
before attributing this to the DHCP server. If the board has a preferred
address, check DNS, TLS and the session in that order. Pairing is separate.

#### <a id="dhcp-observation"></a>Compare the board with an Ethernet observation

For an authorized capture at the robot's port, use one bidirectional mirror
or tap and one boot per little-endian pcapng file. Limit the observation to
DHCP, with full packet lengths. Feed the provisioned Ethernet MAC (six
octets, optionally separated by hyphens or colons) on stdin. Keep the
capture and identity outside Git. Delete temporary captures after counting.

```bash
python3 -B scripts/read_rx_trace.py --dhcp "$CAPTURE" < "$PRIVATE_BOARD_MAC_FILE"
```

The [offline reader](../scripts/read_rx_trace.py) parses Ethernet Enhanced
Packet Blocks, IPv4 and unfragmented UDP. It counts DHCP option 53 in the
primary options area, checks server checksums, and distinguishes DISCOVER
from REQUEST. Only replies for this client with a matching earlier transaction
increment `offer_after_discover` or `ack_after_request`. These are packet
counts, including retransmissions. Tagged replies may be visible here while
the untagged header counter H stays at zero. A capture on an unrelated
port can miss frames. Even a matched ACK is not proof of address assignment
or a working TLS session. Compare with the board in the same time window.
Run `python3 -B -m unittest discover -s tests -p test_lease_capture.py` for
offline checks on two synthetic clients.

The optional 10BASE-T retry is limited to a single boot check. After two
sampled 100BASE-T losses it requests 10BASE-T full and half duplex with
auto-negotiation enabled. When still down after 20 seconds it restores the
normal 10/100 advertisement once. A stable slow DHCP response alone cannot
trigger the retry. Reset restores board defaults. Nothing reconfigures the
switch or writes the speed to flash. Test with `python -B -m unittest discover
-s tests` in this repository after applying the pinned workspace patches.

For a controlled comparison, add only `CONFIG_DMIS31_RX_SW_CHECKSUM=y`
to the private DHCP retry configuration. Confirm that the resolved configuration
differs only by this flag. This switches receive checksum validation from the
pre-DMA hardware filter to Zephyr. The Ethernet descriptor error gate and
mandatory IPv4, UDP and TCP checks remain active. Use H and X to record
whether the same client receives a reply and the DHCP state machine sees it.
A matching OFFER on a separate observation port is insufficient. Require a
lease and verified TLS on the board before starting a voice test. Remove the
flag to restore the HAL default.

Leave the negotiated duplex mode alone while the carrier is up. DHCP silence
does not signal a duplex fault. In one supervised run, the old half-only
trial coincided with CRC errors on every one of the next 207 frames measured
between seconds 62 and 77. That run also lacked a matching offer before the
trial. The [carrier regression test](../tests/test_lease_probe.py) replays the
two link losses and waits beyond the old retry window. Never disable receive
validation or invent an address to get past DISCOVER.

Select a panel clock independently of packet tracing by setting
`DMIS31_DIAGNOSTIC_SPI_HZ` for a private robot-turns build. The builder
checks the ceiling in the [board overlay](../apps/device_runtime/boards/st7796s.overlay).
Unset it to return to the board profile. A snapshot build also selects the
[slower overlay](../apps/device_runtime/boards/robot_panel_diagnostic.overlay)
by default. Check the generated devicetree before installing.

### <a id="rx-trace"></a>Observe failed DHCP acquisition on the board

Apply the complete [Zephyr stack](../patches/zephyr/README.md) in order. The direct-boot configuration
selects a single output. Keep addresses, flash records, target identifiers
and credentials outside source control. Keep shipping and OTA builds free
of these diagnostics. Verify the installed image separately and collect
runtime evidence after reset.

**Offline USB readback.** Use `CONFIG_DMIS31_RX_SNAPSHOT=y` only after
verifying the entire scratch sector is free, separate from the profile
and reserved for the one-use clock. The firmware never erases a sector.
The first 16 bytes remain the consumed clock record. Each measurement
uses the first 92 bytes of a fresh 256-byte page starting at page 1.
The 88-byte v1 counter record is followed by a big-endian CRC32. Stop
on a dirty slot, failed readback, preferred IP, sample limit or expiry.
There is no microphone activation or packet payload in this record.

Keep the matching baseline outside Git. Once the configured window has
elapsed, enter the ROM loader on the same verified USB-OTG device. Check
the chip, flash capacity and both regions outside the scratch sector
against the expected build and profile before reading the sector. Obtain
the exact sector offset with `scripts/dmis31_clock.py` from the build.
Use `python -B scripts/read_rx_trace.py --sector <private-sector-file>`
or its `sector_snapshots` function on a verified in-memory read. This
decoder performs no writes. If the baseline, record layout or CRC differs,
stop. After reading valid samples, the supervised flasher can return only
this sector to its original spent-clock state, verify all flash against
the baseline and reset. Never guess an address or erase a profile.

**Network observer.** Use the verified local Ethernet
adapter of the service computer on the same switch. A fresh validated USB
clock record enables the observer for this boot. Without that record no
diagnostic frame is sent. The observer ends at first preferred IP or
300 seconds of uptime. A restart without a new clock record leaves it off.
No new IP, bridge, receive listener, flash sector or router change is needed.

The Ethernet driver samples the last DMA descriptor status before discarding
errors. During the window it lets the hardware pass faulty frames to the
driver for counting. The normal error rejection still applies. Each report
is one local unicast Ethernet frame (experimental type 0x88B5) at most once
every four seconds. Only the link headers contain the endpoint addresses.
The payload has a four-byte S31 version marker and 21 unsigned counters or
status numbers in network order. It contains no packet content, transaction
IDs, voice, text, application credentials or user identifiers. Local counters
are diagnostic hints and never authorize access or change lease validation.

Filter PktMon on the verified S31 MAC and this EtherType. Convert to
little-endian Ethernet pcapng and run [read_rx_trace.py](../scripts/read_rx_trace.py)
with the capture path and two space-separated MACs (board, computer) on
standard input. Inspect dropped packets separately if needed. Remove temporary
captures at the end. The parser only outputs numbers for the expected pair.
Use [test_lease_probe.py](../tests/test_lease_probe.py) to check the decoder.

Compare increments over the same interval. A simultaneous rise of `bad_reply`
and `crc` is evidence of receive corruption. A rise of `good_reply` without
`header` localizes a loss between DMA and the network thread. For `header`
without `match`, check IPv4, UDP and client validation. A zero count alone
cannot distinguish a missing packet, an unreadable header or a hardware drop.
The trace's own packets increase transmit bytes. A quiet desktop capture
alone cannot diagnose the board. Verify normal operation again with the
observer off.

**Configuration.** The timing examples above are the defaults. Use
[Kconfig.policy](../apps/device_runtime/config/Kconfig.policy) to select
link recovery thresholds, reconnect and handshake deadlines, send timeout,
answer and idle limits, offline volume steps, cue frequencies and durations,
measurement window, sample count and enrollment limits. Session backoff
cannot start above its configured ceiling. The optional private counter port
and shorter time windows require a paired private LAN and an explicit expiry.
They cannot turn on counters in a public DHCP build. Private direct-boot overrides
are range checked against the same Kconfig definitions and the resolved build.
The [diagnostic overlay](../apps/device_runtime/boards/robot_panel_diagnostic.overlay)
defaults to 4 MHz. The builder accepts `DMIS31_DIAGNOSTIC_SPI_HZ` for
this overlay only. Compare the effective panel clock in zephyr.dts with
the requested value. Keep the production panel overlay unchanged.

Local onboarding strings and the caption for the bundled recording are
in [locales/Kconfig](../apps/device_runtime/locales/Kconfig). Select the
matching `CONFIG_DMIS31_WAKE_ASSET` stem for local wake builds. The
bundled example model remains the only verified input asset. Changing
a prompt does not train a detector or synthesize a new recording.

USB trace is a direct-boot development option only. It uses a dedicated OTG
CDC port, never the USB-JTAG pins used for I2S. Open the verified S31
diagnostics port with DTR. The firmware sends one line per second with
the last connection stage followed by M (mode, zero means muted), K (short
presses), W (upgrades), H (HELLO), F (captured blocks), P (complete output frames released in turn audio from 1.0.29,
dequeued frames on earlier versions and in duplex), C (caption count) and E (audio stream errors). The earlier H on
the network line counts reply headers. These totals cannot confirm sound
at the speaker. No command channel, microphone samples, captions or keys
are sent over USB. The regular firmware leaves this function disabled.

#### Check the display after enabling it

On the ST7796S the first frame is redrawn after display enable. The face uses the native LVGL image widget backed by PSRAM. Subsequent updates invalidate only the changed regions. On a USB-clock build with counters enabled the last number of each report counts non-black pixels submitted to the driver during that first redraw. It does not measure light on the panel. Confirm the visible face and captions separately. The [host test](../apps/device_runtime/tests/host/robot/lcd.sh) compares the 480 × 320 full-buffer gallery with the RGB565 byte-swapped partial-buffer gallery.

#### Recover the clock after power loss

The Ethernet interface can obtain an address even when the RTC needs attention. A ping alone cannot establish readiness. With the clock option enabled the screen can report PROFILE, LAN, RTC, UTC, UTC SLOT, UTC DATE, RTC WRITE or TLS. Check the paired sector, address, clock device, missing time, token consumption, date range, clock readback or trust setup respectively. No voice session starts if initialization fails.

Use [handoff](../scripts/dmis31_clock.py) immediately after full flash verification on the same ESP32-S31 ROM connection. Pass the matching Zephyr build directory, the verified S31P record and the entire verified image. The operator must reserve a dedicated erased 4 KiB sector. The tool checks that the selected storage sector is empty and disjoint from S31P. A synchronized Linux host writes one 16-byte UTC marker, verifies the full sector and must immediately issue a watchdog reset with BOOT released. Do not queue this operation for a later boot. An interrupted reset can leave a stale marker. Recheck the actual sector and re-provision it before the next boot if interrupted. The physical USB operator is trusted. Checksums detect accidental mixups.

The [reader](../apps/device_runtime/include/network/usb_clock.h) checks the marker and the pairing checksum. Firmware consumes the marker by clearing those 16 bytes and verifying zeros before setting PCF8563. The rest of the sector stays erased. A valid RTC is never overwritten. Only `-ENODATA` triggers a clock update. Readback must be within two seconds of the supplied UTC. An I2C error still blocks voice and TLS verification remains mandatory. Check backup power before unattended use. On a new time loss, account for the consumed marker when verifying the recovery image. Only the dedicated scratch sector may be reclaimed after verification. Never erase the storage partition.

For an approved test, keep power stable and verify the full expected flash including the preserved pairing sector after programming. Boot with GPIO61 released. A low tone indicates the local profile and clock were accepted. Press and release BOOT once to request the authenticated connection. A higher tone signals a valid HELLO before microphone capture. Verify two spoken replies on one connection and press BOOT again to stop. Record only counts and timings. If there is no low tone, check the profile, RTC and trust root. If there is no high tone, check LAN, the listener, certificate validity and authorization. On a failed write, return to the ROM loader and restore only from the verified backup for the same unit.


### <a id="audio-check"></a>Authorized one-time check after trial confirmation

Ordinary signed dialogue builds omit `DMIS31_AUDIO_CHECK_PLAN`. Polling and trial confirmation stay muted. Only when a device owner authorizes the check, set this variable to an absolute path to an owner-only JSON file in a private directory outside Git. [The generator](../scripts/dialogue_check.py) accepts a lowercase SHA-256 hex digest of the pairing token in `target`, the signed `version`, a Unix timestamp in `expires` within two hours, and a `fixtures` array of two to four synthetic PCM filenames in that directory. Each input must be signed 16-bit little-endian mono at 16 kHz, from one period up to eight seconds. Keep the plan, fixtures and generated header private. Build from a clean directory and unset the variable after building.

After a verified HELLO and a newly confirmed trial, [the controller](../apps/device_runtime/src/application/audio_check.c) checks the version-bound digest and the clock once. By default, live input only advances clip playback and signal counters. The uplink queue receives synthetic PCM or silence. The physical button cancels the run. Link loss ends it. No automatic restart occurs on a confirmed boot. The speaker test runs after the voice socket closes. The firmware compares the tone energy share to a silent baseline and discards the samples. An error or missing score leaves acoustic playback unverified.

**Live speaker to microphone test.** Only for a supervised test with explicit permission to transmit the real microphone over the paired speech service. Use a private room. Require both `DMIS31_ACOUSTIC_CHECK=1` and the private plan's `acoustic` object. Omit both for synthetic checks. A mismatch rejects the plan. Unset both build variables after signing. Supply expectations for every turn. This variant stores no prompt PCM on the robot.

- Choose a fresh `notes` matrix with a row per prompt, 5–8 distinct frequencies per row, 650–2800 Hz in 50 Hz steps, separated by at least 200 Hz. All rows have the same length and differ in at least three positions. Set `tone_frames` to 6–12 and `gap_frames` to 5–10 in units of 20 ms. Set `amplitude` to 1000–12000 PCM units for the external speaker. Choose `target_level` in 400–5000 mean absolute PCM units and `gain_limit` in 1–64. Generate external prompts with `marked_pcm` from the same validated plan.
- The [local detector](../apps/device_runtime/include/application/acoustic_gate.h) checks every tone in order over a sliding window. Only the dominant frequency can vote in a period. At least half of the interior periods of each tone must agree. The window stores bin indices and levels only. The build rejects gaps too short to drain the remaining tone, including one period for asynchronous clocks. A partial, reordered or missing tone cannot substitute for a complete sequence. The marker synchronizes playback, it cannot authorize a session. While waiting it enqueues nothing. After the last tone and settling time, only the microphone window of the prompt length plus the gap and two periods can enter the ordinary audio path. Background sound during that window can be transmitted. The rest is zero padding for endpoint detection. The next turn resets the gate after speaker drain. The single test deadline and cancellation apply even in silence.
- Use [host checks](../tests/test_audio_check.py) to exercise scope mismatch, crossed markers, delay, attenuation, bounded forwarding, cancellation and the synthetic variant. Match the numeric v2 receipt to the reviewed image digest. A playback cursor on the external speaker alone cannot establish recognition, and the final tone score cannot establish the wording of spoken replies.

The optional `expectations` array has one entry per clip. Each entry contains `input` and `output` lists of 1–16 alternative whole terms up to 128 UTF-8 bytes each. ASCII case is ignored. The device counts at most one transcript and one caption match per turn, discards the text and keeps the expected terms local. This is a fixture check. It cannot validate an arbitrary response.

When the test deliberately changes conversational intent, set the optional boolean `expect_pose_change` in the private plan. It defaults to false. The check observes the resolved pose after user preferences and never overrides it. A missing required transition or a maximum delay at or above `DMIS31_AUDIO_CHECK_DISPLAY_MS` shortens idle polling until expiry. Read those counters alongside the voice result. A completed voice session can still miss its visual deadline.

From 1.0.5 the session task reuses the authenticated HELLO and its epoch only for the authorized check. Normal trials close the socket. The scheduler closes the retained socket on cancellation and on carrier loss. During the acoustic check, the TX queue sets the pace. Read only a completed RX block, accumulate the projection independently by period, skip the settling half and require valid samples in at least a quarter of the whole window. Retry a transient I²S error within `DMIS31_CHECK_ATTEMPTS`.

The next eligible update handshake can include a numeric `X-DMI-Audio-Check` record until expiry. This is outbound telemetry only. Version 2 appends maximum caption and face delays in ms, per-turn input and response match counts, and pose changes. Delays measure the local playback callback through return from the LVGL handler. Neither panel scanout nor acoustic latency is measured. An incomplete check can temporarily shorten the idle poll interval via `DMIS31_AUDIO_CHECK_RETRY_POLL_S`. This never repeats capture or reopens the speaker. Cancellation and expiry restore the normal schedule. Run [checks for private inputs, capture isolation and tone response](../tests/test_audio_check.py) and [the idle scheduler tests](../tests/test_idle_update.py) before release.

#### <a id="audio-diagnostics"></a>Match the end of a turn on both peers

`DMIS31_MIC_GAIN_MAX` sets a ceiling on ordinary turn-taking input. The last settled RX block seeds ambient level after filtering. Apply gain only above both the ambient ratio and the minimum level capable of reaching onset. Reduce gain immediately at peaks and smooth subsequent increases. Configuration controls `MIC_GAIN_TARGET`, `MIC_NOISE_RATIO` and `MIC_GAIN_RISE` under the same prefix. Set the maximum to one for unity. The manual conversation path uses this before the speech gate. Marked checks retain their own calibration. Wake, lesson and duplex paths do not receive a second boost.

After late speaker blocks during the live 1.0.21 test, the Internet profile requests 32 periods, queues 14 before starting, and returns credit every four consumed periods. The receiver caps that interval at half the negotiated window. Verify late speaker blocks and producer scheduling gaps independently. A short answer must still drain below preroll.

In the separate duplex configuration, the audio callback supplies the previous block scaled at the codec volume and a continuity flag. Discard the echo history after a broken period or generation. Freeze filter updates during weakly correlated double-talk. Preserve the wake path when no reference is present. The OTA turn-taking profile keeps duplex disabled. A host result alone cannot certify device echo cancellation.

The signed Ethernet profile sets `DMIS31_UPLINK_FRAMES` to four. One uses the original Zephyr sender. With grouping enabled, the single socket owner writes complete, separately masked [RFC 6455 binary frames](https://www.rfc-editor.org/rfc/rfc6455.html#section-5.3) to the same authenticated TLS socket. Flush at the count limit, the time budget on a polling pass, capacity or END. Cancel and disconnect discard pending frames. A failed batch cannot be retried across sessions. The receipt counts only complete local writes. Compare with the receiver's count and END before attributing failure to recognition. With grouping enabled, flush microphone frames before PROGRESS and DRAINED. Submit each credit immediately in a single masked binary message with its own fresh mask and one contiguous buffer for TLS. Do not include credits in the microphone frame count. Keep OTA, incoming messages and WebSocket control frames on their existing paths.

The synthetic check sends a v4 numeric receipt on the next authorized idle check. The opt-in acoustic check uses v5 and keeps the first 38 fields in v4 order. Ordinary dialogue emits neither receipt. Only the network owner records the first nonzero exit. A later socket close or CANCEL cannot replace it. The audio worker alone updates microphone peak and clipping. The network owner reads them after the I/O task has stopped. No audio or error string is included.

| Appended fields in wire order | Measurement |
| --- | --- |
| `first_exit`, `exit_errno`, `peer_close` | See [check_exit](../apps/device_runtime/include/application/audio_check.h). Zero means unobserved. Store only the magnitude of an error and the two-byte status of an explicit peer close. |
| `sent_frames`, `ends_attempted`, `ends_sent` | Successful capture writes, attempted end markers and complete end writes on the session. Compare with ordered frames and accepted markers at the service. |
| `queue_high`, `write_max_ms` | Highest queue occupancy sampled after sending audio, and longest observed synchronous socket write in ms. An instantaneous peak between samples can be higher. |
| `voiced_frames`, `quiet_frames` | Last successfully written input's cumulative voiced count in its turn and trailing quiet count. |
| `mic_peak`, `cleaned_peak`, `clipped_samples` | Absolute peak and rail count at the capture boundary including the marker, and absolute peak on submitted cleaned speech. The two windows differ. These do not measure sound pressure or ADC clipping before filtering. |
| `empty_blocks`, `tx_restarts`, `longest_empty` (v4) | Split late blocks into empty 10 ms reads and recovered TX writes. Count only successful drains. Measure the longest consecutive run of empty reads in blocks. See [speaker tests](../tests/test_speaker_stats.py). |
| `ack_max_ms` (v4) | Longest synchronous progress or drained write, included in the maximum for all writes. |
| `transcript_mask`, `answer_mask` (v4) | One bit per matched turn, least significant bit first. At most four turns. An interrupted turn can have a match without a completed drain. |
| `rx_mask`, `varied_mask` (v5) | At least one actual mic period and at least one nonconstant period, respectively. A varying signal alone says nothing about speech. |
| `marker_mask`, `capture_mask` | All required slots matched, then the first permitted period passed the drain. |
| `vad_mask`, `onset_mask`, `uplink_mask` | The idle detector ran, the detector passed and a socket write carried at least one input frame. Initial START may bypass idle VAD. Only server counters prove receipt. |
| `last_prefix`, `marker_notes`, `last_loud`, `vad_required`, `last_vad_peak` | Best complete leading slots and expected slots, longest consecutive voiced run and policy threshold, and absolute peak before the idle decision. Reset each new clip after TURN_QUIET. Retain the final clip through shutdown. |

The [acceptance test](../tests/test_audio_check.py) places a wrong marker before the third clip, then supplies the right one followed by silence. The first two writes remain visible. The third idle gate runs without opening. This isolates two different causes of zero new uplink frames on the host. A v4 receipt lacks the per-clip evidence to distinguish them. A v5-capable receiver must be in place before issuing an acoustic plan. A normal signed dialogue release such as 1.0.28 cannot arm that check.

Run [receipt tests](../tests/test_audio_check.py) for cancelled, expired and failed writes. Only an active check contributes observations. A successful final tone cannot replace a missing reply.

The signed acoustic check evaluates the two halves of each microphone period independently. An unrelated transient on one half cannot hide a valid tone on the other. Reject conflicting tones and keep the original one-vote limit, cadence, full sequence and per-slot quorum. This detector has no role in ordinary voice activation. On the display path a new speech sample schedules the existing LVGL refresh timer for the current pass. Caption replacement clears the previous cue once. Verify latency again on hardware before attributing an improvement to this change.
The [warm-turn check](../tests/test_voice_policy.py) also counts the onset ring in chronological order. Builds through 1.0.19 omitted these writes from `sent_frames` on subsequent turns. Do not compensate for that omission by relaxing the server comparison.

When `first_exit` is `CHECK_GAP`, the receiver preserves the first local errno in `exit_errno`. Resolve numbers against the selected target's errno definitions. `EILSEQ` indicates a forward sequence gap, `ENOTSUP` an unnegotiated continuation, `EBADMSG` an invalid caption, `ERANGE` a cue duration outside the contract, and `ENODATA` PCM without a reply or pending cue. Invalid poses use `EINVAL` or `EDOM`, frame size errors use `EMSGSIZE`, an exhausted window uses `EOVERFLOW`, and invalid drain or premature completion uses `EIO` or `EBUSY`. Other invalid transitions retain `EPROTO`. The session rejects the same packets in all builds. Older receipts with zero errno cannot isolate a specific violation.

### <a id="audio-period"></a>Capture and display acceptance

The [signed dialogue profile](../apps/device_runtime/profiles/robot-dialogue-ota/profile.conf) controls UI polling, LVGL cadence and display worker priority. Use `DMIS31_SIGNED_SPI_HZ` at build time to select a validated lower clock for a particular panel. The board overlay owns the upper bound. Verify the resolved `mipi-max-frequency` before comparing timing runs.

The signed [Internet profile](../apps/device_runtime/profiles/robot-dialogue-ota/profile.conf) reserves 128 microphone periods (2.56 s) in PSRAM through `DMIS31_INPUT_FRAMES`. The previous 20 periods (400 ms) filled during a measured input gap of 855 ms. This is a capacity limit, with no added startup delay. The 1.0.33 board stopped a write at 1,001 ms before the third END. The Internet profile now budgets 2,200 ms per write and checks room for a complete extra batch at compile time. A short write may resume only on the original socket. The host regression replays the measured stall under both budgets. This does not establish continuity on a physical speaker. An overrun still ends the turn with MIC QUEUE instead of dropping audio. Session teardown wipes all queued samples. Other profiles retain their own queue sizes.

In the signed dialogue profile, the audio and session threads preempt the main display loop. The [queue policy](../apps/device_runtime/config/Kconfig.policy) sets their priorities, output capacity and `DMIS31_PLAYBACK_PREROLL`. The speaker starts at the configured number of decoded frames or immediately on DONE for a shorter reply. During playback the session can drain already available packets without waiting for a microphone frame. A full output queue or an empty read restores the bounded wait. Track network pre-roll and I²S buffering separately when measuring response time.

The [brief reply test](../apps/device_runtime/tests/host/robot/session/dialogue.c) sends two consecutive two-frame answers, checks start after pre-roll or DONE, compares both PCM halves and checks subtitle clearing before the next capture. Read `late_blocks` separately from server gaps. It counts empty playback periods and recovered TX stalls. A nonzero value shortens idle update polling while the check plan is valid. No check reruns on that poll.

The [renderer](../apps/device_runtime/src/face/lcd/face_lvgl.c) tracks old and new painted bounds in each half of the face, splitting runs at row and cell edges. An isolated mouth update clears its previous region, while overlapping accents trigger reconstruction of both layers. Scaled panels retain the full redraw. The companion applies the speaking state and its first audio sample together. Each fresh sample triggers a refresh of pending damage on the display thread. The caption label follows the measured page width. Software delay ends at return from LVGL and excludes outstanding DMA, scanout and DAC delays.

Run the [LCD regression](../apps/device_runtime/tests/host/robot/lcd.sh) to compare the partial RGB565 panel with a complete reconstruction over the speech levels and poses. Peak pixels quantify transfer cost on the memory display. Verify the receipt from the actual paired target separately.

The [speech policy](../apps/device_runtime/config/Kconfig.policy) exposes the mean absolute level, voiced, quiet and initial no-speech frame counts and the barge-in guard, reference margin and voiced count as `DMIS31_VAD_*` options. Change these in the build profile. Preserve the wire limit and pre-roll capacity. The [session](../apps/device_runtime/src/voice/session/voice_session.c) checks those limits at compile time. Production uses the selected Zephyr configuration. For native tests without this Kconfig, refresh the derived header with `python3 -B scripts/voice_defaults.py` after editing defaults. [Policy tests](../tests/test_voice_policy.py) detect drift and exercise alternate values without any recordings.

The [signed dialogue profile](../apps/device_runtime/profiles/robot-dialogue-ota/profile.conf) enables `DMIS31_MIC_RX_ONLY` from 1.0.3. [Hardware control](../apps/device_runtime/src/hardware/hw.c) configures both I²S units, then starts RX alone during capture. The pinned ESP32 driver supplies BCLK and WS through the TX peripheral with playback DMA idle. Skip TX priming and silence writes even on codec retries. Discard pending RX on stop or abort. A tone or spoken answer still primes and drains TX. Simultaneous playback and capture still start both directions. Without the option, recording feeds one TX clock block per RX block.

The [host test](../tests/test_mic_clock.py) injects a TX failure after a tone. The shared path must report `WARM TX -5`. RX alone must deliver complete frames, avoid playback writes during settling, recover from a transient startup error, discard a failed partial frame and stop on cancellation. Run `python3 -B -m unittest discover -s tests -p test_mic_clock.py` from the firmware root. Confirm the reported version on the physical device before testing two spoken turns with one button press to start. A muted OTA check confirms connectivity only.

[Capture policy](../apps/device_runtime/include/hardware/mic_period.h) discards warm-up periods and retries a transient start only before the first complete frame. Never retry a partial utterance. A stop aborts pending capture. The audio owner reports the last failed stage and driver error after the session has joined it. No samples are logged. Set the warm-up count, retry budget, delays, RX and TX timeouts and optional spectral suppression in [Kconfig](../apps/device_runtime/config/Kconfig.policy). The turns profile already uses the session noise gate.

The turn player keeps the face, mouth level and caption index with each source frame until its first 10 ms block is released. The [speaker clock](../apps/device_runtime/include/hardware/speaker_clock.h) tracks source sample counts in TX FIFO order. The single writer reads slab occupancy after each successful write, including drain silence. It publishes a complete frame only after both halves are released. A restart with source samples outstanding fails the turn because DROP also frees memory. A failed tail write cannot acknowledge DRAIN. A failed retry returns the amplifier to mute.

Use `CONFIG_DMIS31_SPEAKER_BLOCKS` for TX slab capacity, presentation storage and drain length. With five slots the previous four writes could leave the last 10 ms behind when muting. [Driver regressions](../tests/test_speaker_clock.py) cover the full FIFO, coalesced release, gaps, restarts, a partial tail and mute at three capacities. Roll back to a previously confirmed signed image on repeated playback or drain faults. Preserve the device profile.

The display retires stale mouth motion and captions on a gap. The next real frame can resume the same cue. The gap test holds one response midway, checks disappearance and resumption on the panel, then requires a second spoken turn. The wire simulation measures from software playback. Measure the physical DAC and LCD separately before claiming acoustic alignment.

### <a id="empty-turn"></a>Empty turns and output timing in 1.0.32

Only the exact NO_SPEECH error for this session, epoch and turn at sequence
zero, before any response and after END, can rearm an active listening
window. The [OTA profile](../apps/device_runtime/profiles/robot-dialogue-ota/profile.conf)
allows one new onset. The default in [Kconfig](../apps/device_runtime/config/Kconfig.policy)
is zero. The I²S owner must leave capture before starting RX again. Clear
the old gate, queued samples and caption. Preserve the idle deadline, socket
and turn counter. Never repeat audio, extend permission, start capture at
boot or rearm the automatic acoustic check. Other errors remain terminal.
On CANCEL, unsubmitted packets are erased and their sequence numbers are
not counted on the wire. Never retry a partial TLS write.

The same profile delays TCP ACKs by at most 20 ms and starts normal playback
with 16 queued frames. The delivery of a shorter reply still releases TX.
The visual layers clear the previous painted areas before drawing the next
audio pose. The full redraw remains for first paint, tint or compact scaling.
The [panel test](../apps/device_runtime/tests/host/robot/session/dialogue.c)
injects silence followed by two successful turns on one socket. These checks
exercise the software path only. Measure audible gaps and optical timing on
the deployed device before accepting A/V latency.

### <a id="playout"></a>Bounded playback for the signed dialogue profile

`CONFIG_DMIS31_PLAYBACK_FEEDBACK` advertises the configured playback depth on
the voice socket only. The response must echo the complete `X-DMI-Playback`
offer once before the peer can request START 47. A missing header uses START
15. A mismatched or repeated echo ends the handshake. Keep the updater and
phones on their own protocols.

The audio thread counts dequeued frames. Only the network thread writes
progress, in batches of half the playback depth, using the current turn and
sequence. Each caption describes the following audio frames. A continuation
does not change the screen. DRAIN must match the exact cumulative count
and follows a complete cue. It also releases a short final buffer. Send the
final acknowledgement only after TX is flushed, then wait for DONE and the
remaining quota before restarting RX. Restart the listening deadline at that
point. A flushed driver does not establish audible sound or optical timing.

Run `python3 -B -m unittest discover -s tests` for queue bounds, premature
markers, legacy fallback and per-turn resets. The build script explicitly
disables the one-shot check and removes its generated header when the plan
is absent, including after a diagnostic build in the same directory.
