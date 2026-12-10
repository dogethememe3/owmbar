#define _POSIX_C_SOURCE 200809
#include <stdio.h>
#include <time.h>

#include "time.h"

/* 12-hour value (1-12) and AM/PM marker for tm; the marker is taken from the
 * current LC_TIME locale so it follows the system language */
static void fmt_12h(const struct tm *tm, int *hour_out, char *ampm, size_t ampm_n)
{
    int h = tm->tm_hour % 12;
    if (h == 0)
        h = 12;
    if (strftime(ampm, ampm_n, "%p", tm) == 0 || !ampm[0])
        snprintf(ampm, ampm_n, "%s", tm->tm_hour >= 12 ? "PM" : "AM");
    *hour_out = h;
}

/* "14:35" (24h) or "2:35 PM" (12h) from a local time */
void fmt_time(const struct tm *tm, int use24, char *out, size_t n)
{
    if (use24)
        snprintf(out, n, "%02d:%02d", tm->tm_hour, tm->tm_min);
    else {
        int h;
        char ampm[16];
        fmt_12h(tm, &h, ampm, sizeof ampm);
        snprintf(out, n, "%d:%02d %s", h, tm->tm_min, ampm);
    }
}

/* Format a Unix timestamp as a local time string ("14:35" or "2:35 PM"). */
void fmt_unix(time_t ts, int use24, char *out, size_t n)
{
    struct tm tm;
    if (!localtime_r(&ts, &tm)) {
        if (n > 0)
            out[0] = 0;
        return;
    }
    fmt_time(&tm, use24, out, n);
}

/* Current local date and time. If fmt is non-empty it is used as a strftime
 * format; otherwise the default "dd/mm hh:mm" (24h) or "dd/mm h:mm AM/PM"
 * (12h) is used. Returns the number of characters written, or -1 on failure
 * or when the result does not fit in out. */
int fmt_now(int use24, const char *fmt, char *out, size_t n)
{
    struct tm now_tm;
    time_t now_ts = time(NULL);
    if (!localtime_r(&now_ts, &now_tm))
        return -1;
    if (fmt && fmt[0]) {
        /* strftime returns 0 on failure or when the result does not fit
         * (glibc then leaves the buffer untouched), which callers would
         * otherwise render as garbage; report failure instead. */
        size_t r;
    #pragma GCC diagnostic push
    #pragma GCC diagnostic ignored "-Wformat-nonliteral"
        r = strftime(out, n, fmt, &now_tm);
    #pragma GCC diagnostic pop
        return r == 0 ? -1 : (int)r;
    }
    char upddate[16], tbuf[32];
    strftime(upddate, sizeof upddate, "%d/%m", &now_tm);
    fmt_time(&now_tm, use24, tbuf, sizeof tbuf);
    /* snprintf returns the would-be length on truncation; report failure so
     * this path matches the custom-format branch and the documented contract
     * (callers omit the timestamp instead of rendering a truncated one). */
    int r = snprintf(out, n, "%s %s", upddate, tbuf);
    return (r < 0 || (size_t)r >= n) ? -1 : r;
}

/* "01" (24h) or "1 AM" (12h) — hour only, for forecast row labels */
void fmt_hour(const struct tm *tm, int use24, char *out, size_t n)
{
    if (use24)
        snprintf(out, n, "%02d", tm->tm_hour);
    else {
        int h;
        char ampm[16];
        fmt_12h(tm, &h, ampm, sizeof ampm);
        snprintf(out, n, "%d %s", h, ampm);
    }
}
