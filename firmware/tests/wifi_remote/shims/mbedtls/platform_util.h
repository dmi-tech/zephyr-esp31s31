/* Test-only secure wipe substitute; no production include path uses this. */
#ifndef TEST_MBEDTLS_PLATFORM_UTIL_H
#define TEST_MBEDTLS_PLATFORM_UTIL_H
#include <stddef.h>
static inline void mbedtls_platform_zeroize(void *buffer, size_t length)
{
	volatile unsigned char *p = buffer;
	while (length-- != 0U) {
		*p++ = 0U;
	}
}
#endif
