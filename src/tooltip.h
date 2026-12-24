/* Tooltip and one-line text rendering. */
#ifndef OWMBAR_TOOLTIP_H
#define OWMBAR_TOOLTIP_H

#include <stddef.h>
#include "config.h"
#include "forecast.h"

/* Weather fields parsed from the API response. */
struct weather {
    double temp, feels, humidity, wind, pressure, visibility, deg, sunrise, sunset;
    double clouds; /* cloud cover (%) */
    double gust; /* wind gusts (same unit as wind) */
    double precip_now; /* precipitation in the last hour (mm) */
    int aqi; /* air quality index (1-5) */
    double pm25; /* PM2.5 concentration (µg/m³) */
    double tmax, tmin; /* today's high/low temperature */
    int ok_hum, ok_wind, ok_pres, ok_vis, ok_deg, ok_clouds, ok_tmax, ok_tmin, ok_gust, ok_precip_now, ok_feel, ok_aqi, ok_pm25;
    char icon[16];
    char desc[128];
    char name[64];
    char country[64];
    int t, f;              /* rounded temperature / feels-like */
    const char *unit;      /* "°C" or "°F" */
    const char *wind_unit; /* "m/s" or "mph" */
    char feelbuf[32];
    char windbuf[32];
    char wb[48], hbuf[16], pbuf[16], vbuf[16], cbuf[16], tlbuf[32];
};

void build_tooltip(const struct config *cfg, int use24, const struct weather *w,
                   const struct day_forecast *days, int ndays,
                   char *tip, size_t tip_sz);
void render_text(const struct config *cfg, int use24, const struct weather *w,
                 char *text, size_t text_sz);
const char *tooltip_label(const char *lang, int field);
const char *tooltip_last_updated(const char *lang);

#endif
