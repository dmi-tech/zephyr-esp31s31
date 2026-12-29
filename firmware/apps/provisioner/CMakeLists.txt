cmake_minimum_required(VERSION 3.20.0)

message(FATAL_ERROR "S3 provisioner disabled for DMIS31. Use scripts/provision_dmis31.py offline.")
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(otafleet_mcu_provisioner)

include(${CMAKE_CURRENT_SOURCE_DIR}/../ota/core/core.cmake)
otafleet_ota_state(app)
include(${CMAKE_CURRENT_SOURCE_DIR}/../ota/core/watchdog.cmake)
otafleet_ota_watchdog(app)
include(${CMAKE_CURRENT_SOURCE_DIR}/../ota/provisioning/module.cmake)
otafleet_ota_provisioning_api(app)

if(NOT DEFINED OTAFLEET_PROVISIONING_BUNDLE_DIR AND
   DEFINED ENV{OTAFLEET_PROVISIONING_BUNDLE_DIR})
  set(OTAFLEET_PROVISIONING_BUNDLE_DIR
      "$ENV{OTAFLEET_PROVISIONING_BUNDLE_DIR}")
endif()

if(NOT DEFINED OTAFLEET_PROVISIONING_BUNDLE_DIR OR
   NOT IS_ABSOLUTE "${OTAFLEET_PROVISIONING_BUNDLE_DIR}" OR
   NOT EXISTS "${OTAFLEET_PROVISIONING_BUNDLE_DIR}/otafleet_provisioning_bundle.h")
  message(FATAL_ERROR
    "OTAFLEET_PROVISIONING_BUNDLE_DIR must be an absolute directory containing otafleet_provisioning_bundle.h")
endif()

target_include_directories(app PRIVATE
  "${OTAFLEET_PROVISIONING_BUNDLE_DIR}")
target_sources(app PRIVATE src/main.c)

if(DEFINED ENV{OTAFLEET_IDENTITY_REBIND_FROM} AND
   DEFINED ENV{OTAFLEET_IDENTITY_REBIND_TO})
  target_compile_definitions(app PRIVATE
    OTAFLEET_IDENTITY_REBIND_ONLY=1
    OTAFLEET_IDENTITY_REBIND_FROM="$ENV{OTAFLEET_IDENTITY_REBIND_FROM}"
    OTAFLEET_IDENTITY_REBIND_TO="$ENV{OTAFLEET_IDENTITY_REBIND_TO}")
endif()
