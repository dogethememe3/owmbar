/* 5-day forecast fetching and in-memory cache. */
#ifndef OWMBAR_FORECAST_H
#define OWMBAR_FORECAST_H

#include <time.h>

struct forecast_block {
    struct tm tmt;
    double temp;
    double pop; /* probability of precipitation (0-1) */
    double precip; /* precipitation amount (mm) */
    char icon[16];
};

struct day_forecast {
    char date[11]; /* YYYY-MM-DD */
    struct tm tmt; /* local time of the first block (for the day header) */
    int nblocks;
    struct forecast_block blocks[8];
    double tmax, tmin; /* daily high/low temperature */
    int ok_tmax, ok_tmin;
};

/* In-memory cache of the forecast; the API's grid updates every 3 hours, so
 * most hourly refreshes would refetch identical data. */
extern struct day_forecast cached_days[5];
extern int cached_ndays;
extern time_t cached_at;
extern int cached_fahrenheit;
extern char cached_lat[32], cached_lon[32];
/* Rain chance (0-1) of the nearest forecast block, captured at fetch time. */
extern double nearest_pop;
extern int nearest_pop_have;

int forecast_cache_valid(const char *lat, const char *lon, int fahrenheit);
int fetch_forecast(const char *host, const char *port, const char *path,
                   struct day_forecast *days, int timeout_s);
/* Total precipitation today (mm) from a forecast; *have is set only if the
 * forecast contains today. */
double forecast_precip_today(const struct day_forecast *days, int ndays,
                             int *have);
/* Format a precipitation amount in mm: one decimal if less than 1 mm,
 * otherwise a whole number. Returns the number of characters written. */
int fmt_mm(double v, char *out, size_t n);

#endif
