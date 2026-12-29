cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(wifi_remote_contract)
target_include_directories(app PRIVATE shims ../../apps/device_runtime/include
  ../../apps/ota/core/include ../../apps/ota/provisioning/include)
target_compile_definitions(app PRIVATE CONFIG_OTAFLEET_WIFI_REMOTE_CONFIG=1 CONFIG_OTAFLEET_WIFI_RUNTIME_CONFIG=1)
target_sources(app PRIVATE src/main.c ../../apps/device_runtime/src/network/ota_wifi_config.c)
