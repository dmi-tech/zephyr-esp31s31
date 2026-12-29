/* SPDX-License-Identifier: Apache-2.0 */
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/pwm.h>
#include <zephyr/drivers/rtc.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/dhcpv4.h>
#include <zephyr/net/net_event.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>
#include <lvgl.h>
#include "robot_profile.h"
#include "diagnostic_view.h"

#define SECTOR_BYTES 4096
#define PROFILE_OFFSET CONFIG_DMIS31_LAB_PROFILE_OFFSET
BUILD_ASSERT(PROFILE_OFFSET % SECTOR_BYTES == 0);
BUILD_ASSERT(PROFILE_OFFSET <= DT_REG_SIZE(DT_NODELABEL(storage_partition)) - SECTOR_BYTES);
BUILD_ASSERT(sizeof(struct robot_profile) <= SECTOR_BYTES);
BUILD_ASSERT(CONFIG_NET_IPV4_DEFAULT_NETMASK == 24);

static uint64_t valid_from, valid_until;
static struct net_if *ethernet;
static atomic_t issue;
static struct net_mgmt_event_callback events;

static uint64_t certificate_date(const mbedtls_x509_time *value)
{
    return diagnostic_date(value->year, value->mon, value->day, value->hour,
                           value->min, value->sec);
}

static enum diagnostic certificate_check(const struct robot_profile *profile)
{
    if (psa_crypto_init() != PSA_SUCCESS) return CHECK_CRYPTO;
    mbedtls_x509_crt certificate;
    mbedtls_x509_crt_init(&certificate);
    size_t length = sys_get_be16(profile->size);
    int rc = mbedtls_x509_crt_parse_der(&certificate, profile->ca, length);
    enum diagnostic status = BAD_FORMAT;
    if (!rc && certificate.raw.len == length) {
        if (mbedtls_x509_crt_get_ca_istrue(&certificate) == 1) {
            valid_from = certificate_date(&certificate.valid_from);
            valid_until = certificate_date(&certificate.valid_to);
            status = diagnostic_ca(0, valid_from, valid_until);
        } else {
            status = NOT_CA;
        }
    }
    mbedtls_x509_crt_free(&certificate);
    return status;
}

static enum diagnostic read_profile(struct robot_profile *record)
{
    const struct flash_area *area;
    if (flash_area_open(PARTITION_ID(storage_partition), &area)) return ABSENT;
    int rc = flash_area_read(area, PROFILE_OFFSET, record, sizeof(*record));
    flash_area_close(area);
    if (rc) return READ_ERROR;
    if (!profile_valid(record, false)) return BAD_FORMAT;
    uint32_t crc = crc32_ieee((const uint8_t *)record, offsetof(struct robot_profile, crc));
    return crc == sys_get_be32(record->crc) ? OK : BAD_CRC;
}

static void check_storage(struct diagnostic_snapshot *state)
{
    static struct robot_profile record;
    state->result[PROFILE] = read_profile(&record);
    if (state->result[PROFILE] == OK) state->result[CERTIFICATE] = certificate_check(&record);
    volatile uint8_t *bytes = (volatile uint8_t *)&record;
    for (size_t i = 0; i < sizeof(record); ++i) bytes[i] = 0;
}

static enum diagnostic read_clock(uint64_t *utc)
{
    const struct device *rtc = DEVICE_DT_GET(DT_NODELABEL(pcf8563));
    struct rtc_time now;
    if (!device_is_ready(rtc)) return ABSENT;
    int rc = rtc_get_time(rtc, &now);
    if (rc == -ENODATA) return NO_TIME;
    if (rc) return READ_ERROR;
    *utc = diagnostic_date(now.tm_year + 1900, now.tm_mon + 1, now.tm_mday,
                           now.tm_hour, now.tm_min, now.tm_sec);
    return *utc ? OK : BAD_FORMAT;
}

static void on_probe(struct net_mgmt_event_callback *cb, uint64_t event, struct net_if *iface)
{
    ARG_UNUSED(cb);
    if (iface != ethernet) return;
    if (event == NET_EVENT_IPV4_ACD_FAILED) atomic_set(&issue, ACD_FAILED);
    if (event == NET_EVENT_IPV4_ACD_CONFLICT) atomic_set(&issue, CONFLICT);
    if (event == NET_EVENT_IPV4_ACD_SUCCEED) atomic_set(&issue, UNCHECKED);
}

