/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <errno.h>
#include "robot_profile.h"
#include "network_access.h"
#include "voice_session.h"

/* An explicit CLOSE terminates listening, except for temporary service loss.
 * This also covers a grant revoked with 4003 without an R1 error packet. */
static inline int link_close_reason(const uint8_t *bytes, size_t n)
{
    unsigned status = n < 2 ? 0 : (unsigned)bytes[0] * 256 + bytes[1];
    return status == 1001 || status == 1011 || status == 1012 || status == 1013
        ? -EIO : -ESHUTDOWN;
}

bool link_prepare(struct robot_profile *profile);
#if defined(CONFIG_DMIS31_USB_CLOCK) || CONFIG_DMIS31_SIGNED_CLOCK_OFFSET
const char *link_boot_error(void);
#endif
#ifdef CONFIG_DMIS31_LINK_CHECK
bool link_probe_tls(const struct robot_profile *profile);
const char *link_failure(void);
#endif
bool link_open(const struct robot_profile *profile, dmi_voice_session_t *state, struct avatar *face);
void link_close(void);
bool link_send(uint8_t *frame, int length);
int link_wait(uint8_t *frame, int timeout_ms);
int link_read(uint8_t *frame, int timeout_ms);
bool link_upgrade(const struct robot_profile *profile, const char *image);
