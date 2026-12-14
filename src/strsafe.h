/* strsafe.h
**
**    Bounded string helpers (strlcpy/strlcat semantics) used instead of
**    strcpy/strcat/sprintf on fixed size buffers.
**
**    This program is free software; you can redistribute it and/or modify
**    it under the terms of the GNU General Public License Version 2 as
**    published by the Free Software Foundation;
*/

#ifndef FOO_STRSAFE_H
#define FOO_STRSAFE_H

#include <stddef.h>
#include <string.h>

/* copy src into dst (size bytes), always 0-terminated; returns strlen(src) */
static inline size_t foo_strlcpy(char *dst, const char *src, size_t size)
{
    size_t len = strlen(src);
    if (size) {
        size_t n = len < size - 1 ? len : size - 1;
        memcpy(dst, src, n);
        dst[n] = 0;
    }
    return len;
}

/* append src to dst (buffer of size bytes), always 0-terminated */
static inline size_t foo_strlcat(char *dst, const char *src, size_t size)
{
    size_t dlen = strnlen(dst, size);
    if (dlen == size) return size + strlen(src);
    return dlen + foo_strlcpy(dst + dlen, src, size - dlen);
}

#endif /* FOO_STRSAFE_H */
