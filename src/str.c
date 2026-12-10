#define _POSIX_C_SOURCE 200809
#include <string.h>

#include "str.h"

/* append s to buf at pos, bounded; returns new position */
int append(char *buf, size_t size, int pos, const char *s)
{
    if ((size_t)pos >= size)
        return pos;
    size_t l = strlen(s);
    if ((size_t)pos + l + 1 > size)
        l = size - (size_t)pos - 1;
    if (l > 0)
        memcpy(buf + pos, s, l);
    buf[pos + (int)l] = 0;
    return pos + (int)l;
}

/* Number of UTF-8 characters in s. */
size_t utf8_charlen(const char *s)
{
    size_t n = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if ((*p & 0xC0) == 0x80)
            continue; /* continuation byte */
        n++;
    }
    return n;
}

/* Left-align s in out, space-padded to width w (bounded by n bytes). */
void pad_left(char *out, size_t n, const char *s, int w)
{
    if (n == 0)
        return;
    size_t bytes = strlen(s);
    if (bytes > n - 1)
        bytes = n - 1;
    size_t chars = utf8_charlen(s);
    size_t total = (size_t)w;
    if (chars > total)
        chars = total;
    if (total > n - 1)
        total = n - 1;
    size_t pad = (total > chars) ? total - chars : 0;
    if (bytes + pad > n - 1)
        pad = n - 1 - bytes;
    memcpy(out, s, bytes);
    for (size_t i = bytes; i < bytes + pad; i++)
        out[i] = ' ';
    out[bytes + pad] = 0;
}

/* Right-align s in out, space-padded on the left to width w (bounded by n
 * bytes); the mirror image of pad_left. */
void pad_right(char *out, size_t n, const char *s, int w)
{
    if (n == 0)
        return;
    size_t bytes = strlen(s);
    if (bytes > n - 1)
        bytes = n - 1;
    size_t chars = utf8_charlen(s);
    size_t total = (size_t)w;
    if (chars > total)
        chars = total;
    if (total > n - 1)
        total = n - 1;
    size_t pad = (total > chars) ? total - chars : 0;
    if (pad + bytes > n - 1)
        pad = n - 1 - bytes;
    for (size_t i = 0; i < pad; i++)
        out[i] = ' ';
    memcpy(out + pad, s, bytes);
    out[pad + bytes] = 0;
}

/* Return the value of a hex digit, or -1 if not a hex digit. */
int hexval(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}
