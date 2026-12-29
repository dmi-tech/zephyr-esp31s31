/* SPDX-License-Identifier: Apache-2.0 */
/* One network thread owns both descriptors and the Opus encoder/decoder. */
#include <string.h>
#include <strings.h>
#include <zephyr/drivers/rtc.h>
#include "link_status.h"
#include "network_access.h"
#include <zephyr/kernel.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/tls_credentials.h>

#include <zephyr/random/random.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/clock.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/timeutil.h>
#ifdef CONFIG_DMIS31_ETHERNET_PROBE
#include "ethernet_probe.h"
#else
#include <zephyr/net/websocket.h>
#include "voice_link.h"
#ifdef CONFIG_DMIS31_AUDIO_CHECK
#include "audio_check.h"
#endif
#include "dmi_codec.h"
#endif

#define PROFILE_TAG 31
#ifdef CONFIG_DMIS31_AUTO_UPDATE
#include <zephyr/app_version.h>
#include <psa/crypto.h>
#define PROFILE_OFFSET CONFIG_DMIS31_SIGNED_PROFILE_OFFSET
#elif defined(CONFIG_DMIS31_LAB_PROFILE_OFFSET)
#define PROFILE_OFFSET CONFIG_DMIS31_LAB_PROFILE_OFFSET
#else
#define PROFILE_OFFSET 0
#endif
BUILD_ASSERT(PROFILE_OFFSET % 4096 == 0);
BUILD_ASSERT(sizeof(struct robot_profile) <= 4096);
BUILD_ASSERT(PROFILE_OFFSET <= DT_REG_SIZE(DT_NODELABEL(storage_partition)) - 4096);
static int tcp = -1;
#ifndef CONFIG_DMIS31_ETHERNET_PROBE
static int ws = -1;
#if CONFIG_DMIS31_UPLINK_FRAMES > 1
#include "voice_batch.h"
static struct voice_batch uplink __attribute__((section(".ext_ram.bss")));
static bool write_failed;
BUILD_ASSERT(CONFIG_MBEDTLS_SSL_OUT_CONTENT_LEN >= DMI_VOICE_MAX + 8);
#endif
static uint8_t handshake[4096] __attribute__((section(".ext_ram.bss")));
#endif
static const sec_tag_t tag = PROFILE_TAG;
#ifndef CONFIG_DMIS31_ETHERNET_PROBE
static size_t received;
static bool upgrade;
#ifdef CONFIG_DMIS31_PLAYBACK_FEEDBACK
#define PLAYBACK_HEADER "X-DMI-Playback"
#define PLAYBACK_OFFER "1/" STRINGIFY(CONFIG_DMIS31_OUTPUT_FRAMES)
#define VOICE_OPTIONS PLAYBACK_HEADER ": " PLAYBACK_OFFER "\r\n" IX_REQUEST
#else
#define VOICE_OPTIONS IX_REQUEST
#endif
static struct {
    struct avatar face;
    bool opus, settings, invalid, value, feedback;
    size_t used;
    char field[40], content[40];
} response;
#endif

#if defined(CONFIG_DMIS31_AUTO_UPDATE) && CONFIG_DMIS31_SIGNED_CLOCK_OFFSET
#define UTC_SLOT CONFIG_DMIS31_SIGNED_CLOCK_OFFSET
#elif defined(CONFIG_DMIS31_USB_CLOCK)
#define UTC_SLOT CONFIG_DMIS31_USB_CLOCK_OFFSET
#endif
#ifdef UTC_SLOT
#include "usb_clock.h"
BUILD_ASSERT(UTC_SLOT && UTC_SLOT != PROFILE_OFFSET && UTC_SLOT % 4096 == 0);
BUILD_ASSERT(UTC_SLOT <= DT_REG_SIZE(DT_NODELABEL(storage_partition)) - 4096);
BUILD_ASSERT(sizeof(struct usb_clock_record) == 16);
static const char *boot_error = LINK_STATUS("PROFILE");
const char *link_boot_error(void) { return boot_error; }
#define BOOT_STEP(step) (boot_error = LINK_STATUS(step))

/* Clear only a validated token, before touching the RTC. The area must be
 * independently verified empty by the provisioner before writing UTC. */
