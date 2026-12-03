#define _POSIX_C_SOURCE 200809
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "forecast.h"
#include "json.h"
#include "net.h"

/* --- forecast ------------------------------------------------------------ */

/* In-memory cache of the forecast; the API's grid updates every 3 hours, so
 * most hourly refreshes would refetch identical data. */
struct day_forecast cached_days[5];
int cached_ndays = 0;
time_t cached_at = 0;
int cached_fahrenheit = -1;
char cached_lat[32] = "", cached_lon[32] = "";
/* Rain chance (0-1) of the nearest forecast block, captured at fetch time.
 * The nearest block may belong to a day the cache drops (partial first day),
 * so it cannot be read from cached_days. */
double nearest_pop = 0.0;
int nearest_pop_have = 0;

/* Whether the cached forecast may be reused: fresh enough (the API's grid
 * updates every 3 hours) and for the same location and units. */
int forecast_cache_valid(const char *lat, const char *lon, int fahrenheit)
{
    return time(NULL) - cached_at < 10800 && cached_ndays > 0 &&
           cached_fahrenheit == fahrenheit &&
           strcmp(cached_lat, lat) == 0 && strcmp(cached_lon, lon) == 0;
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
                precip += days[d].blocks[b].pod;
            *have = 1;
            break;
        }
    }
    return precip;
}

/*
 * Fetch the 5-day forecast (3-hour steps) and store every block for up to
 * 6 distinct dates (the API's fixed 120h window can span 6 local calendar
 * days). The API's grid is aligned to 3-hour UTC boundaries, so the first
 * block of each local day is the one closest to midnight (01:00 in CET).
 * A partial first day (its early blocks are in the past and not returned by
 * the API) is skipped so that every shown day starts from midnight. Only
 * complete days are returned (the partial last day is dropped).
 * Returns the number of days filled (0-5).
 */
int fetch_forecast(const char *host, const char *port, const char *path,
                    struct day_forecast *days, int timeout_s)
{
    /* Reset the nearest-block rain chance; it is set below only on success. */
    char *body;
    nearest_pop_have = 0;
    if (fetch_json(host, port, path, &body, NULL, timeout_s) != 0)
        return 0;

    struct json_value *root = NULL;
    if (json_parse(body, strlen(body), &root) != 0) {
        free(body);
        return 0;
    }

    struct day_forecast all[6];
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
            if (dt < 0 || dt > 4102444800.0) /* year 2100 */
                continue;
            time_t ts = (time_t)dt;
            struct tm tmt;
            if (!localtime_r(&ts, &tmt))
                continue;

            char date[11];
            if (!strftime(date, sizeof date, "%Y-%m-%d", &tmt))
                continue;

            int i = -1;
            for (int d = 0; d < 6; d++) {
                if (all[d].nblocks > 0 && strcmp(all[d].date, date) == 0) {
                    i = d;
                    break;
                }
            }
            if (i == -1 && ndays < 6) {
                for (int d = 0; d < 6; d++)
                    if (all[d].nblocks == 0) {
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

            if (all[i].nblocks < 8) {
                struct forecast_block *blk = &all[i].blocks[all[i].nblocks];
                blk->tmt = tmt;
                blk->temp = temp;
                blk->pop = 0;
                json_obj_num(el, "pop", &blk->pop);
                blk->pod = 0;
                json_obj_num(el, "pod", &blk->pod);
                snprintf(blk->icon, sizeof blk->icon, "%s", icon ? icon : "");
                all[i].nblocks++;
            }
        }
    }
    json_free(root);
    free(body);

    /* Capture the nearest block's rain chance. The nearest block is the first
     * block of the earliest day, which the cache may drop if it is a partial
     * day, so it cannot be read from `days` later. */
    if (ndays > 0 && all[0].nblocks > 0) {
        nearest_pop = all[0].blocks[0].pop;
        nearest_pop_have = 1;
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

    /* Skip a partial first day so every shown day starts from midnight. */
    int start = 0;
    if (ndays >= 2 && all[0].nblocks < all[1].nblocks)
        start = 1;

    /* The API's fixed 120h window is not aligned to local day boundaries, so
     * the last day is usually partial. Show only complete days (a full day's
     * worth of 3-hour blocks). */
    int full = 0;
    for (int d = start; d < ndays; d++)
        if (all[d].nblocks > full)
            full = all[d].nblocks;

    int result = 0;
    for (int d = start; d < ndays && result < 5; d++) {
        if (all[d].nblocks < full)
            continue;
        days[result++] = all[d];
    }
    return result;
}
