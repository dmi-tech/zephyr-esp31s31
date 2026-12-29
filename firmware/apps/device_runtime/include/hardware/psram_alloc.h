#pragma once
#include <stddef.h>
void *robot_psram_malloc(size_t n);
void *robot_psram_calloc(size_t n, size_t size);
void robot_psram_free(void *p);
