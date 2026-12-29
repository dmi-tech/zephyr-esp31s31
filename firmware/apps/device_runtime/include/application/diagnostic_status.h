/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "diagnostics.g.h"

enum check_id { PROFILE, CLOCK_UTC, CERTIFICATE, CARRIER, ADDRESS, CHECK_COUNT };
enum diagnostic {
    UNCHECKED, OK, ABSENT, READ_ERROR, BAD_FORMAT, BAD_CRC, NO_TIME, NEED_TIME,
    NOT_CA, NOT_YET_VALID, EXPIRED, NO_LINK, BAD_ADDRESS, ACD_FAILED, CONFLICT,
    PROBING, WAIT_DHCP, TIMEOUT_IP, CHECK_CRYPTO
};
struct diagnostic_snapshot {
    enum diagnostic result[CHECK_COUNT];
    bool manual;
};

/* Packed calendar for comparing UTC dates, not seconds since the epoch. */
static inline uint64_t diagnostic_date(int year, int month, int day, int hour,
                                       int minute, int second)
{
    static const int length[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (year < 1 || year > 9999 || month < 1 || month > 12 ||
        hour < 0 || hour > 23 || minute < 0 || minute > 59 ||
        second < 0 || second > 59) return 0;
    bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    if (day < 1 || day > length[month - 1] + (month == 2 && leap)) return 0;
    return (uint64_t)year * 10000000000ULL + month * 100000000 +
           day * 1000000 + hour * 10000 + minute * 100 + second;
}

static inline enum diagnostic diagnostic_ca(uint64_t now, uint64_t start, uint64_t end)
{
    if (!start || !end || end < start) return BAD_FORMAT;
    if (!now) return NEED_TIME;
    if (now < start) return NOT_YET_VALID;
    return now > end ? EXPIRED : OK;
}

static inline enum diagnostic diagnostic_ip(bool link, bool ready, bool manual,
                                            enum diagnostic issue, bool timeout)
{
    if (issue == BAD_ADDRESS || issue == ABSENT) return issue;
    if (!link) return NO_LINK;
    if (issue == CONFLICT || issue == ACD_FAILED) return issue;
    if (ready) return OK;
    if (timeout) return TIMEOUT_IP;
    return manual ? PROBING : WAIT_DHCP;
}

static inline const char *diagnostic_name(enum diagnostic value)
{
    static const char *const names[] = {
        [UNCHECKED]=DIAG_STATES_UNCHECKED, [OK]=DIAG_STATES_OK, [ABSENT]=DIAG_STATES_ABSENT, [READ_ERROR]=DIAG_STATES_READ_ERROR,
        [BAD_FORMAT]=DIAG_STATES_BAD_FORMAT, [BAD_CRC]=DIAG_STATES_BAD_CRC, [NO_TIME]=DIAG_STATES_NO_TIME,
        [NEED_TIME]=DIAG_STATES_NEED_TIME, [NOT_CA]=DIAG_STATES_NOT_CA, [NOT_YET_VALID]=DIAG_STATES_NOT_YET_VALID,
        [EXPIRED]=DIAG_STATES_EXPIRED, [NO_LINK]=DIAG_STATES_NO_LINK, [BAD_ADDRESS]=DIAG_STATES_BAD_ADDRESS,
        [ACD_FAILED]=DIAG_STATES_ACD_FAILED, [CONFLICT]=DIAG_STATES_CONFLICT, [PROBING]=DIAG_STATES_PROBING,
        [WAIT_DHCP]=DIAG_STATES_WAIT_DHCP, [TIMEOUT_IP]=DIAG_STATES_TIMEOUT_IP, [CHECK_CRYPTO]=DIAG_STATES_CHECK_CRYPTO
    };
    return (unsigned)value < sizeof(names)/sizeof(names[0]) ? names[value] : "UNKNOWN";
}