static int take_time(const struct robot_profile *p, time_t *seed)
{
    const struct flash_area *area;
    struct usb_clock_record slot;
    if (flash_area_open(PARTITION_ID(storage_partition), &area)) return -EIO;
    int rc = flash_area_read(area, UTC_SLOT, &slot, sizeof slot);
    if (!rc && slot.magic == UTC_MAGIC) {
        *seed = usb_clock_take(&slot, sys_get_be32(p->crc), crc32_ieee);
        if (!*seed || flash_area_write(area, UTC_SLOT, &slot, sizeof slot) ||
            flash_area_read(area, UTC_SLOT, &slot, sizeof slot) ||
            slot.magic || slot.profile || slot.utc || slot.checksum)
            rc = -EIO;
    }
    flash_area_close(area);
    return rc;
}
#else
#define BOOT_STEP(step) ((void)0)
#endif

static bool clock_ready(const struct robot_profile *p)
{
    const struct device *rtc = DEVICE_DT_GET(DT_ALIAS(rtc));
    struct rtc_time now = {0};
#ifdef UTC_SLOT
    time_t seed = 0;
    BOOT_STEP("UTC SLOT");
    if (take_time(p, &seed)) return false;
    if (IS_ENABLED(CONFIG_DMIS31_ETHERNET_PROBE) && !seed) return false;
#else
    ARG_UNUSED(p);
#endif
    BOOT_STEP("RTC");
    if (!device_is_ready(rtc)) return false;
    int rc = rtc_get_time(rtc, &now);
#ifdef UTC_SLOT
    if (rc == -ENODATA) {
        BOOT_STEP("UTC");
        struct tm utc;
        if (!seed) return false;
        BOOT_STEP("UTC DATE");
        if (!gmtime_r(&seed, &utc) || utc.tm_year < 100 || utc.tm_year > 199)
            return false;
        now = (struct rtc_time){.tm_year = utc.tm_year, .tm_mon = utc.tm_mon,
            .tm_mday = utc.tm_mday, .tm_wday = utc.tm_wday, .tm_hour = utc.tm_hour,
            .tm_min = utc.tm_min, .tm_sec = utc.tm_sec};
        BOOT_STEP("RTC WRITE");
        if (rtc_set_time(rtc, &now) || rtc_get_time(rtc, &now)) return false;
        time_t readback = timeutil_timegm(rtc_time_to_tm(&now));
        if (readback < seed || readback - seed > 2) return false;
        printk(CONFIG_DMIS31_STATUS_LABEL " RTC restored\n");
        rc = 0;
    }
#endif
    if (rc) return false;
    struct timespec ts = {.tv_sec = timeutil_timegm(rtc_time_to_tm(&now))};
    if (ts.tv_sec <= 0 || sys_clock_settime(SYS_CLOCK_REALTIME, &ts)) return false;
#ifdef CONFIG_DMIS31_RX_TRACE
    if (seed) access_trace_start();
#endif
    return true;
}

bool link_prepare(struct robot_profile *p)
{
    const struct flash_area *area;
    if (flash_area_open(PARTITION_ID(storage_partition), &area)) return false;
    int rc = flash_area_read(area, PROFILE_OFFSET, p, sizeof(*p));
    flash_area_close(area);
    if (rc || !profile_valid(p, IS_ENABLED(CONFIG_WIFI)) ||
        crc32_ieee((const uint8_t *)p, offsetof(struct robot_profile, crc)) != sys_get_be32(p->crc))
        return false;
    const char *failure = access_start();
    if (failure) {
#ifdef UTC_SLOT
        boot_error = failure;
#endif
        return false;
    }
    if (!clock_ready(p)) return false;
    BOOT_STEP("TLS");
    if (tls_credential_add(tag, TLS_CREDENTIAL_CA_CERTIFICATE, p->ca, sys_get_be16(p->size)))
        return false;
#ifdef CONFIG_WIFI
    return access_wifi_connect(p);
#else
    return true;
#endif
}

#ifndef CONFIG_DMIS31_ETHERNET_PROBE
static void finish_header(void)
{
    if (!response.value) return;
    if (!strcasecmp(response.field, "Sec-WebSocket-Protocol")) {
        if (response.opus || strcmp(response.content, upgrade ? "dmi.update.v1" : "may.opus.v1")) response.invalid = true;
        response.opus = true;
#ifdef CONFIG_DMIS31_PLAYBACK_FEEDBACK
    } else if (!strcasecmp(response.field, PLAYBACK_HEADER)) {
        if (upgrade || response.feedback || strcmp(response.content, PLAYBACK_OFFER))
            response.invalid = true;
        response.feedback = true;
#endif
    } else if (!strcasecmp(response.field, "X-DMI-Avatar")) {
        if (response.settings || !avatar_read(&response.face, response.content, response.used))
            response.invalid = true;
        response.settings = true;
    }
    response.value = false;
    response.used = 0;
}

