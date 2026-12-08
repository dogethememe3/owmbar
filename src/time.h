/* Time formatting helpers. */
#ifndef OWMBAR_TIME_H
#define OWMBAR_TIME_H

#include <stddef.h>
#include <time.h>

void fmt_time(const struct tm *tm, int use24, char *out, size_t n);
void fmt_unix(time_t ts, int use24, char *out, size_t n);
void fmt_hour(const struct tm *tm, int use24, char *out, size_t n);
int fmt_now(int use24, const char *fmt, char *out, size_t n);

#endif
