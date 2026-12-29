CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -pedantic -O2
CPPFLAGS += -I../../include
OTA_CORE := ../../../../apps/ota/core
CPPFLAGS += -I$(OTA_CORE)/include
CPPFLAGS += -I../../../../apps/ota/provisioning/include
CPPFLAGS += -Ishims
CPPFLAGS += -I../../../../../bootloader/mcuboot/ext/fiat/include
CPPFLAGS += -I../../../../../bootloader/mcuboot/ext/tinycrypt/lib/include
CPPFLAGS += -I../../../../../bootloader/mcuboot/ext/tinycrypt-sha512/lib/include

CONTRACT_SOURCES := test_ota_contract.c $(OTA_CORE)/src/ota_contract.c $(OTA_CORE)/src/ota_durable_state.c
CONTRACT_SOURCES += $(OTA_CORE)/src/ota_ed25519.c
CONTRACT_SOURCES += $(OTA_CORE)/src/ota_recovery_policy.c
MULTICORE_SOURCES := test_multicore_boot.c ../../src/boot/ota_multicore_boot.c
WATCHDOG_SOURCES := $(OTA_CORE)/tests/host/test_watchdog_policy.c $(OTA_CORE)/src/ota_watchdog_policy.c
BOOT_POLICY_SOURCES := test_boot_policy.c ../../src/boot/ota_boot_policy.c
TEST_BOOT_DEADLINE_SOURCES := test_test_boot_deadline.c
TEST_BOOT_DEADLINE_SOURCES += ../../src/boot/ota_test_boot_deadline.c
TEST_BOOT_DEADLINE_SOURCES += ../../src/rollback/ota_crash_rollback.c
CRASH_ROLLBACK_SOURCES := test_crash_rollback.c ../../src/rollback/ota_crash_rollback.c
ROLLBACK_JOURNAL_SOURCES := test_rollback_journal.c
ROLLBACK_JOURNAL_SOURCES += ../../src/rollback/ota_crash_rollback.c
ROLLBACK_JOURNAL_SOURCES += ../../src/rollback/ota_rollback_journal.c
RECOVERY_VAULT_POLICY_SOURCES := test_recovery_vault_policy.c
RECOVERY_VAULT_POLICY_SOURCES += ../../src/rollback/ota_crash_rollback.c
IMAGE_FINGERPRINT_SOURCES := test_image_fingerprint.c
IMAGE_FINGERPRINT_SOURCES += ../../src/image/ota_image_fingerprint.c
PROFILE_HEALTH_SOURCES := test_profile_health_policy.c
PROFILE_HEALTH_SOURCES += ../../src/profile/profile_health_policy.c
SOURCES += ../../../../../bootloader/mcuboot/ext/fiat/src/curve25519.c
SOURCES += ../../../../../bootloader/mcuboot/ext/tinycrypt/lib/source/utils.c
SOURCES += ../../../../../bootloader/mcuboot/ext/tinycrypt-sha512/lib/source/sha512.c
TARGETS := test_ota_contract test_multicore_boot
TARGETS += test_watchdog_policy test_boot_policy
TARGETS += test_test_boot_deadline
TARGETS += test_crash_rollback
TARGETS += test_rollback_journal
TARGETS += test_recovery_vault_policy
TARGETS += test_image_fingerprint
TARGETS += test_profile_health_policy
TARGETS += test_wifi_config
TARGETS += test_wifi_runtime
TARGETS += test_wifi_setup
TARGETS += test_wifi_setup_passphrase

.PHONY: all test clean

all: $(TARGETS)

test_ota_contract: $(CONTRACT_SOURCES) $(SOURCES)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CONTRACT_SOURCES) $(SOURCES) -o $@

test_multicore_boot: $(MULTICORE_SOURCES)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(MULTICORE_SOURCES) -o $@

test_watchdog_policy: $(WATCHDOG_SOURCES)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WATCHDOG_SOURCES) -o $@

test_boot_policy: $(BOOT_POLICY_SOURCES)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(BOOT_POLICY_SOURCES) -o $@

test_test_boot_deadline: $(TEST_BOOT_DEADLINE_SOURCES)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(TEST_BOOT_DEADLINE_SOURCES) -o $@

test_crash_rollback: $(CRASH_ROLLBACK_SOURCES)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CRASH_ROLLBACK_SOURCES) -o $@

test_rollback_journal: $(ROLLBACK_JOURNAL_SOURCES)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(ROLLBACK_JOURNAL_SOURCES) -o $@

test_recovery_vault_policy: $(RECOVERY_VAULT_POLICY_SOURCES)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(RECOVERY_VAULT_POLICY_SOURCES) -o $@

test_image_fingerprint: $(IMAGE_FINGERPRINT_SOURCES)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(IMAGE_FINGERPRINT_SOURCES) -o $@

test_profile_health_policy: $(PROFILE_HEALTH_SOURCES)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PROFILE_HEALTH_SOURCES) -o $@

test_wifi_config: test_wifi_config.c ../../src/network/ota_wifi_config.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@

test_wifi_runtime: test_wifi_runtime.c ../../src/network/ota_wifi_config.c ../../src/network/ota_wifi_runtime.c
	$(CC) -Iwifi_shims $(CPPFLAGS) $(CFLAGS) -DCONFIG_OTAFLEET_WIFI_RUNTIME_CONFIG=1 \
		test_wifi_runtime.c ../../src/network/ota_wifi_config.c -o $@

test_wifi_setup: test_wifi_setup.c ../../src/network/ota_wifi_setup_policy.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@

test_wifi_setup_passphrase: test_wifi_setup_passphrase.c ../../src/network/ota_wifi_setup_policy.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@

test: $(TARGETS)
	./test_ota_contract
	./test_multicore_boot
	./test_watchdog_policy
	./test_boot_policy
	./test_test_boot_deadline
	./test_crash_rollback
	./test_rollback_journal
	./test_recovery_vault_policy
	./test_image_fingerprint
	./test_profile_health_policy
	./test_wifi_config
	./test_wifi_runtime
	./test_wifi_setup
	./test_wifi_setup_passphrase

clean:
	$(RM) $(TARGETS)
