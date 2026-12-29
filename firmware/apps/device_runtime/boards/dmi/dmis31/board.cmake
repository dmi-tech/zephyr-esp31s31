# SPDX-License-Identifier: Apache-2.0
# No auto-reset circuit on the board: enter download mode by hand (IO61 to GND
# while pressing RESET) or with the shell command "dl", and flash with
# --before no-reset.
board_runner_args(esp32 "--esp-flash-freq=80m" "--esp-flash-mode=dio")
include(${ZEPHYR_BASE}/boards/common/esp32.board.cmake)
