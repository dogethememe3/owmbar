#define _POSIX_C_SOURCE 200809
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "config.h"
#include "forecast.h"
#include "json.h"
#include "net.h"

/* --- forecast ------------------------------------------------------------ */

/* In-memory cache of the forecast; the API's grid updates every 3 hours, so
 * most hourly refreshes would refetch identical data. */
struct day_forecast cached_days[FORECAST_MAX_DAYS];
int cached_ndays = 0;
time_t cached_at = 0;
int cached_fahrenheit = -1;
char cached_lat[32] = "", cached_lon[32] = "";
/* Rain chance (0-1) of the nearest forecast block, captured at fetch time.
 * The nearest block may belong to a day the cache drops (partial first day),
 * so it cannot be read from cached_days. */
double nearest_pop = 0.0;
int nearest_pop_have = 0;
double nearest_dew = 0.0;
int nearest_dew_have = 0;

/* Whether the cached location entry is fresh enough and matches the requested
 * location; an empty cached lat marks the entry as unset. */
int loc_cache_valid(time_t at, const char *clat, const char *clon,
                    const char *lat, const char *lon, int ttl_s)
{
    return clat[0] != 0 && time(NULL) - at < ttl_s &&
           strcmp(clat, lat) == 0 && strcmp(clon, lon) == 0;
}

/* Whether the cached forecast may be reused: fresh enough (the API's grid
 * updates every 3 hours) and for the same location and units. */
int forecast_cache_valid(const char *lat, const char *lon, int fahrenheit)
{
    return cached_ndays > 0 && cached_fahrenheit == fahrenheit &&
           loc_cache_valid(cached_at, cached_lat, cached_lon, lat, lon,
                           FORECAST_CACHE_TTL);
}

/* Total precipitation today (mm), summed from the forecast's 3-hour blocks.
 * *have is set only if the forecast contains today. */
double forecast_precip_today(const struct day_forecast *days, int ndays,
                             int *have)
{
    *have = 0;
    if (ndays <= 0)
        return 0.0;
    struct tm now_tm = {0};
    time_t now_ts = time(NULL);
    if (!localtime_r(&now_ts, &now_tm))
        return 0.0;
    char today[11];
    if (!strftime(today, sizeof today, "%Y-%m-%d", &now_tm))
        return 0.0;
    double precip = 0.0;
    for (int d = 0; d < ndays; d++) {
        if (strcmp(days[d].date, today) == 0) {
            for (int b = 0; b < days[d].nblocks; b++)
                precip += days[d].blocks[b].precip;
            *have = 1;
            break;
        }
    }
    return precip;
}

/* Format a precipitation amount in mm: one decimal if less than 1 mm,
 * otherwise a whole number. Returns the number of characters written. */
int fmt_mm(double v, char *out, size_t n)
{
    if (v < 1.0)
        return snprintf(out, n, "%.1f", v);
    return snprintf(out, n, "%d", round_double(v));
}

/* 1 if the day's blocks cover the whole day: all 8 three-hour steps are
 * present. The API's blocks sit on a fixed UTC 3-hour grid, so a complete
 * local day holds exactly 8 blocks regardless of the local UTC offset — the
 * first block lands at hour offset%3, not necessarily midnight, so requiring
 * midnight would drop the table for most timezones. Partial first/last days,
 * cut off by the 120h window, hold fewer blocks. */
static int day_complete(const struct day_forecast *d)
{
    return d->nblocks == FORECAST_BLOCKS_PER_DAY;
}

/*
 * Parse the forecast list (3-hour steps) into up to 5 complete days and
 * return the number of days filled. The list can span 6 distinct dates
 * (the API's fixed 120h window can cover 6 local calendar days). Days are
 * matched by their date, so a day whose blocks all lack a temperature
 * keeps its own slot. A partial first day (its early blocks are in the
 * past and not returned by the API) is skipped; only complete days (all 8
 * three-hour blocks) are shown, so the partial last day drops out too. The
 * nearest block's rain chance (the first block of the earliest day, which
 * cache may drop as a partial day) is stored in *pop and flagged in
 * *pop_have; it is set only if the forecast has at least one valid block.
 */
