# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.28.0)
list(APPEND EXTRA_CONF_FILE "${CMAKE_CURRENT_LIST_DIR}/../../apps/device_runtime/config/robot_dhcp.conf")
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(dmis31_dhcp_acquisition)
zephyr_compile_definitions(CONFIG_DMIS31_DHCP_RETRY=1)
target_include_directories(app PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}/../../apps/device_runtime/include/network
  ${ZEPHYR_BASE}/subsys/net/lib/dhcpv4)
target_sources(app PRIVATE src/main.c)
