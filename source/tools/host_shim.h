// strlcpy / strlcat for host builds of the previews (Windows' C library has neither). -include it.
#pragma once
#include <string.h>
static inline size_t strlcpy(char *d, const char *s, size_t n) {
    size_t l = strlen(s);
    if (n) { size_t k = l < n - 1 ? l : n - 1; memcpy(d, s, k); d[k] = 0; }
    return l;
}
static inline size_t strlcat(char *d, const char *s, size_t n) {
    size_t dl = strnlen(d, n);
    return dl == n ? n + strlen(s) : dl + strlcpy(d + dl, s, n - dl);
}
