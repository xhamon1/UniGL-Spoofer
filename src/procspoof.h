#pragma once
#include <stddef.h>
#include <stdint.h>

char *patch_cpuinfo(const char *src, size_t len, const char *hardware, size_t *out_len);
char *patch_meminfo(const char *src, size_t len, uint32_t total_kb, size_t *out_len);
