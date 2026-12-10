/* String helpers. */
#ifndef OWMBAR_STR_H
#define OWMBAR_STR_H

#include <stddef.h>

int append(char *buf, size_t size, int pos, const char *s);
size_t utf8_charlen(const char *s);
void pad_left(char *out, size_t n, const char *s, int w);
void pad_right(char *out, size_t n, const char *s, int w);
int hexval(int c); /* value of a hex digit, or -1 */

#endif
