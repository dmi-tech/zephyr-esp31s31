# SPDX-License-Identifier: Apache-2.0
# Keep the pinned loader, main, validation and swap. Replace only the CPU jump.
if(NOT CONFIG_ARCH_POSIX)
  message(FATAL_ERROR "The recovery fixture is for native_sim only")
endif()
set_source_files_properties(arch/default.c PROPERTIES HEADER_FILE_ONLY ON)
target_sources(app PRIVATE "${CMAKE_CURRENT_LIST_DIR}/handoff.c" "${CMAKE_CURRENT_LIST_DIR}/cut.c")
