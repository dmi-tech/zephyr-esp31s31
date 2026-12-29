/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <ota_ed25519.h>

/* Reuse MCUboot's pinned Fiat-Crypto verifier; it returns one on success. */
extern int ED25519_verify(const uint8_t *message, size_t message_length,
			  const uint8_t signature[64], const uint8_t public_key[32]);

bool otafleet_ed25519_verify_message(const uint8_t *message, size_t message_length,
				     const uint8_t signature[64], const uint8_t public_key[32])
{
	static const uint8_t empty = 0U;

	if (signature == NULL || public_key == NULL || (message == NULL && message_length != 0U)) {
		return false;
	}
	return ED25519_verify(message != NULL ? message : &empty, message_length, signature,
			      public_key) == 1;
}
