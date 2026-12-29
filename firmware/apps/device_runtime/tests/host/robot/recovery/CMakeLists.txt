# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(dmis31_recovery)
if(NOT CONFIG_ARCH_POSIX)
  message(FATAL_ERROR "This test application is for native_sim only")
endif()
get_filename_component(runtime "../../../../" ABSOLUTE)
set(ota "${runtime}/../ota/integration")
# Use just the version header from this profile, never the target's full include tree.
configure_file("${RECOVERY_VERSION_HEADER}" "baseline/zephyr/app_version.h" COPYONLY)
file(READ "${RECOVERY_VERSION_HEADER}" release_header)
if(release_header MATCHES "zephyr/dialogue_version.h")
  get_filename_component(version_dir "${RECOVERY_VERSION_HEADER}" DIRECTORY)
  configure_file("${version_dir}/dialogue_version.h" "baseline/zephyr/dialogue_version.h" COPYONLY)
endif()
target_include_directories(app PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/baseline")
target_sources(app PRIVATE "${ota}/src/dmis31_update.c")
target_include_directories(app PRIVATE "${ota}/include")
foreach(component audio network storage face/lcd voice/session)
  target_include_directories(app PRIVATE "${runtime}/include/${component}")
endforeach()
target_compile_definitions(app PRIVATE DMIS31_IMAGE_ID="${RECOVERY_PROFILE}")
if(RECOVERY_DIALOGUE_CONFIG)
  if(NOT CONFIG_NET_NATIVE_OFFLOADED_SOCKETS OR NOT CONFIG_NET_SOCKETS_SOCKOPT_TLS)
    message(FATAL_ERROR "The loopback dialogue check requires NSOS and Zephyr TLS")
  endif()
  # Import timing and storage geometry from the target. Never import the
  # deployment hostname, hardware drivers or live provisioning record.
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${RECOVERY_DIALOGUE_CONFIG}")
  file(STRINGS "${RECOVERY_DIALOGUE_CONFIG}" policy REGEX
    "^CONFIG_DMIS31_([A-Z0-9_]+=(0x[0-9a-fA-F]+|[0-9]+)|(AUTO_UPDATE|LINK_CHECK|TURN_AUDIO)=y|STATUS_LABEL=.+)$")
  foreach(setting IN LISTS policy)
    # These are already passed to Zephyr's Kconfig through the test fragment.
    if(setting MATCHES "^CONFIG_DMIS31_UPDATE_(SECONDS|PACKET_MS)=")
      continue()
    endif()
    string(REGEX REPLACE "=y$" "=1" setting "${setting}")
    target_compile_definitions(app PRIVATE "${setting}")
  endforeach()
  target_compile_definitions(app PRIVATE CONFIG_DMIS31_UPDATE_HOST="localhost")
  foreach(component application audio/edge hardware)
    target_include_directories(app PRIVATE "${runtime}/include/${component}")
  endforeach()
  target_sources(app PRIVATE standby.c
    "${runtime}/src/application/companion_main.c"
    "${runtime}/src/network/voice_link.c"
    "${runtime}/src/storage/robot_profile.c"
    "${runtime}/src/voice/session/voice_session.c"
    "${runtime}/src/voice/session/wire.c"
    "${runtime}/src/audio/edge/audio.c"
    "${runtime}/src/audio/edge/features.c"
    "${runtime}/src/audio/edge/listener.c"
    "${runtime}/src/audio/turn_stream.c"
    "${runtime}/src/face/lcd/behavior.c")
  set_source_files_properties("${runtime}/src/network/voice_link.c"
    PROPERTIES COMPILE_DEFINITIONS "_GNU_SOURCE")
  set_source_files_properties("${runtime}/src/application/companion_main.c"
    PROPERTIES COMPILE_DEFINITIONS "sys_reboot=standby_reboot")
else()
  target_sources(app PRIVATE writer.c cut.c)
endif()
