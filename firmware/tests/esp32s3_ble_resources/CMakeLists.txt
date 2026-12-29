# Build-only module. Never include in the release board/profile matrix.
zephyr_library()
zephyr_library_sources(probe.c)
