#define _POSIX_C_SOURCE 200809
#include <stdio.h>

#include "config.h"
#include "forecast.h"
#include "forecast_table.h"
#include "icons.h"
#include "json.h"
#include "str.h"
#include "time.h"
#include "tooltip.h"

/* Render the forecast table (one column per day, one row per forecast step,
 * plus a daily high/low row) into tip and return the new position. At most
 * 5 days are rendered; a non-positive ndays is a no-op. Rows are rendered
 * every forecast_step hours (3 or 6); the nearest upcoming block is bolded. */
int append_forecast_table(char *tip, size_t tip_sz, int tl,
                           const struct day_forecast *days, int ndays,
                           int use24, const struct config *cfg,
                           const struct weather *w)
{
    /* The table renders at most 5 days and 8 three-hour rows; clamp the
     * inputs so callers cannot index past the buffers. */
    if (ndays > FORECAST_MAX_DAYS)
        ndays = FORECAST_MAX_DAYS;
    if (ndays <= 0)
        return tl;
    /* Horizontal table: one column per day, one row per forecast step. A
     * 6-hour step skips every other 3-hour block; anything else is 3. */
    int stride = cfg->forecast_step == 6 ? 2 : 1;
    char header[FORECAST_MAX_DAYS][64];
    char cell[FORECAST_MAX_DAYS][FORECAST_BLOCKS_PER_DAY][64];
    char hlcell[FORECAST_MAX_DAYS][32];
    char label[FORECAST_BLOCKS_PER_DAY][36];
    int colw[FORECAST_MAX_DAYS];
    int nrows = days[0].nblocks;
    if (nrows > FORECAST_BLOCKS_PER_DAY)
        nrows = FORECAST_BLOCKS_PER_DAY;
    int lblw = 0;
    for (int b = 0; b < nrows; b += stride) {
        char ftbuf[32];
        fmt_hour(&days[0].blocks[b].tmt, use24, ftbuf, sizeof ftbuf);
        snprintf(label[b], sizeof label[b], "%s", ftbuf);
        int l = (int)utf8_charlen(label[b]);
        if (l > lblw)
            lblw = l;
    }
    /* High/low row: one row below the 3-hour steps. */
    int have_hl = 0;
    for (int d = 0; d < ndays; d++) {
        if (days[d].ok_tmax && days[d].ok_tmin) {
            have_hl = 1;
            break;
        }
    }
    if (have_hl) {
        int l = (int)utf8_charlen("H/L");
        if (l > lblw)
            lblw = l;
    }
    for (int d = 0; d < ndays; d++) {
    #pragma GCC diagnostic push
    #pragma GCC diagnostic ignored "-Wformat-nonliteral"
        if (!strftime(header[d], sizeof header[d], cfg->forecast_date_format, &days[d].tmt))
            header[d][0] = 0;
    #pragma GCC diagnostic pop
        colw[d] = (int)utf8_charlen(header[d]);
        int l;
        for (int b = 0; b < nrows; b += stride) {
            if (b < days[d].nblocks) {
                const struct forecast_block *blk = &days[d].blocks[b];
                char rain[8] = "", precip[16] = "";
                if (blk->pop > 0 || cfg->rain_chance_always)
                    snprintf(rain, sizeof rain, " %d%%", round_double(blk->pop * 100.0));
                if (blk->precip > 0) {
                    char mm[8];
                    fmt_mm(blk->precip, mm, sizeof mm);
                    snprintf(precip, sizeof precip, " %smm", mm);
                }
                /* Append the selected per-block metrics (forecast-fields),
                 * in the listed order. */
                char extras[48] = "";
                size_t el = 0;
                for (int fi = 0; fi < cfg->forecast_nfields; fi++) {
                    int n = 0;
                    switch (cfg->forecast_fields[fi]) {
                    case FORECAST_WIND:
                        n = snprintf(extras + el, sizeof extras - el,
                                     " %.1f", blk->wind);
                        break;
                    case FORECAST_GUST:
                        n = snprintf(extras + el, sizeof extras - el,
                                     " %.1f", blk->gust);
                        break;
                    case FORECAST_FEELS_LIKE:
                        n = snprintf(extras + el, sizeof extras - el,
                                     " %d%s", round_double(blk->feels_like),
                                     w->unit);
                        break;
                    case FORECAST_HUMIDITY:
                        n = snprintf(extras + el, sizeof extras - el,
                                     " %d%%", round_double(blk->humidity));
                        break;
                    default:
                        continue;
                    }
                    if (n < 0 || (size_t)n >= sizeof extras - el)
                        break; /* truncated; stop appending */
                    el += (size_t)n;
                }
                snprintf(cell[d][b], sizeof cell[d][b], "%4d%s %s%s%s%s",
                         round_double(blk->temp), w->unit,
                         owm_lookup(blk->icon)->icon, rain, precip, extras);
            } else
                cell[d][b][0] = 0;
            l = (int)utf8_charlen(cell[d][b]);
            if (l > colw[d])
                colw[d] = l;
        }
        if (have_hl && days[d].ok_tmax && days[d].ok_tmin)
            snprintf(hlcell[d], sizeof hlcell[d], "%d%s/%d%s",
                     round_double(days[d].tmax), w->unit,
                     round_double(days[d].tmin), w->unit);
        else
            hlcell[d][0] = 0;
        l = (int)utf8_charlen(hlcell[d]);
        if (l > colw[d])
            colw[d] = l;
    }
    /* Bold the nearest upcoming block so the current slot stands out; with
     * a 6-hour step the nearest rendered block may be further ahead. */
    time_t now = time(NULL);
    int hl_d = -1, hl_b = -1;
    for (int d = 0; d < ndays && hl_d < 0; d++) {
        for (int b = 0; b < nrows; b += stride) {
            if (b >= days[d].nblocks)
                continue;
            struct tm t = days[d].blocks[b].tmt;
            time_t ts = mktime(&t);
            if (ts != (time_t)-1 && ts >= now) {
                hl_d = d;
                hl_b = b;
                break;
            }
        }
    }
    tl = append(tip, tip_sz, tl, "\n");
    tl = append(tip, tip_sz, tl, "<span font_family='monospace'>");
    char pad[64];
    /* Header row: bold day headers, one column per day. The emoji in the
     * cells render as a single cell, so the character count matches the
     * rendered width. */
    pad_left(pad, sizeof pad, "", lblw);
    tl = append(tip, tip_sz, tl, pad);
    tl = append(tip, tip_sz, tl, " ");
    for (int d = 0; d < ndays; d++) {
        if (d > 0)
            tl = append(tip, tip_sz, tl, " ");
        pad_left(pad, sizeof pad, header[d], colw[d]);
        tl = append(tip, tip_sz, tl, "<b>");
        tl = append(tip, tip_sz, tl, pad);
        tl = append(tip, tip_sz, tl, "</b>");
    }
    tl = append(tip, tip_sz, tl, "\n");
    for (int b = 0; b < nrows; b += stride) {
        if (b > 0)
            tl = append(tip, tip_sz, tl, "\n");
        pad_left(pad, sizeof pad, label[b], lblw);
        tl = append(tip, tip_sz, tl, pad);
        tl = append(tip, tip_sz, tl, " ");
        for (int d = 0; d < ndays; d++) {
            if (d > 0)
                tl = append(tip, tip_sz, tl, " ");
            pad_left(pad, sizeof pad, cell[d][b], colw[d]);
            if (d == hl_d && b == hl_b) {
                tl = append(tip, tip_sz, tl, "<b>");
                tl = append(tip, tip_sz, tl, pad);
                tl = append(tip, tip_sz, tl, "</b>");
            } else {
                tl = append(tip, tip_sz, tl, pad);
            }
        }
    }
    if (have_hl) {
        tl = append(tip, tip_sz, tl, "\n");
        pad_left(pad, sizeof pad, "H/L", lblw);
        tl = append(tip, tip_sz, tl, pad);
        tl = append(tip, tip_sz, tl, " ");
        for (int d = 0; d < ndays; d++) {
            if (d > 0)
                tl = append(tip, tip_sz, tl, " ");
            pad_left(pad, sizeof pad, hlcell[d], colw[d]);
            tl = append(tip, tip_sz, tl, pad);
        }
    }
    tl = append(tip, tip_sz, tl, "</span>");
    return tl;
}
