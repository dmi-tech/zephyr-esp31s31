# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20)
get_filename_component(runtime "../../../../" ABSOLUTE)
set(KCONFIG_ROOT "${runtime}/config/Kconfig.robot")
option(DMI_PANEL_TEST "Use a memory display and real companion UI" OFF)
option(DMI_PANEL_SPI "Observe S31 display commands on native_sim SPI" OFF)
if(DMI_PANEL_SPI OR DMI_PANEL_TEST)
  set(board_display "${runtime}/boards/st7796s.overlay")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${board_display}")
  file(READ "${board_display}" overlay)
  string(REGEX MATCH "panel: display@0 [^{]*[{][^{}]+[}];" s31_panel "${overlay}")
  if(NOT s31_panel)
    message(FATAL_ERROR "Cannot isolate the S31 panel node from ${board_display}")
  endif()
  string(REGEX MATCH "mipi-max-frequency[ \t]*=[ \t]*<([0-9]+)>" frequency "${s31_panel}")
  if(NOT frequency)
    message(FATAL_ERROR "Cannot read the SPI clock from ${board_display}")
  endif()
  set(panel_hz "${CMAKE_MATCH_1}")
  if(NOT "${DMI_PANEL_HZ}" STREQUAL "")
    if(NOT DMI_PANEL_HZ MATCHES "^[1-9][0-9]*$" OR DMI_PANEL_HZ GREATER panel_hz)
      message(FATAL_ERROR "Panel timing exceeds the board clock limit")
    endif()
    string(REPLACE "${frequency}" "mipi-max-frequency = <${DMI_PANEL_HZ}>" s31_panel "${s31_panel}")
    set(panel_hz "${DMI_PANEL_HZ}")
  endif()
endif()
if(DMI_PANEL_SPI)
  set(DMI_PANEL_TEST ON)
  configure_file(spi.overlay.in "${CMAKE_CURRENT_BINARY_DIR}/spi.overlay" @ONLY)
  set(EXTRA_CONF_FILE "${CMAKE_CURRENT_SOURCE_DIR}/panel.conf;${CMAKE_CURRENT_SOURCE_DIR}/spi.conf")
  set(EXTRA_DTC_OVERLAY_FILE "${CMAKE_CURRENT_BINARY_DIR}/spi.overlay")
elseif(DMI_PANEL_TEST)
  set(EXTRA_CONF_FILE "${CMAKE_CURRENT_SOURCE_DIR}/panel.conf")
  set(EXTRA_DTC_OVERLAY_FILE "${CMAKE_CURRENT_SOURCE_DIR}/panel.overlay")
endif()
if(DMI_PANEL_TEST AND DMI_PANEL_SCHEDULE)
  list(APPEND EXTRA_CONF_FILE "${DMI_PANEL_SCHEDULE}")
endif()
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(dmis31_session)
if(NOT CONFIG_ARCH_POSIX)
  message(FATAL_ERROR "The voice session fixture is for native_sim only")
endif()
foreach(component application audio audio/edge hardware network storage face/lcd voice/session)
  target_include_directories(app PRIVATE "${runtime}/include/${component}")
endforeach()
set(scripts "${runtime}/../../scripts")
set(readings "${CMAKE_CURRENT_BINARY_DIR}/readings.h")
add_custom_command(OUTPUT "${readings}"
  COMMAND ${PYTHON_EXECUTABLE} -B "${scripts}/robot_lessons.py" "${readings}"
  DEPENDS "${runtime}/assets/lessons/stories.txt" "${runtime}/assets/lessons/interface.json"
          "${runtime}/assets/lessons/themes.txt" "${scripts}/robot_lessons.py" VERBATIM)
target_include_directories(app PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_sources(app PRIVATE "${readings}"
  "${runtime}/src/application/practice.c"
  "${runtime}/src/application/lesson.c"
  "${runtime}/src/storage/progress.c"
  "${runtime}/src/storage/lesson_store.c"
  "${runtime}/src/application/companion_main.c"
  "${runtime}/src/voice/session/voice_session.c"
  "${runtime}/src/audio/edge/audio.c"
  "${runtime}/src/audio/edge/features.c"
  "${runtime}/src/audio/edge/listener.c"
  "${runtime}/src/face/lcd/behavior.c")
target_sources_ifdef(CONFIG_DMIS31_TURN_AUDIO app PRIVATE "${runtime}/src/audio/turn_stream.c")

if(DMI_PANEL_TEST)
  target_compile_definitions(app PRIVATE PANEL_HZ=${panel_hz})
  set(lcd "${runtime}/assets/lcd")
  set(style "${CMAKE_CURRENT_BINARY_DIR}/lcd_style.h")
  set(atlas "${CMAKE_CURRENT_BINARY_DIR}/lcd_atlas.h")
  add_custom_command(OUTPUT "${style}"
    COMMAND ${PYTHON_EXECUTABLE} -B "${scripts}/robot_lcd.py" "${lcd}/layout.json" "${style}"
    DEPENDS "${scripts}/robot_lcd.py" "${lcd}/layout.json" VERBATIM)
  add_custom_command(OUTPUT "${atlas}"
    COMMAND ${PYTHON_EXECUTABLE} -c
      "import lzma,sys,pathlib;pathlib.Path(sys.argv[2]).write_bytes(lzma.open(sys.argv[1]).read())"
      "${lcd}/lcd_atlas.h.xz" "${atlas}" DEPENDS "${lcd}/lcd_atlas.h.xz" VERBATIM)
  target_include_directories(app PRIVATE "${runtime}/include/display")
  if(DMI_PANEL_SPI)
    target_sources(app PRIVATE panel_spi.c "${runtime}/src/display/disp_backend_spi.c")
  endif()
  target_sources(app PRIVATE panel.c dialogue.c bridge.c "${atlas}" "${style}"
    "${runtime}/src/application/companion_ui.c"
    "${runtime}/src/face/lcd/face_lvgl.c"
    "${runtime}/src/face/lcd/subtitles.c")
else()
  target_sources(app PRIVATE session.c)
endif()
