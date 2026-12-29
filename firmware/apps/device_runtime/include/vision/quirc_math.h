/*
 * Forced into quirc's sources by the build (they stay unmodified). quirc
 * rounds pixel positions with rint(), a double: without a double FPU that was
 * 80 % of the time to read a card. Same result here in float, with one FPU
 * instruction (round to nearest, ties to even).
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef DMIS31_QUIRC_MATH_H
#define DMIS31_QUIRC_MATH_H

#include <math.h>

static inline float quirc_rint(float x)
{
#ifdef __riscv_flen
	int i;

	__asm__("fcvt.w.s %0, %1, rne" : "=r"(i) : "f"(x));
	return (float)i;
#else
	return rintf(x);
#endif
}

#define rint(x) quirc_rint(x)
#define fabs(x) fabsf(x)

#endif
