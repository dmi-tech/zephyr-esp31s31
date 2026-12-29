/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "voice_session.h"

/* The PC test harness owns the local TLS peer and the synthetic sound files.
 * Zephyr receives only framed bytes via an inherited anonymous stream. */
void bridge_open(uint8_t sid[16]);
void bridge_write(const uint8_t *data, int len);
int bridge_read(uint8_t *data);
bool bridge_input(int16_t *pcm, unsigned question, unsigned block);
void bridge_sound(const int16_t *pcm, unsigned count);
void bridge_finish(void);
