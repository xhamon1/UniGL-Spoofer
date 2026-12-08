#include "procspoof.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char *patch_cpuinfo(const char *src, size_t len, const char *hardware, size_t *out_len) {
    char *out = (char *)malloc(len + strlen(hardware) + 64);
    if (!out) return nullptr;
    size_t o = 0;
    bool done = false;
    size_t i = 0;
    while (i < len) {
        const char *nl = (const char *)memchr(src + i, '\n', len - i);
        size_t end = nl ? (size_t)(nl - src) + 1 : len;
        if (!done && end - i >= 9 && !strncmp(src + i, "Hardware", 8) &&
            (src[i + 8] == '\t' || src[i + 8] == ' ' || src[i + 8] == ':')) {
            o += (size_t)snprintf(out + o, strlen(hardware) + 32, "Hardware\t: %s\n", hardware);
            done = true;
        } else {
            memcpy(out + o, src + i, end - i);
            o += end - i;
        }
        i = end;
    }
    if (!done) {
        if (o && out[o - 1] != '\n') out[o++] = '\n';
        o += (size_t)snprintf(out + o, strlen(hardware) + 32, "Hardware\t: %s\n", hardware);
    }
    out[o] = 0;
    *out_len = o;
    return out;
}

char *patch_meminfo(const char *src, size_t len, uint32_t total_kb, size_t *out_len) {
    char *out = (char *)malloc(len + 64);
    if (!out) return nullptr;
    size_t o = 0, i = 0;
    while (i < len) {
        const char *nl = (const char *)memchr(src + i, '\n', len - i);
        size_t end = nl ? (size_t)(nl - src) + 1 : len;
        if (end - i >= 9 && !strncmp(src + i, "MemTotal:", 9)) {
            o += (size_t)snprintf(out + o, 48, "MemTotal:%15u kB\n", total_kb);
        } else {
            memcpy(out + o, src + i, end - i);
            o += end - i;
        }
        i = end;
    }
    out[o] = 0;
    *out_len = o;
    return out;
}
