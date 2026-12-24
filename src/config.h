/* Config file parsing and settings. */
#ifndef OWMBAR_CONFIG_H
#define OWMBAR_CONFIG_H

#include <stddef.h>

/* Tooltip measurement fields, in default display order. */
enum tooltip_field {
    TOOLTIP_WIND = 0,
    TOOLTIP_FEELS_LIKE, /* feels-like temperature (current weather) */
    TOOLTIP_HUMIDITY,
    TOOLTIP_PRESSURE,
    TOOLTIP_VISIBILITY,
    TOOLTIP_CLOUD_COVER,
    TOOLTIP_HIGH_LOW,
    TOOLTIP_SUNRISE,
    TOOLTIP_SUNSET,
    TOOLTIP_PRECIP, /* today's total precipitation (from the forecast) */
    TOOLTIP_PRECIP_NOW, /* precipitation in the last hour (current weather) */
    TOOLTIP_AQI, /* air quality index 1-5 (separate API endpoint) */
    TOOLTIP_NFIELDS
};

/* Per-block forecast metrics that can be appended to the forecast table
 * cells via forecast-fields; default: none shown. */
enum forecast_field {
    FORECAST_WIND = 0,
    FORECAST_GUST,
    FORECAST_FEELS_LIKE,
    FORECAST_HUMIDITY,
    FORECAST_NFIELDS
};

struct config {
    char api_key[128];
    char lat[32];
    char lon[32];
    int have_key, have_lat, have_lon;
    int location_ip; /* 1 = resolve from IP (default), 0 = manual/city */
    int location_city; /* 1 = resolve city name via the geocoding API */
    char city[128];   /* city name for location=city */
    int have_city;    /* 1 = city set in config file or on the CLI */
    char location_providers[128]; /* comma-separated IP geolocation providers,
                                     tried in order (default: "ipinfo") */
    int fahrenheit;  /* 1 = fahrenheit, 0 = celsius (default) */
    int use24;       /* 1 = 24h (default), 0 = 12h */
    char lang[8];    /* API language code (from config) */
    int have_lang;   /* 1 = lang set in config file */
    double interval; /* refresh interval in seconds (default 3600) */
    int timeout_s;   /* network timeout in seconds (default 15) */
    char forecast_date_format[64]; /* strftime format of the forecast day header */
    char last_updated_format[64];  /* strftime format of the "last updated" timestamp; empty = default */
    int forecast_days; /* days shown in the forecast table (default 3) */
    int forecast_step; /* hours between rendered forecast rows: 3 or 6 (default 3) */
    int rain_chance_always; /* 1 = always show rain chance in forecast cells */
    int no_forecast;   /* 1 = do not show the forecast table */
    int refresh_forecast; /* 1 = bypass the forecast cache this cycle (set on SIGUSR1) */
    char format[128];  /* custom one-line format (wttr.in-style); empty = default */
    int plain;         /* 1 = print plain text instead of JSON */
    int no_tooltip;    /* 1 = do not show the tooltip */
    /* Tooltip measurement fields in display order (indices into
     * tooltip_field_names[]); unlisted fields are hidden. */
    int tooltip_order[TOOLTIP_NFIELDS];
    int tooltip_nfields;
    /* Per-block forecast metrics appended to the table cells (indices into
     * forecast_field_names[]); empty by default. */
    int forecast_fields[FORECAST_NFIELDS];
    int forecast_nfields;
};

int load_config(const char *path, struct config *cfg);
int is_number(const char *s);
int parse_tooltip_order(const char *val, int *order, int *nfields,
                        char *bad_field, size_t bad_sz);
int parse_forecast_fields(const char *val, int *order, int *nfields,
                          char *bad_field, size_t bad_sz);
void resolve_lang(const struct config *cfg, char *out, size_t outsz);
int ensure_config(const char *path);
int mkdir_parents(const char *path);

#endif