static int parse_forecast_list(const struct json_value *root,
                                struct day_forecast *days,
                                double *pop, int *pop_have)
{
    struct day_forecast all[FORECAST_MAX_DATES];
    memset(all, 0, sizeof all);

    int ndays = 0;
    const struct json_value *list = json_obj_get(root, "list");
    if (list && list->type == JSON_ARRAY) {
        for (size_t e = 0; e < list->nitems; e++) {
            const struct json_value *el = list->items[e];
            double dt, temp;
            if (json_obj_num(el, "dt", &dt) != 0)
                continue;
            /* The parser only rejects non-finite numbers; reject out-of-range
             * timestamps too, since casting them to time_t is undefined
             * behavior. */
            if (dt < 0 || dt > MAX_TIMESTAMP)
                continue;
            time_t ts = (time_t)dt;
            struct tm tmt;
            if (!localtime_r(&ts, &tmt))
                continue;

            char date[11];
            if (!strftime(date, sizeof date, "%Y-%m-%d", &tmt))
                continue;

            int i = -1;
            for (int d = 0; d < FORECAST_MAX_DATES; d++) {
                if (all[d].date[0] && strcmp(all[d].date, date) == 0) {
                    i = d;
                    break;
                }
            }
            if (i == -1 && ndays < FORECAST_MAX_DATES) {
                for (int d = 0; d < FORECAST_MAX_DATES; d++)
                    if (!all[d].date[0]) {
                        i = d;
                        ndays++;
                        snprintf(all[i].date, sizeof all[i].date, "%s", date);
                        all[i].tmt = tmt;
                        break;
                    }
            }
            if (i == -1)
                continue;

            if (json_obj_num(json_obj_get(el, "main"), "temp", &temp) != 0)
                continue;
            const struct json_value *w = json_obj_get(el, "weather");
            const char *icon = NULL;
            if (w && w->type == JSON_ARRAY && w->nitems > 0)
                icon = json_obj_str(w->items[0], "icon");

            if (all[i].nblocks < FORECAST_BLOCKS_PER_DAY) {
                struct forecast_block *blk = &all[i].blocks[all[i].nblocks];
                blk->tmt = tmt;
                blk->temp = temp;
                blk->pop = 0;
                json_obj_num(el, "pop", &blk->pop);
                /* Precipitation amount (mm) for this 3-hour block: the API
                 * reports it as rain.3h / snow.3h (null when dry). */
                blk->precip = 0;
                const struct json_value *rain = json_obj_get(el, "rain");
                if (rain && rain->type == JSON_OBJECT)
                    json_obj_num(rain, "3h", &blk->precip);
                const struct json_value *snow = json_obj_get(el, "snow");
                if (snow && snow->type == JSON_OBJECT) {
                    double snow_mm;
                    if (json_obj_num(snow, "3h", &snow_mm) == 0)
                        blk->precip += snow_mm;
                }
                /* Optional per-block metrics shown when selected via
                 * forecast-fields; default to 0 when the API omits them. */
                blk->wind = 0;
                blk->gust = 0;
                const struct json_value *wind = json_obj_get(el, "wind");
                if (wind && wind->type == JSON_OBJECT) {
                    json_obj_num(wind, "speed", &blk->wind);
                    json_obj_num(wind, "gust", &blk->gust);
                }
                blk->feels_like = 0;
                blk->humidity = 0;
                const struct json_value *mn = json_obj_get(el, "main");
                if (mn && mn->type == JSON_OBJECT) {
                    json_obj_num(mn, "feels_like", &blk->feels_like);
                    json_obj_num(mn, "humidity", &blk->humidity);
                    blk->ok_dew = json_obj_num(mn, "dew_point", &blk->dew) == 0;
                }
                snprintf(blk->icon, sizeof blk->icon, "%s", icon ? icon : "");
                all[i].nblocks++;
            }
        }
    }

    /* Capture the nearest block's rain chance and dew point. The nearest
     * block is the first block of the earliest day, which the cache may drop
     * if it is a partial day, so it cannot be read from `days` later. */
    if (all[0].nblocks > 0) {
        *pop = all[0].blocks[0].pop;
        *pop_have = 1;
        nearest_dew = all[0].blocks[0].dew;
        nearest_dew_have = all[0].blocks[0].ok_dew;
    }

    /* Daily high/low: max/min of the block temperatures for that day (the
     * API's temp_max/temp_min are per-block values, not daily). */
    for (int d = 0; d < ndays; d++) {
        if (all[d].nblocks == 0)
            continue;
        double hi = -1e308, lo = 1e308;
        for (int b = 0; b < all[d].nblocks; b++) {
            if (all[d].blocks[b].temp > hi)
                hi = all[d].blocks[b].temp;
            if (all[d].blocks[b].temp < lo)
                lo = all[d].blocks[b].temp;
        }
        all[d].tmax = hi;
        all[d].tmin = lo;
        all[d].ok_tmax = all[d].ok_tmin = 1;
    }

    /* The API's fixed 120h window is not aligned to local day boundaries, so
     * the first and the last day are usually partial. Show only complete
     * days. */
    int result = 0;
    for (int d = 0; d < ndays && result < FORECAST_MAX_DAYS; d++) {
        if (!day_complete(&all[d]))
            continue;
        days[result++] = all[d];
    }
    return result;
}

