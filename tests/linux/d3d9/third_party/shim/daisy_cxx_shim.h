/* The demo includes <cmath>, <cstdio>, <cstdlib> and <cstdint>. This target has no C++ standard
 * library - there is no libc++ built for x86_64-pc-windows-msvc here and no C++ runtime to link -
 * so these are the C functions those headers would have brought in, declared against the same
 * msvcrt the fixtures already import. Third party code then compiles unchanged.
 */
#pragma once
#ifndef DAISY_CXX_TYPES
#define DAISY_CXX_TYPES
typedef signed char int8_t; typedef unsigned char uint8_t;
typedef short int16_t; typedef unsigned short uint16_t;
typedef int int32_t; typedef unsigned int uint32_t;
typedef long long int64_t; typedef unsigned long long uint64_t;
#endif
typedef unsigned long long size_t_shim;
#ifdef __cplusplus
extern "C" {
#endif
float sqrtf(float);
float cosf(float);
float sinf(float);
float tanf(float);
int printf(const char *, ...);
int atoi(const char *);
char *getenv(const char *);
void *memcpy(void *, const void *, unsigned long long);
void *memset(void *, int, unsigned long long);
#ifdef __cplusplus
}
#endif
