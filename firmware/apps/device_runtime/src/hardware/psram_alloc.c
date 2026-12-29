/*
 * malloc/calloc/free for quirc and vision.c, from the PSRAM heap: CMake
 * renames their calls to these (third-party code stays unmodified). The
 * card reader needs ~260 KB (frame, quirc image, zoom image), which the
 * internal SRAM cannot spare.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/multi_heap/shared_multi_heap.h>

void *robot_psram_malloc(size_t n)
{
	return shared_multi_heap_aligned_alloc(SMH_REG_ATTR_EXTERNAL, 8, n ? n : 1);
}

void *robot_psram_calloc(size_t n, size_t size)
{
	size_t total = n * size;

	if (size && total / size != n) {
		return NULL;
	}
	void *p = robot_psram_malloc(total);

	if (p) {
		memset(p, 0, total);
	}
	return p;
}

void robot_psram_free(void *p)
{
	if (p) {
		shared_multi_heap_free(p);
	}
}
