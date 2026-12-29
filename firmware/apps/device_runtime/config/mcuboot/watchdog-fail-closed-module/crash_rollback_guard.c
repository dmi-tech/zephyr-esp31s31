/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdbool.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>

#include <bootutil/bootutil_public.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/init.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/reboot.h>

#include <rollback/ota_crash_rollback.h>
#include <image/ota_image_fingerprint_flash.h>
#include <rollback/ota_recovery_vault.h>
#include <rollback/ota_rollback_flash.h>

/* MCUboot normally initializes its bounded crypto heap from main(), but this
 * recovery guard executes as an APPLICATION SYS_INIT hook before main().
 * Vault/secondary RSA validation therefore has to initialize that same heap
 * first. MCUboot reinitializes it after this hook and no allocation escapes
 * the validation call.
 */
void os_heap_init(void);

static enum otafleet_reset_class classify_reset(uint32_t cause)
{
	if ((cause & RESET_SECURITY) != 0U) {
		return OTAFLEET_RESET_SECURITY;
	}
	/* Reset-cause registers may contain multiple sticky bits. External and
	 * intentional causes must conservatively override a coincident watchdog
	 * indication so brownout, power-cycle, reset-pin and software reboot are
	 * never charged to the running firmware or quarantined as crash loops.
	 */
	if ((cause & RESET_BROWNOUT) != 0U) {
		return OTAFLEET_RESET_BROWNOUT;
	}
	if ((cause & RESET_POR) != 0U) {
		return OTAFLEET_RESET_POWER_ON;
	}
	if ((cause & RESET_PIN) != 0U) {
		return OTAFLEET_RESET_PIN;
	}
	if ((cause & (RESET_SOFTWARE | RESET_BOOTLOADER)) != 0U) {
		return OTAFLEET_RESET_SOFTWARE;
	}
	if ((cause & RESET_WATCHDOG) != 0U) {
		return OTAFLEET_RESET_WATCHDOG;
	}
	if ((cause & (RESET_CPU_LOCKUP | RESET_PARITY | RESET_FLASH)) != 0U) {
		return OTAFLEET_RESET_CPU_LOCKUP;
	}
	return OTAFLEET_RESET_UNKNOWN;
}

static size_t secondary_image_start(int swap_type)
{
#if defined(CONFIG_BOOT_SWAP_USING_OFFSET)
	const struct flash_area *secondary;
	struct flash_sector sector;
	uint32_t count = 1U;
	size_t offset = 0U;
	int result;

	/* This is the write/staging destination, not a retained-image locator.
	 * During native revert MCUboot uses sector zero; normal uploads use one.
	 */
	if (swap_type == BOOT_SWAP_TYPE_REVERT) {
		return 0U;
	}
	result = flash_area_open(PARTITION_ID(slot1_partition), &secondary);
	if (result != 0) {
		return SIZE_MAX;
	}
	result = flash_area_sectors(secondary, &count, &sector);
	if ((result == 0 || result == -ENOMEM) && count == 1U) {
		offset = sector.fs_size;
	} else {
		offset = SIZE_MAX;
	}
	flash_area_close(secondary);
	return offset;
#else
	(void)swap_type;
	return 0U;
#endif
}