/* HTTP parser callbacks can split both keys and values across TCP packets. */
static int key_part(struct http_parser *parser, const char *p, size_t n)
{
    ARG_UNUSED(parser);
    finish_header();
    n = MIN(n, sizeof(response.field) - 1 - response.used);
    memcpy(response.field + response.used, p, n);
    response.used += n;
    response.field[response.used] = 0;
    return 0;
}

static int value_part(struct http_parser *parser, const char *p, size_t n)
{
    ARG_UNUSED(parser);
    if (!response.value) response.used = 0;
    response.value = true;
    n = MIN(n, sizeof(response.content) - 1 - response.used);
    memcpy(response.content + response.used, p, n);
    response.used += n;
    response.content[response.used] = 0;
    return 0;
}

void link_close(void)
{
#if CONFIG_DMIS31_UPLINK_FRAMES > 1
    voice_discard(&uplink);
    if (write_failed && tcp >= 0) zsock_shutdown(tcp, ZSOCK_SHUT_RDWR);
    write_failed = false;
#endif
    if (ws >= 0) websocket_disconnect(ws);
    if (tcp >= 0) zsock_close(tcp);
    ws = tcp = -1;
    received = 0;
    dmi_codec_stop();
}
#endif

#ifdef CONFIG_DMIS31_LINK_CHECK
/* Single network thread. No address, server message or credential on screen. */
#ifndef CONFIG_DMIS31_ETHERNET_PROBE
static char failure_step[40];
static unsigned http_status;
#endif

#ifdef CONFIG_DMIS31_ETHERNET_PROBE
static void link_step(const char *stage, int code)
{
    ARG_UNUSED(stage);
    ethernet_result.error = code ? code : -EIO;
}
#else
static void link_step(const char *stage, int code)
{
    if (code) snprintk(failure_step, sizeof failure_step, LINK_STATUS("%s %d"), stage, code);
    else snprintk(failure_step, sizeof failure_step, LINK_STATUS("%s"), stage);
}

const char *link_failure(void)
{
    if (!access_carrier()) return LINK_STATUS("LAN");
    if (!link_online()) return LINK_STATUS("DHCP");
    return failure_step;
}

static int read_status(struct http_parser *parser, const char *data, size_t n)
{
    ARG_UNUSED(data);
    ARG_UNUSED(n);
    http_status = parser->status_code;
    return 0;
}
#endif
#else
#define link_step(stage, code) ((void)0)
#endif

static bool open_tls(const char *hostname, const char *service)
{
    const struct zsock_addrinfo hints = {.ai_family = NET_AF_INET, .ai_socktype = NET_SOCK_STREAM};
    struct zsock_addrinfo *addr = NULL;
    int rc = zsock_getaddrinfo(hostname, service, &hints, &addr);
    if (rc || !addr) {
        link_step("DNS", rc);
        return false;
    }
    int required = ZSOCK_TLS_PEER_VERIFY_REQUIRED;
    struct zsock_timeval tv = {
        .tv_sec = CONFIG_DMIS31_HANDSHAKE_MS / MSEC_PER_SEC,
        .tv_usec = (CONFIG_DMIS31_HANDSHAKE_MS % MSEC_PER_SEC) * USEC_PER_MSEC,
    };
    /* Try the next A record with a fresh socket, keeping the same SNI and trust root. */
    for (const struct zsock_addrinfo *a = addr; a; a = a->ai_next) {
#ifdef CONFIG_DMIS31_ETHERNET_PROBE
        probe_mark(PROBE_DNS);
        int test = zsock_socket(NET_AF_INET, NET_SOCK_STREAM, NET_IPPROTO_TCP);
        if (test < 0) {
            link_step("SOCKET", errno);
            break;
        }
        int connected = zsock_connect(test, a->ai_addr, a->ai_addrlen);
        int code = errno;
        zsock_close(test);
        if (connected) {
            if (ethernet_result.stage < PROBE_TCP) link_step("TCP", code);
            continue;
        }
        probe_mark(PROBE_TCP);
#endif
        tcp = zsock_socket(NET_AF_INET, NET_SOCK_STREAM, NET_IPPROTO_TLS_1_2);
        if (tcp < 0) {
            link_step("SOCKET", errno);
            break;
        }
        if (zsock_setsockopt(tcp, ZSOCK_SOL_TLS, ZSOCK_TLS_SEC_TAG_LIST, &tag, sizeof(tag)) ||
            zsock_setsockopt(tcp, ZSOCK_SOL_TLS, ZSOCK_TLS_HOSTNAME, hostname, strlen(hostname)) ||
            zsock_setsockopt(tcp, ZSOCK_SOL_TLS, ZSOCK_TLS_PEER_VERIFY, &required, sizeof(required)) ||
            zsock_setsockopt(tcp, ZSOCK_SOL_SOCKET, ZSOCK_SO_RCVTIMEO, &tv, sizeof tv) ||
            zsock_setsockopt(tcp, ZSOCK_SOL_SOCKET, ZSOCK_SO_SNDTIMEO, &tv, sizeof tv)) {
            link_step("TLS SETUP", errno);
            zsock_close(tcp);
            tcp = -1;
            break;
        }
        if (!zsock_connect(tcp, a->ai_addr, a->ai_addrlen)) break;
        link_step("CONNECT", errno);
        zsock_close(tcp);
        tcp = -1;
    }
    zsock_freeaddrinfo(addr);
    return tcp >= 0;
}

