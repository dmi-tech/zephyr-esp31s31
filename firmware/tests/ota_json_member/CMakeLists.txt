cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(otafleet_esp32s3_ota_json_member)

target_include_directories(app PRIVATE ../../apps/ota/transport/include)
target_sources(app PRIVATE
    src/main.c
    ../../apps/ota/transport/src/ota_json_member.c
)
