if(CONFIG_DMIS31_AUDIO_CHECK)
  if(NOT DMIS31_LAB STREQUAL "robot-dialogue" OR NOT CONFIG_BOOTLOADER_MCUBOOT)
    message(FATAL_ERROR "A supervised audio check requires signed dialogue")
  endif()
  execute_process(COMMAND ${PYTHON_EXECUTABLE} -B
    "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/dialogue_check.py"
    "${CMAKE_CURRENT_BINARY_DIR}/audio_check.g.h" COMMAND_ERROR_IS_FATAL ANY)
  target_sources(app PRIVATE src/application/audio_check.c)
else()
  file(REMOVE "${CMAKE_CURRENT_BINARY_DIR}/audio_check.g.h")
endif()

set(opus "${ZEPHYR_BASE}/../modules/lib/opus")
execute_process(COMMAND ${PYTHON_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/opus_sources.py "${opus}"
  OUTPUT_VARIABLE units OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
add_library(dmis31_opus STATIC ${units})
target_link_libraries(dmis31_opus PRIVATE zephyr_interface)
target_include_directories(dmis31_opus PUBLIC "${opus}/include" PRIVATE
  "${opus}" "${opus}/silk" "${opus}/silk/fixed" "${opus}/celt" include/hardware)
target_compile_definitions(dmis31_opus PRIVATE OPUS_BUILD FIXED_POINT VAR_ARRAYS DISABLE_FLOAT_API HAVE_LRINTF)
target_compile_options(dmis31_opus PRIVATE -include${CMAKE_CURRENT_SOURCE_DIR}/include/audio/opus_alloc.h -Os -Wno-double-promotion)
target_link_libraries(app PRIVATE dmis31_opus)
target_compile_definitions(app PRIVATE DMI_OPUS_ENABLED)
set(atlas ${CMAKE_CURRENT_SOURCE_DIR}/assets/lcd/lcd_atlas.h.xz)
set(lcd_style ${CMAKE_CURRENT_SOURCE_DIR}/assets/lcd/layout.json)
set(lcd_tool ${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/robot_lcd.py)
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/lcd_style.h
  COMMAND ${PYTHON_EXECUTABLE} -B "${lcd_tool}" "${lcd_style}" "${CMAKE_CURRENT_BINARY_DIR}/lcd_style.h"
  DEPENDS "${lcd_tool}" "${lcd_style}" VERBATIM)
target_sources(app PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/lcd_style.h)
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/lcd_atlas.h
  COMMAND ${PYTHON_EXECUTABLE} -c "import lzma,sys,pathlib;pathlib.Path(sys.argv[2]).write_bytes(lzma.open(sys.argv[1]).read())"
  "${atlas}" "${CMAKE_CURRENT_BINARY_DIR}/lcd_atlas.h" DEPENDS "${atlas}" VERBATIM)
target_include_directories(app PRIVATE include/face/lcd include/voice/session include/audio/edge ${CMAKE_CURRENT_BINARY_DIR})
target_sources(app PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/lcd_atlas.h
  src/face/lcd/behavior.c src/face/lcd/face_lvgl.c src/face/lcd/subtitles.c
  src/hardware/pin_guard.c src/hardware/hw.c src/hardware/robot_io.c src/hardware/psram_alloc.c
  src/audio/audio.c src/audio/denoise.c src/audio/vad.c src/audio/tts.c src/audio/codec.c
  src/audio/edge/audio.c src/audio/edge/features.c src/audio/edge/listener.c
  src/voice/session/voice_session.c src/voice/session/wire.c
  src/display/disp_backend_spi.c src/display/disp_backend_qspi.c src/display/display_nv3041a.c
  src/application/practice.c src/application/lesson.c src/storage/progress.c
  src/application/companion_ui.c src/application/companion_main.c src/network/network_access.c
    src/network/voice_link.c src/storage/robot_profile.c)
if(CONFIG_DMIS31_LOCAL_WAKE_IDLE)
  if(NOT CONFIG_DMIS31_WAKE_ASSET MATCHES "^[a-zA-Z0-9_]+$")
    message(FATAL_ERROR "Invalid wake asset identifier")
  endif()
  set(wake_asset "${CMAKE_CURRENT_SOURCE_DIR}/src/audio/edge/${CONFIG_DMIS31_WAKE_ASSET}.inc")
  if(NOT EXISTS "${wake_asset}" OR IS_SYMLINK "${wake_asset}")
    message(FATAL_ERROR "Missing local wake model")
  endif()
  configure_file("${wake_asset}" "${CMAKE_CURRENT_BINARY_DIR}/wake_model.inc" COPYONLY)
  target_sources(app PRIVATE src/audio/edge/local_wake.c)
endif()
target_sources_ifdef(CONFIG_DMIS31_RMII_RECOVERY app PRIVATE src/network/rmii_recovery.c)
target_sources_ifdef(CONFIG_DMIS31_RX_TRACE app PRIVATE src/network/rx_trace.c)
set_source_files_properties(src/audio/tts.c PROPERTIES COMPILE_DEFINITIONS
  "malloc=robot_psram_malloc;calloc=robot_psram_calloc;free=robot_psram_free")
if(CONFIG_BOOTLOADER_MCUBOOT)
  target_sources(app PRIVATE ../ota/integration/src/dmis31_update.c)
  target_include_directories(app PRIVATE ../ota/integration/include)
  target_compile_definitions(app PRIVATE DMIS31_IMAGE_ID="dmis31-${DMIS31_LAB}-ota")
endif()
if(CONFIG_DMIS31_FIELD_BUS)
  target_sources(app PRIVATE src/hardware/field_bus.c)
endif()
if(CONFIG_DMIS31_CAMERA_UART)
  set(qr src/vision/vision.c third_party/quirc/quirc.c third_party/quirc/identify.c
      third_party/quirc/decode.c third_party/quirc/version_db.c)
  target_sources(app PRIVATE src/hardware/camera_uart.c src/vision/card_camera.c ${qr})
  target_include_directories(app PRIVATE include/vision third_party/quirc)
  set_source_files_properties(${qr} PROPERTIES
    COMPILE_DEFINITIONS "malloc=robot_psram_malloc;calloc=robot_psram_calloc;free=robot_psram_free;QUIRC_FLOAT_TYPE=float"
    COMPILE_OPTIONS "-include${CMAKE_CURRENT_SOURCE_DIR}/include/vision/quirc_math.h")
endif()
set(scriptdir "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts")
set(book "${CMAKE_CURRENT_BINARY_DIR}/readings.h")
add_custom_command(OUTPUT "${book}"
  COMMAND ${PYTHON_EXECUTABLE} -B "${scriptdir}/robot_lessons.py" "${book}"
  DEPENDS assets/lessons/stories.txt assets/lessons/themes.txt assets/lessons/interface.json
          "${scriptdir}/robot_lessons.py" "${scriptdir}/gen_robot_voice.py" VERBATIM)
target_sources(app PRIVATE "${book}" src/storage/lesson_store.c)
if(CONFIG_DMIS31_STORY_MODEL)
  target_sources(app PRIVATE src/story/local_story.c src/story/story.c)
  target_include_directories(app PRIVATE include/story third_party/esp32-ai)
endif()
