# SPDX-License-Identifier: Apache-2.0

set(OTAFLEET_AGENT_DIR ${CMAKE_CURRENT_LIST_DIR}/../../..)

target_include_directories(app PRIVATE ${OTAFLEET_AGENT_DIR}/include)
target_sources(app PRIVATE
  watchdog_fail_closed.c
  crash_rollback_guard.c
  ota_recovery_vault.c
  ${OTAFLEET_AGENT_DIR}/src/rollback/ota_crash_rollback.c
  ${OTAFLEET_AGENT_DIR}/src/image/ota_image_fingerprint.c
  ${OTAFLEET_AGENT_DIR}/src/image/ota_image_fingerprint_flash.c
  ${OTAFLEET_AGENT_DIR}/src/rollback/ota_rollback_flash.c
  ${OTAFLEET_AGENT_DIR}/src/rollback/ota_rollback_journal.c
)