#ifdef CONFIG_DMIS31_LINK_CHECK
bool link_probe_tls(const struct robot_profile *p)
{
    char service[6];
    snprintk(service, sizeof service, "%u", (unsigned)sys_get_be16(p->port));
    if (!link_online() || !open_tls(p->host, service)) return false;
    zsock_close(tcp);
    tcp = -1;
    return true;
}
#endif

#ifndef CONFIG_DMIS31_ETHERNET_PROBE
static bool connect_peer(const struct robot_profile *p, dmi_voice_session_t *state, struct avatar *face,
                         const char *image)
{
    upgrade = image != NULL;
    char service[6], host[140], url[72], auth[92];
    const char *hostname = p->host;
    const char *credential = p->token;
#ifdef CONFIG_DMIS31_AUTO_UPDATE
    char scoped[sizeof(p->token)];
    if (upgrade && CONFIG_DMIS31_UPDATE_HOST[0]) {
        /* A firmware host must never receive the voice bearer. */
        hostname = CONFIG_DMIS31_UPDATE_HOST;
        char input[sizeof("dmi.update.v1") + sizeof(p->host) + sizeof(url) + sizeof(scoped)];
        uint8_t digest[32];
        size_t length;
        int n = snprintk(input, sizeof(input), "dmi.update.v1|%s|%s|%s", hostname, image, p->token);
        bool ok = n > 0 && (size_t)n < sizeof(input) &&
                  psa_hash_compute(PSA_ALG_SHA_256, (const uint8_t *)input, n,
                                   digest, sizeof(digest), &length) == PSA_SUCCESS &&
                  length == sizeof(digest) && bin2hex(digest, length, scoped, sizeof(scoped));
        memset(input, 0, sizeof(input));
        if (!ok) return false;
        credential = scoped;
    }
#endif
    uint8_t id[16];
    link_step("RNG", 0);
    if (!link_online() || sys_csrand_get(id, sizeof id)) return false;
    snprintk(service, sizeof service, "%u", (unsigned)sys_get_be16(p->port));
    if (!open_tls(hostname, service)) return false;
    link_step("SESSION", 0);
    char hex[33];
    if (!bin2hex(id, sizeof id, hex, sizeof hex)) goto fail;
    snprintk(host, sizeof host, "%s:%s", hostname, service);
    if (upgrade) snprintk(url, sizeof url, "/v1/robots/%s/update", image);
    else snprintk(url, sizeof url, "/v1/sessions/%s/voice", hex);
    snprintk(auth, sizeof auth, "Authorization: Bearer %s\r\n", credential);
    const char *headers[] = {auth, upgrade ? "Sec-WebSocket-Protocol: dmi.update.v1\r\n" : "Sec-WebSocket-Protocol: may.opus.v1\r\n",
                             "X-DMI-Avatar-Version: 1\r\n",
#ifdef CONFIG_DMIS31_AUTO_UPDATE
                             upgrade ? "X-DMI-Image-Version: " APP_VERSION_STRING "\r\n" : VOICE_OPTIONS,
#ifdef CONFIG_DMIS31_AUDIO_CHECK
                             upgrade ? check_audio_receipt() : NULL,
#endif
#else
                             upgrade ? NULL : VOICE_OPTIONS,
#endif
                             NULL};
    static const struct http_parser_settings parser = {
#ifdef CONFIG_DMIS31_LINK_CHECK
        .on_status = read_status,
#endif
        .on_header_field = key_part, .on_header_value = value_part
    };
    struct websocket_request req = {
        .host = host, .url = url, .optional_headers = headers, .http_cb = &parser,
        .tmp_buf = handshake, .tmp_buf_len = sizeof(handshake)
    };
    memset(&response, 0, sizeof response);
    response.face = p->face;
#ifdef CONFIG_DMIS31_LINK_CHECK
    http_status = 0;
#endif
    ws = websocket_connect(tcp, &req, CONFIG_DMIS31_HANDSHAKE_MS, NULL);
    finish_header();
    if (ws < 0) {
#ifdef CONFIG_DMIS31_LINK_CHECK
        if (http_status && http_status != 101) link_step("HTTP", http_status);
        else link_step("WSS", ws);
#endif
        goto fail;
    }
    link_step("PROTOCOL", 0);
    if (!response.opus || response.invalid) goto fail;
    if (upgrade) return true;
    link_step("OPUS", 0);
    if (!dmi_codec_start()) goto fail;
    link_step("HELLO", 0);
    *face = response.face;
    dmi_voice_init(state, id);
#ifdef CONFIG_DMIS31_PLAYBACK_FEEDBACK
    if (response.feedback) state->playback_window = CONFIG_DMIS31_OUTPUT_FRAMES;
#endif
    state->requested_ix = !upgrade;
    return true;
fail:
    link_close();
    return false;
}

