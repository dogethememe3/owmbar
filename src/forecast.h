/* 5-day forecast fetching and in-memory cache. */
#ifndef OWMBAR_FORECAST_H
#define OWMBAR_FORECAST_H

#include <time.h>

/* The API's 5-day forecast is a fixed 120h window of 3-hour steps: at most
 * 8 blocks per day, and the window can span 6 distinct local dates. */
#define FORECAST_MAX_DAYS 5       /* days shown in the table */
#define FORECAST_MAX_DATES 6      /* distinct dates the 120h window can span */
#define FORECAST_BLOCKS_PER_DAY 8 /* 3-hour steps in a day */
/* The API's grid updates every 3 hours, so refetching sooner would return
 * identical data. */
#define FORECAST_CACHE_TTL (3 * 3600)

/* Unix timestamp of 2100-01-01; API values above it are rejected as corrupt
 * so the casts to time_t are always defined. */
#define MAX_TIMESTAMP 4102444800.0

struct forecast_block {
    struct tm tmt;
    double temp;
    double pop; /* probability of precipitation (0-1) */
    double dew; /* dew point (same unit as temp) */
    int ok_dew; /* 1 when the API reported a dew point for this block */
    double precip; /* precipitation amount (mm) */
    double wind; /* wind speed (m/s) */
    double gust; /* wind gust (m/s) */
    double feels_like; /* feels-like temperature */
    double humidity; /* relative humidity (0-100) */
    char icon[16];
};

struct day_forecast {
    char date[11]; /* YYYY-MM-DD */
    struct tm tmt; /* local time of the first block (for the day header) */
    int nblocks;
    struct forecast_block blocks[FORECAST_BLOCKS_PER_DAY];
    double tmax, tmin; /* daily high/low temperature */
    int ok_tmax, ok_tmin;
};

/* In-memory cache of the forecast; the API's grid updates every 3 hours, so
 * most hourly refreshes would refetch identical data. */
extern struct day_forecast cached_days[FORECAST_MAX_DAYS];
extern int cached_ndays;
extern time_t cached_at;
extern int cached_fahrenheit;
extern char cached_lat[32], cached_lon[32];
/* Rain chance (0-1) of the nearest forecast block, captured at fetch time. */
extern double nearest_pop;
extern int nearest_pop_have;
/* Dew point of the nearest forecast block, captured at fetch time. */
extern double nearest_dew;
extern int nearest_dew_have;

int forecast_cache_valid(const char *lat, const char *lon, int fahrenheit);
int fetch_forecast(const char *host, const char *port, const char *path,
                   struct day_forecast *days, int timeout_s);
struct config;
/* Is a cached location entry (keyed by at/lat/lon) still fresh and matching
 * the requested location? Used by both the forecast and air quality caches. */
int loc_cache_valid(time_t at, const char *clat, const char *clon,
                    const char *lat, const char *lon, int ttl_s);
/* Load the forecast into days; returns the number of days loaded
 * (0-FORECAST_MAX_DAYS). Sets nearest_pop/nearest_pop_have for the %r
 * placeholder. */
int load_forecast(const struct config *cfg, int fahrenheit, const char *lang,
                  const char *lat, const char *lon, struct day_forecast *days);
/* Total precipitation today (mm) from a forecast; *have is set only if the
 * forecast contains today. */
double forecast_precip_today(const struct day_forecast *days, int ndays,
                             int *have);
/* Format a precipitation amount in mm: one decimal if less than 1 mm,
 * otherwise a whole number. Returns the number of characters written. */
int fmt_mm(double v, char *out, size_t n);

#endif