static void start_ethernet(bool manual)
{
    struct net_if *iface = net_if_get_default();
    if (!iface || !device_is_ready(net_if_get_device(iface))) {
        atomic_set(&issue, ABSENT);
        return;
    }
    ethernet = iface;
    net_mgmt_init_event_callback(&events, on_probe, NET_EVENT_IPV4_ACD_SUCCEED |
                                 NET_EVENT_IPV4_ACD_FAILED | NET_EVENT_IPV4_ACD_CONFLICT);
    net_mgmt_add_event_callback(&events);
    if (manual) {
        struct net_in_addr addr;
        if (net_addr_pton(NET_AF_INET, CONFIG_DMIS31_LAB_IPV4, &addr) ||
            !net_ipv4_is_private_addr(&addr) || !addr.s4_addr[3] || addr.s4_addr[3] == 255 ||
            !net_if_ipv4_addr_add(iface, &addr, NET_ADDR_MANUAL, 0)) {
            atomic_set(&issue, BAD_ADDRESS);
        }
    } else {
        net_dhcpv4_start(iface);
    }
}

static void sample(struct diagnostic_snapshot *state, enum diagnostic ca, int64_t ms)
{
    static int64_t linked_at = -1;
    uint64_t now = 0;
    state->result[CLOCK_UTC] = read_clock(&now);
    state->result[CERTIFICATE] = ca == NEED_TIME ?
        diagnostic_ca(now, valid_from, valid_until) : ca;
    bool link = ethernet && net_if_is_carrier_ok(ethernet);
    bool ready = link && net_if_ipv4_get_global_addr(ethernet, NET_ADDR_PREFERRED);
    state->result[CARRIER] = !ethernet ? ABSENT : link ? OK : NO_LINK;
    if (!link || ready) linked_at = -1;
    else if (linked_at < 0) linked_at = ms;
    state->result[ADDRESS] = diagnostic_ip(link, ready, state->manual, atomic_get(&issue),
                                            linked_at >= 0 && ms - linked_at >= DIAG_IP_TIMEOUT_MS);
}

static bool init_lcd(bool manual)
{
    const struct device *display = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
    const struct pwm_dt_spec light = PWM_DT_SPEC_GET(DT_NODELABEL(lcd_backlight));
    if (!device_is_ready(display) || !pwm_is_ready_dt(&light) || !lv_display_get_default())
        return false;
    diagnostic_view_init(manual);
    return !display_blanking_off(display) && !pwm_set_pulse_dt(&light, (uint64_t)light.period * DIAG_BRIGHTNESS_PCT / 100);
}

int main(void)
{
    struct diagnostic_snapshot state = {.manual = CONFIG_DMIS31_LAB_IPV4[0] != 0};
    printk("S31-DIAG boot mic=off\n");
    start_ethernet(state.manual);
    bool lcd = init_lcd(state.manual);
    check_storage(&state);
    enum diagnostic ca = state.result[CERTIFICATE];
    int64_t next_sample = 0, next_report = 0;
    enum diagnostic previous[CHECK_COUNT] = {0};
    for (;;) {
        int64_t ms = k_uptime_get();
        if (ms >= next_sample) {
            sample(&state, ca, ms);
            next_sample = ms + DIAG_SAMPLE_MS;
            bool changed = memcmp(previous, state.result, sizeof(previous)) != 0;
            if (lcd && changed) diagnostic_view_update(&state);
            if (changed || ms >= next_report) {
                printk("S31-DIAG mic=off lcd=%s profile=%s rtc=%s ca=%s eth=%s ipv4=%s mode=%s\n",
                       lcd ? "OK" : "UNAVAILABLE", diagnostic_name(state.result[PROFILE]),
                       diagnostic_name(state.result[CLOCK_UTC]),
                       diagnostic_name(state.result[CERTIFICATE]),
                       diagnostic_name(state.result[CARRIER]), diagnostic_name(state.result[ADDRESS]),
                       state.manual ? "static" : "dhcp");
                next_report = ms + DIAG_REPORT_MS;
                memcpy(previous, state.result, sizeof(previous));
            }
        }
        if (lcd) lv_timer_handler();
        k_sleep(K_MSEC(LCD_REFRESH_MS));
    }
}
