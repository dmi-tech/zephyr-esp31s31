# The demo shares the robot renderer and playback path, with no provisioning.
if(CONFIG_NETWORKING OR CONFIG_BOOTLOADER_MCUBOOT)
  message(FATAL_ERROR "The offline demo is for direct boot only")
endif()
set(scripts "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts")
set(gen "${CMAKE_CURRENT_BINARY_DIR}")
set(atlas "${CMAKE_CURRENT_SOURCE_DIR}/assets/lcd/lcd_atlas.h.xz")
set(pcm "$ENV{DMIS31_DEMO_PCM}")
add_custom_command(OUTPUT ${gen}/lcd_style.h
  COMMAND ${PYTHON_EXECUTABLE} -B "${scripts}/robot_lcd.py"
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/lcd/layout.json" "${gen}/lcd_style.h"
  DEPENDS assets/lcd/layout.json "${scripts}/robot_lcd.py" VERBATIM)
add_custom_command(OUTPUT ${gen}/lcd_atlas.h ${gen}/demo_pcm.h
  COMMAND ${PYTHON_EXECUTABLE} -B "${scripts}/demo_assets.py" "${atlas}" "${gen}" "${pcm}"
  DEPENDS "${scripts}/demo_assets.py" include/face/lcd/interaction.g.h "${atlas}" ${pcm} VERBATIM)
target_include_directories(app PRIVATE include/face/lcd ${gen})
target_sources(app PRIVATE ${gen}/lcd_atlas.h ${gen}/lcd_style.h ${gen}/demo_pcm.h
  src/application/robot_demo.c src/display/disp_backend_spi.c
  src/face/lcd/behavior.c src/face/lcd/face_lvgl.c src/face/lcd/subtitles.c
  src/hardware/hw.c src/hardware/pin_guard.c src/hardware/psram_alloc.c
  src/audio/audio.c src/audio/denoise.c)
