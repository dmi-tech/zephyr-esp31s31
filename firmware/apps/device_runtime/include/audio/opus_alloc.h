#pragma once
#include "psram_alloc.h"
#define OVERRIDE_OPUS_ALLOC
#define OVERRIDE_OPUS_FREE
#define opus_alloc robot_psram_malloc
#define opus_free robot_psram_free