/*
 * Fetch the 5-day forecast (3-hour steps) and store every block for up to
 * 6 distinct dates (the API's fixed 120h window can span 6 local calendar
 * days). Returns the number of days filled (0-5).
 */
int fetch_forecast(const char *host, const char *port, const char *path,
                    struct day_forecast *days, int timeout_s)
{
    /* Reset the nearest-block rain chance; it is set below only on success. */
    char *body;
    nearest_pop_have = 0;
    nearest_dew_have = 0;
    if (fetch_json(host, port, path, &body, NULL, timeout_s) != 0)
        return 0;

    struct json_value *root = NULL;
    if (json_parse(body, strlen(body), &root) != 0) {
        free(body);
        return 0;
    }
    int ndays = parse_forecast_list(root, days, &nearest_pop, &nearest_pop_have);
    json_free(root);
    free(body);
    return ndays;
}

/*
 * Load the forecast into days, honoring no_forecast, the in-memory cache and
 * refresh_forecast; returns the number of days loaded (0-FORECAST_MAX_DAYS).
 * Runs regardless of the tooltip mode so the %r and %p format placeholders
 * always have forecast data to work with.
 */
int load_forecast(const struct config *cfg, int fahrenheit, const char *lang,
                  const char *lat, const char *lon, struct day_forecast *days)
{
    if (cfg->no_forecast)
        return 0;
    if (!cfg->refresh_forecast && forecast_cache_valid(lat, lon, fahrenheit)) {
        memcpy(days, cached_days, sizeof cached_days);
        return cached_ndays;
    }
    char fquery[512];
    if (build_query("/data/2.5/forecast", lat, lon, cfg->api_key, fahrenheit, lang,
                    fquery, sizeof fquery) != 0)
        return 0;
    int ndays = fetch_forecast(HOST, PORT, fquery, days, cfg->timeout_s);
    if (ndays > 0) {
        memcpy(cached_days, days, sizeof cached_days);
        cached_ndays = ndays;
        cached_at = time(NULL);
        cached_fahrenheit = fahrenheit;
        snprintf(cached_lat, sizeof cached_lat, "%s", lat);
        snprintf(cached_lon, sizeof cached_lon, "%s", lon);
    }
    return ndays;
}