bool link_open(const struct robot_profile *p, dmi_voice_session_t *s, struct avatar *face)
{
    return connect_peer(p, s, face, NULL);
}

bool link_upgrade(const struct robot_profile *p, const char *image)
{
    return connect_peer(p, NULL, NULL, image);
}

#if CONFIG_DMIS31_UPLINK_FRAMES > 1
/* No resubmission on another connection. A short write can only advance
 * within the same record on this socket, bounded by a single deadline. */
static int flush_uplink(bool progress)
{
    ARG_UNUSED(progress);
    if (write_failed) return -EPIPE;
    if (!uplink.frames) return 0;
    int64_t start = k_uptime_get();
    size_t offset = 0;
    int err = 0;
    while (offset < uplink.used) {
        int64_t left = CONFIG_DMIS31_SEND_MS - (k_uptime_get() - start);
        if (left <= 0) { err = -ETIMEDOUT; break; }
        int n = zsock_send(tcp, uplink.bytes + offset, uplink.used - offset, ZSOCK_MSG_DONTWAIT);
        if (n > 0) {
            offset += n;
            continue;
        }
        if (n == 0 || errno != EAGAIN) { err = n ? -errno : -EPIPE; break; }
        struct zsock_pollfd fd = {.fd = tcp, .events = ZSOCK_POLLOUT};
        left = CONFIG_DMIS31_SEND_MS - (k_uptime_get() - start);
        int r = left > 0 ? zsock_poll(&fd, 1, (int)left) : 0;
        if (r <= 0) { err = r ? -errno : -ETIMEDOUT; break; }
        if (fd.revents & (ZSOCK_POLLERR | ZSOCK_POLLHUP | ZSOCK_POLLNVAL)) {
            err = -EPIPE;
            break;
        }
    }
#ifdef CONFIG_DMIS31_AUDIO_CHECK
    unsigned elapsed = (unsigned)(k_uptime_get() - start);
    check_audio_write(elapsed);
    if (progress) check_audio_ack(elapsed);
    if (err) check_audio_exit(CHECK_WRITE, err, 0);
    else if (!progress) check_audio_sent(uplink.frames);
#endif
    write_failed = err != 0;
    voice_discard(&uplink);
    return err;
}

static bool queue_binary(const uint8_t *frame, size_t len, bool progress)
{
    if (voice_message_bytes(len) > sizeof uplink.bytes - uplink.used && flush_uplink(false))
        return false;
    uint8_t key[VOICE_MASK_BYTES];
    if (sys_csrand_get(key, sizeof key) || voice_append(&uplink, frame, len, key, k_uptime_get()))
        return false;
    return (!progress && !voice_batch_due(&uplink, k_uptime_get())) || !flush_uplink(progress);
}
#endif

