#pragma once

#ifdef __wasm__
// Freestanding browser build, with just two imports from JS Math.
#include <stddef.h>
float cosf(float) __attribute__((import_module("math"), import_name("cos")));
float logf(float) __attribute__((import_module("math"), import_name("log")));
#define fabsf __builtin_fabsf
#define sqrtf __builtin_sqrtf
#define fmaxf __builtin_wasm_max_f32
#define fminf __builtin_wasm_min_f32
#define memset __builtin_memset
#else
#include <math.h>
#include <string.h>
#endif
