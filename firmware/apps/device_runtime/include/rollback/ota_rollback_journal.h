/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_ROLLBACK_JOURNAL_H_
#define OTAFLEET_ESP32S3_OTA_ROLLBACK_JOURNAL_H_

#include <stdbool.h>
#include <stddef.h>

#include <rollback/ota_crash_rollback.h>

#ifdef __cplusplus
extern "C" {
#endif

struct otafleet_rollback_journal_ops {
	int (*read)(void *context, unsigned int slot, size_t offset, void *data, size_t length);
	int (*erase)(void *context, unsigned int slot);
	int (*write)(void *context, unsigned int slot, size_t offset, const void *data,
		     size_t length);
};

int otafleet_rollback_journal_load(const struct otafleet_rollback_journal_ops *ops, void *context,
				   struct otafleet_rollback_record *record);
/* Load/save/repair return -EPROTONOSUPPORT when only a recognizable schema-4
 * record exists. Schema 4 has no immutable-vault identity and may only be
 * replaced by the authenticated physical factory provisioning flow.
 */
int otafleet_rollback_journal_save(const struct otafleet_rollback_journal_ops *ops, void *context,
				   const struct otafleet_rollback_record *record);
int otafleet_rollback_journal_repair_redundancy(const struct otafleet_rollback_journal_ops *ops,
						void *context);
int otafleet_rollback_journal_factory_epoch_pending(
	const struct otafleet_rollback_journal_ops *ops, void *context,
	const uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE], bool *pending);
int otafleet_rollback_journal_consume_factory_epoch(
	const struct otafleet_rollback_journal_ops *ops, void *context,
	const uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE]);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_ROLLBACK_JOURNAL_H_ */