bool link_send(uint8_t *frame, int length)
{
    int n = dmi_voice_pack_opus(frame, length);
    if (n <= 0) {
#ifdef CONFIG_DMIS31_AUDIO_CHECK
        check_audio_exit(CHECK_ENCODE, n, 0);
#endif
        return false;
    }
#if CONFIG_DMIS31_UPLINK_FRAMES > 1
    if (write_failed) return false;
    if (frame[3] == DMI_VOICE_AUDIO) return queue_binary(frame, n, false);
    if (frame[3] == DMI_VOICE_CANCEL && uplink.frames) {
        /* The session numbers packets before batching. Never transmit the
         * discarded tail, but CANCEL must occupy the next on-wire sequence. */
        unsigned unsent = uplink.frames;
        voice_discard(&uplink);
        if (n != DMI_VOICE_HEADER) return false;
        uint8_t *sequence = frame + DMI_VOICE_HEADER - sizeof(uint32_t);
        uint32_t next = sys_get_be32(sequence);
        if (next <= unsent) return false;
        sys_put_be32(next - unsent, sequence);
    }
    if (flush_uplink(false)) return false;
    /* A progress packet must not wait for another message. Zephyr's TLS
     * sendmsg loop writes each iovec separately. Keep the masked header
     * and the small credit in one write, outside the mic frame count. */
    if (frame[3] == DMI_VOICE_PROGRESS || frame[3] == DMI_VOICE_DRAINED)
        return queue_binary(frame, n, true);
#endif
#ifdef CONFIG_DMIS31_AUDIO_CHECK
    int64_t start = k_uptime_get();
#endif
    int sent = websocket_send_msg(ws, frame, n, WEBSOCKET_OPCODE_DATA_BINARY,
                                  true, true, CONFIG_DMIS31_SEND_MS);
#ifdef CONFIG_DMIS31_AUDIO_CHECK
    check_audio_write((unsigned)(k_uptime_get() - start));
    if (sent != n) check_audio_exit(CHECK_WRITE, sent < 0 ? sent : -EIO, 0);
#endif
    return sent == n;
}

int link_read(uint8_t *frame, int timeout_ms)
{
#if CONFIG_DMIS31_UPLINK_FRAMES > 1
    if (voice_batch_due(&uplink, k_uptime_get()) && flush_uplink(false)) return -EIO;
#endif
    uint32_t type = 0;
    uint64_t remaining = 0;
    int n = websocket_recv_msg(ws, frame + received, DMI_VOICE_MAX - received, &type,
                               &remaining, timeout_ms);
    if (n == -EAGAIN || n == -ETIMEDOUT) return 0;
#ifdef CONFIG_DMIS31_AUDIO_CHECK
    if (n < 0) check_audio_exit(CHECK_READ, n, 0);
#endif
    if (n < 0 || (type & WEBSOCKET_FLAG_TEXT)) return -EIO;
    received += n;
    if (remaining > DMI_VOICE_MAX - received || !(type & WEBSOCKET_FLAG_FINAL)) return -EMSGSIZE;
    if (remaining) return 0;
    n = received;
    received = 0;
    if (type & WEBSOCKET_FLAG_CLOSE) {
#ifdef CONFIG_DMIS31_AUDIO_CHECK
        check_audio_exit(CHECK_CLOSE, 0, n >= 2 ? sys_get_be16(frame) : 0);
#endif
        return link_close_reason(frame, n);
    }
    if (type & WEBSOCKET_FLAG_PING)
        return websocket_send_msg(ws, frame, n, WEBSOCKET_OPCODE_PONG, true, true, CONFIG_DMIS31_PONG_MS) == n ? 0 : -EIO;
    if (type & WEBSOCKET_FLAG_PONG) return 0;
    if (!(type & WEBSOCKET_FLAG_BINARY)) return -EBADMSG;
    return upgrade ? n : dmi_voice_unpack_opus(frame, n, DMI_VOICE_MAX);
}

/* A control frame or partial read may return zero. HELLO and OTA have a
 * bounded deadline for the whole message, including any intervening PING. */
int link_wait(uint8_t *frame, int timeout_ms)
{
    int64_t deadline = k_uptime_get() + timeout_ms;
    int64_t left;
    while ((left = deadline - k_uptime_get()) > 0) {
        int n = link_read(frame, (int)left);
        if (n) return n;
    }
    return -ETIMEDOUT;
}
#endif