static bool fingerprint_equal(const uint8_t first[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
			      const uint8_t second[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	uint8_t difference = 0U;

	for (size_t index = 0U; index < OTAFLEET_ROLLBACK_FINGERPRINT_SIZE; ++index) {
		difference |= first[index] ^ second[index];
	}
	return difference == 0U;
}

static int crash_rollback_guard(void)
{
	struct otafleet_rollback_record record;
	struct otafleet_rollback_record before;
	struct otafleet_rollback_boot_input input = {0};
	uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE] = {0};
	uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE] = {0};
	uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE] = {0};
	struct otafleet_recovery_vault_status vault_status = {0};
	uint32_t reset_cause = 0U;
	size_t secondary_start;
	size_t recovery_start = SIZE_MAX;
	const uint8_t *expected_secondary = NULL;
	int swap_type;
	int result;
	enum otafleet_rollback_action action;

	os_heap_init();

	swap_type = boot_swap_type();
	if (swap_type < 0) {
		return 0;
	}
	secondary_start = secondary_image_start(swap_type);
	if (otafleet_image_fingerprint_flash(PARTITION_ID(slot0_partition), 0U, primary) != 0) {
		return 0;
	}
	(void)otafleet_image_fingerprint_flash(PARTITION_ID(recovery_partition), 0U, vault);
	/* Reset-cause registers are sticky on supported targets.  Clear them even
	 * on the first factory boot where the journal still has to be seeded, or a
	 * stale watchdog cause could be charged to a later, healthy boot.
	 */
	if (hwinfo_get_reset_cause(&reset_cause) == 0) {
		input.reset_class = classify_reset(reset_cause);
		(void)hwinfo_clear_reset_cause();
	}
	result = otafleet_rollback_flash_load(&record);
	if (result != 0) {
		/* Never infer trusted recovery roles from an arbitrary slot layout.
		 * The application watchdog path treats a missing or corrupt journal as
		 * fatal, without charging or quarantining either arbitrary image.
		 */
		return 0;
	}
	/* Resolve the retained slot only after loading its journal trust anchor.
	 * A completed offset swap can leave LKG at zero even after confirmation
	 * changes the upload API to sector one. A reversed layout retains the
	 * rejected primary role instead; never substitute an unrelated header.
	 */
	if (record.mode != OTAFLEET_ROLLBACK_MODE_DISARMED) {
		if (fingerprint_equal(primary, record.primary_fingerprint)) {
			expected_secondary = record.recovery_fingerprint;
		} else if (fingerprint_equal(primary, record.recovery_fingerprint)) {
			expected_secondary = record.primary_fingerprint;
		}
	}
	if (expected_secondary != NULL &&
	    otafleet_image_fingerprint_flash_resolve(PARTITION_ID(slot1_partition),
						     expected_secondary, &recovery_start) == 0) {
		memcpy(recovery, expected_secondary, sizeof(recovery));
		input.recovery_is_present = true;
	}
	/* A physical factory flash writes this exact-pair, CRC-protected epoch
	 * marker last. Runtime clears stale durable transactions before clearing the
	 * domain-separated marker; do not mistake it for firmware crash evidence.
	 */
	if (otafleet_rollback_factory_epoch_is_pending(&record, primary, recovery, vault)) {
		return 0;
	}
	before = record;
	input.primary_matches_record = fingerprint_equal(primary, record.primary_fingerprint);
	input.primary_matches_recovery = fingerprint_equal(primary, record.recovery_fingerprint);
	input.recovery_matches_record = input.recovery_is_present &&
					fingerprint_equal(recovery, record.recovery_fingerprint);
	input.recovery_differs_from_primary =
		input.recovery_is_present && !fingerprint_equal(recovery, primary);
	input.recovery_signature_valid =
		input.recovery_is_present &&
		otafleet_recovery_secondary_signature_valid(recovery_start);
	if (otafleet_recovery_vault_inspect(record.vault_fingerprint, primary, &vault_status) ==
	    0) {
		input.vault_is_present = vault_status.present;
		input.vault_signature_valid = vault_status.signature_valid;
		input.vault_physically_protected = vault_status.physically_protected;
		input.vault_matches_record = vault_status.matches_record;
		input.vault_differs_from_primary = vault_status.differs_from_primary;
	}
	input.primary_is_confirmed = swap_type != BOOT_SWAP_TYPE_REVERT;
	action = otafleet_rollback_on_boot(&record, &input,
					   OTAFLEET_ROLLBACK_DEFAULT_FAULT_THRESHOLD);
	if (action == OTAFLEET_ROLLBACK_ACTION_COPY_IMMUTABLE_RECOVERY) {
		/* Persist COPY_PENDING before the destructive slot erase. Re-entry
		 * resumes the exact fingerprint-bound copy after any power loss.
		 */
		if (memcmp(&before, &record, sizeof(record)) != 0 &&
		    otafleet_rollback_flash_save(&record) != 0) {
			sys_reboot(SYS_REBOOT_COLD);
			return 0;
		}
		result = otafleet_recovery_vault_restore_secondary(secondary_start,
								   record.vault_fingerprint);
		if (result != 0 || !otafleet_rollback_mark_vault_copied(&record) ||
		    otafleet_rollback_flash_save(&record) != 0) {
			sys_reboot(SYS_REBOOT_COLD);
			return 0;
		}
		/* STAGED is durable before the MCUboot trailer. If power fails after
		 * this point, the next boot revalidates slot1 and re-arms safely.
		 */
		if (boot_set_pending(1) != 0) {
			sys_reboot(SYS_REBOOT_COLD);
			return 0;
		}
		if (otafleet_rollback_mark_recovery_pending(&record)) {
			(void)otafleet_rollback_flash_save(&record);
		}
		return 0;
	}
	if (action == OTAFLEET_ROLLBACK_ACTION_SCHEDULE_PERMANENT_RECOVERY) {
		/* Trailer first, journal second. A reset between the two still boots
		 * the signed recovery; stale journal state cannot swap it back.
		 */
		result = boot_set_pending(1);
		if (result != 0) {
			/* Running the known crashing primary after its recovery trailer could
			 * not be written defeats the fault threshold. Reboot and retry the
			 * fail-closed boot path; never continue into the application.
			 */
			sys_reboot(SYS_REBOOT_COLD);
			return 0;
		}
		if (record.mode == OTAFLEET_ROLLBACK_MODE_VAULT_STAGED) {
			(void)otafleet_rollback_mark_recovery_pending(&record);
		}
		result = otafleet_rollback_flash_save(&record);
		if (result != 0) {
			/* The trailer is already durable. Reboot immediately into MCUboot's
			 * signed recovery swap; first recovery initialization will reconcile
			 * the still-MONITORING journal from the exact reversed layout.
			 */
			sys_reboot(SYS_REBOOT_COLD);
		}
		return 0;
	}
	if (memcmp(&before, &record, sizeof(record)) != 0) {
		result = otafleet_rollback_flash_save(&record);
		if (result != 0) {
			/* Losing a firmware-fault counter would run the same crashing image
			 * forever without ever reaching the threshold. When the exact signed
			 * recovery is available, arm it immediately and make a best-effort
			 * one-way lock. In every case reboot instead of launching a primary
			 * whose fault evidence could not be made durable.
			 */
			if (input.recovery_is_present && input.recovery_signature_valid &&
			    input.recovery_matches_record && input.recovery_differs_from_primary &&
			    otafleet_rollback_mark_manual_recovery(&record)) {
				if (boot_set_pending(1) == 0) {
					(void)otafleet_rollback_flash_save(&record);
				}
			}
			sys_reboot(SYS_REBOOT_COLD);
		}
	}
	return 0;
}

SYS_INIT(crash_rollback_guard, APPLICATION, 0);
