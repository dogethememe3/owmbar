#define _POSIX_C_SOURCE 200809
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "config.h"
#include "country.h"
#include "fetch.h"
#include "forecast.h"
#include "icons.h"
#include "json.h"
#include "location.h"
#include "main.h"
#include "net.h"
#include "tooltip.h"

/* --no-errors: suppress all error output (set by main). */
int no_errors = 0;

/* Wind connectives and 16-point compass words per language; English is the
 * fallback for unsupported languages. Polish reuses the English
 * abbreviations. */
static const struct wind_lang {
    const char *lang;
    const char *compass[16];
    const char *from;  /* "from" in "X m/s from N" */
    const char *gusts; /* "gusts" in ", gusts X m/s" */
} wind_langs[] = {
    {"en", {"N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
            "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"},
     "from", "gusts"},
    {"de", {"N", "NNO", "NO", "ONO", "O", "OSO", "SO", "SSO",
            "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"},
     "aus", "Böen"},
    {"pl", {"N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
            "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"},
     "z", "porywy"},
    {"fr", {"N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
            "S", "SSO", "SO", "OSO", "O", "ONO", "NO", "NNO"},
     "de", "rafales"},
};

/* Find the wind table for the given language, or NULL for unsupported
 * languages (English is the fallback). */
static const struct wind_lang *wind_lang_find(const char *lang)
{
    for (size_t i = 0; i < sizeof wind_langs / sizeof wind_langs[0]; i++) {
        if (strcmp(wind_langs[i].lang, lang) == 0)
            return &wind_langs[i];
    }
    return NULL;
}

static void print_json_escaped(const char *s)
{
    for (; *s; s++) {
        switch (*s) {
        case '"':  fputs("\\\"", stdout); break;
        case '\\': fputs("\\\\", stdout); break;
        case '\n': fputs("\\n", stdout);  break;
        case '\t': fputs("\\t", stdout);  break;
        case '\r': fputs("\\r", stdout);  break;
        default:
            if ((unsigned char)*s < 0x20)
                printf("\\u%04x", (unsigned char)*s);
            else
                putc(*s, stdout);
        }
    }
}

/* Emit "key":"value" with value JSON-escaped. */
static void json_field(const char *key, const char *value)
{
    fputs("\"", stdout);
    fputs(key, stdout);
    fputs("\":\"", stdout);
    print_json_escaped(value);
    fputs("\"", stdout);
}
/*
 * Print an error (JSON object, or plain text in --plain mode).
 *
 * waybar hides the module when the exec script exits nonzero, so even on
 * API failure we print an error text and exit 0 to keep it visible.
 */
void emit_error(int plain, const char *reason)
{
    if (no_errors)
        return;
    if (plain) {
        fprintf(stderr, "%s\n", reason);
        return;
    }
    fputs("{", stdout);
    json_field("text", "⚠️");
    fputs(",", stdout);
    json_field("class", "weather-error");
    fputs(",", stdout);
    json_field("tooltip", reason);
    fputs("}\n", stdout);
    fflush(stdout);
}

/* Number of fetch attempts per cycle (initial plus retries). */
#define MAX_FETCH_ATTEMPTS 3

/* Format the wind measurement into buf: "speed unit from COMPASS", plus
 * ", gusts X unit" when the API reports gusts; connectives and compass
 * words are localized per lang. Empty when wind is absent. */
static void fmt_wind(const struct weather *w, char *buf, size_t n, const char *lang)
{
    if (!w->ok_wind || w->wind <= 0) {
        if (n > 0)
            buf[0] = 0;
        return;
    }
    const struct wind_lang *wl = wind_lang_find(lang);
    if (!wl)
        wl = &wind_langs[0]; /* English fallback */
    /* Clamp the direction to [0, 360) so the compass index is always in
     * range (safe: the parser rejects non-finite numbers). */
    double d = fmod(w->deg, 360.0);
    if (d < 0)
        d += 360.0;
    int len = snprintf(buf, n, w->ok_deg ? "%.1f %s %s %s" : "%.1f %s",
                       w->wind, w->wind_unit, wl->from,
                       wl->compass[(int)((d + 11.25) / 22.5) % 16]);
    /* Append gusts when reported (same unit as the speed); skip if the base
     * string already filled the buffer. */
    if (w->ok_gust && w->gust > 0 && len > 0 && (size_t)len < n)
        snprintf(buf + len, n - (size_t)len, ", %s %.1f %s", wl->gusts, w->gust, w->wind_unit);
}

/* Precipitation in the last hour (mm): rain.1h + snow.1h, either of which
 * the API omits when dry. */
static void parse_precip_now(const struct json_value *root, struct weather *w)
{
    w->precip_now = 0;
    w->ok_precip_now = 0;
    const struct json_value *rain = json_obj_get(root, "rain");
    if (rain && rain->type == JSON_OBJECT) {
        double r;
        if (json_obj_num(rain, "1h", &r) == 0) {
            w->precip_now += r;
            w->ok_precip_now = 1;
        }
    }
    const struct json_value *snow = json_obj_get(root, "snow");
    if (snow && snow->type == JSON_OBJECT) {
        double s;
        if (json_obj_num(snow, "1h", &s) == 0) {
            w->precip_now += s;
            w->ok_precip_now = 1;
        }
    }
}

/* Air quality index (1-5) and PM2.5 concentration (µg/m³) from
 * /data/2.5/air_pollution, with an in-memory cache: the pollution grid is
 * coarse, so refetch no more often than the forecast cache. Best-effort:
 * failures simply leave the fields hidden. */
static int aqi_cached = -1;
static double pm25_cached = -1;
static time_t aqi_at = 0;
static char aqi_lat[32] = "", aqi_lon[32] = "";

static int fetch_air_quality(const char *api_key, const char *lat, const char *lon,
                             int timeout_s, int *aqi, double *pm25)
{
    *pm25 = -1;
    if (aqi_cached >= 0 && time(NULL) - aqi_at < FORECAST_CACHE_TTL &&
        strcmp(aqi_lat, lat) == 0 && strcmp(aqi_lon, lon) == 0) {
        *aqi = aqi_cached;
        *pm25 = pm25_cached;
        return 0;
    }
    char query[512];
    if (build_query("/data/2.5/air_pollution", lat, lon, api_key, 0, "",
                    query, sizeof query) != 0)
        return -1;
    char *body = NULL;
    if (fetch_json(HOST, PORT, query, &body, NULL, timeout_s) != 0)
        return -1;
    int rc = -1;
    struct json_value *root = NULL;
    if (json_parse(body, strlen(body), &root) == 0) {
        const struct json_value *list = json_obj_get(root, "list");
        if (list && list->type == JSON_ARRAY && list->nitems > 0) {
            const struct json_value *m = json_obj_get(list->items[0], "main");
            double v;
            if (m && json_obj_num(m, "aqi", &v) == 0) {
                int a = round_double(v);
                if (a >= 1 && a <= 5) {
                    const struct json_value *c =
                        json_obj_get(list->items[0], "components");
                    double pm25v = -1;
                    if (c && json_obj_num(c, "pm2_5", &pm25v) == 0 && pm25v >= 0)
                        pm25_cached = pm25v;
                    else
                        pm25_cached = -1;
                    *aqi = a;
                    *pm25 = pm25_cached;
                    aqi_cached = a;
                    aqi_at = time(NULL);
                    snprintf(aqi_lat, sizeof aqi_lat, "%s", lat);
                    snprintf(aqi_lon, sizeof aqi_lon, "%s", lon);
                    rc = 0;
                }
            }
        }
        json_free(root);
    }
    free(body);
    return rc;
}

/* Fetch from the API and print one line of JSON (success or error). */
void do_fetch(const struct config *cfg, int fahrenheit, int use24)
{
    char lat[32], lon[32];
    if (resolve_location(cfg, lat, sizeof lat, lon, sizeof lon) != 0) {
        emit_error(cfg->plain, "cannot resolve location from IP and no cached location");
        return;
    }

    char lang[8];
    resolve_lang(cfg, lang, sizeof lang);

    char query[512];
    if (build_query("/data/2.5/weather", lat, lon, cfg->api_key, fahrenheit, lang,
                    query, sizeof query) != 0) {
        emit_error(cfg->plain, "API query too long");
        return;
    }

    char *body = NULL;
    int status = 0;
    int rc = -1;
    /* Retry connection failures and rate limits so a brief API outage or
     * rate limit doesn't leave the module showing an error for a whole
     * interval; other HTTP errors are deterministic and not retried. */
    for (int attempt = 0; attempt < MAX_FETCH_ATTEMPTS; attempt++) {
        rc = fetch_json(HOST, PORT, query, &body, &status, cfg->timeout_s);
        if (rc == 0)
            break;
        int retry = (rc == -1) || (rc == -2 && status == 429);
        if (!retry)
            break;
        if (attempt + 1 < MAX_FETCH_ATTEMPTS)
            sleep_seconds(rc == -2 && status == 429 ? 60.0 : 5.0, NULL);
    }
    if (rc == -1) {
        emit_error(cfg->plain, "cannot connect to api.openweathermap.org");
        return;
    }
    if (rc == -2) {
        char reason[96];
        if (status == 429)
            snprintf(reason, sizeof reason, "rate limited by OpenWeatherMap API (HTTP 429)");
        else if (status > 0)
            snprintf(reason, sizeof reason,
                     "bad response from OpenWeatherMap API (HTTP %d)", status);
        else
            snprintf(reason, sizeof reason, "bad response from OpenWeatherMap API");
        emit_error(cfg->plain, reason);
        free(body);
        return;
    }

    struct weather w = {0};
    double cod = -1;

    struct json_value *root = NULL;
    if (json_parse(body, strlen(body), &root) != 0 ||
        json_obj_num(root, "cod", &cod) != 0 || cod != 200) {
        goto bad_response;
    }

    /* The current API nests measurements: temperature/humidity/pressure under
     * "main", wind under "wind", sunrise/sunset under "sys". */
    const struct json_value *main = json_obj_get(root, "main");
    const struct json_value *wind_obj = json_obj_get(root, "wind");
    const struct json_value *sys = json_obj_get(root, "sys");

    if (json_obj_num(main, "temp", &w.temp) != 0 ||
        json_obj_num(main, "feels_like", &w.feels) != 0) {
        goto bad_response;
    }
    /* feels_like is required (above), so the flag is always set on success;
     * it exists so the tooltip field gate stays uniform. */
    w.ok_feel = 1;
    w.ok_hum = json_obj_num(main, "humidity", &w.humidity) == 0;
    w.ok_wind = json_obj_num(wind_obj, "speed", &w.wind) == 0;
    w.ok_pres = json_obj_num(main, "pressure", &w.pressure) == 0;
    w.ok_vis = json_obj_num(root, "visibility", &w.visibility) == 0;
    w.ok_deg = json_obj_num(wind_obj, "deg", &w.deg) == 0;
    w.ok_gust = json_obj_num(wind_obj, "gust", &w.gust) == 0;
    w.ok_clouds = json_obj_num(json_obj_get(root, "clouds"), "all", &w.clouds) == 0;
    w.ok_tmax = json_obj_num(main, "temp_max", &w.tmax) == 0;
    w.ok_tmin = json_obj_num(main, "temp_min", &w.tmin) == 0;
    parse_precip_now(root, &w);
    /* Sunrise/sunset are Unix timestamps; reject out-of-range values so the
     * (time_t) casts in the renderers are always defined. */
    if (json_obj_num(sys, "sunrise", &w.sunrise) != 0 ||
        !(w.sunrise > 0 && w.sunrise <= 4102444800.0)) /* year 2100 */
        w.sunrise = 0;
    if (json_obj_num(sys, "sunset", &w.sunset) != 0 ||
        !(w.sunset > 0 && w.sunset <= 4102444800.0)) /* year 2100 */
        w.sunset = 0;
    const char *name_str = json_obj_str(root, "name");
    if (name_str)
        snprintf(w.name, sizeof w.name, "%s", name_str);

    const char *country_str = json_obj_str(sys, "country");
    if (country_str)
        snprintf(w.country, sizeof w.country, "%s", iso_country_name(country_str));

    const struct json_value *weather = json_obj_get(root, "weather");
    if (weather && weather->type == JSON_ARRAY && weather->nitems > 0) {
        const struct json_value *wobj = weather->items[0];
        const char *icon_str = json_obj_str(wobj, "icon");
        const char *desc_str = json_obj_str(wobj, "description");
        if (icon_str)
            snprintf(w.icon, sizeof w.icon, "%s", icon_str);
        if (desc_str)
            snprintf(w.desc, sizeof w.desc, "%s", desc_str);
    }
    json_free(root);

    const char *unit = fahrenheit ? "°F" : "°C";
    const char *wind_unit = fahrenheit ? "mph" : "m/s";
    w.unit = unit;
    w.wind_unit = wind_unit;
    w.t = round_double(w.temp);
    w.f = round_double(w.feels);

    /* Top-level JSON keys, always emitted to keep the output schema stable. */
    snprintf(w.feelbuf, sizeof w.feelbuf, "%d%s", w.f, unit);
    if (w.ok_wind && w.wind > 0)
        snprintf(w.windbuf, sizeof w.windbuf, "%.1f %s", w.wind, wind_unit);

    const char *cls = owm_lookup(w.icon)->word;
    if (w.desc[0])
        w.desc[0] = (char)toupper((unsigned char)w.desc[0]);

    fmt_wind(&w, w.wb, sizeof w.wb, lang);
    if (w.ok_hum && w.humidity >= 0 && w.humidity <= 100)
        snprintf(w.hbuf, sizeof w.hbuf, "%d", (int)w.humidity);
    if (w.ok_pres && w.pressure > 0)
        snprintf(w.pbuf, sizeof w.pbuf, "%d", round_double(w.pressure));
    if (w.ok_vis && w.visibility > 0)
        snprintf(w.vbuf, sizeof w.vbuf, "%.1f", w.visibility / 1000.0);
    if (w.ok_clouds && w.clouds >= 0 && w.clouds <= 100)
        snprintf(w.cbuf, sizeof w.cbuf, "%d", round_double(w.clouds));
    if (w.ok_tmax && w.ok_tmin)
        snprintf(w.tlbuf, sizeof w.tlbuf, "%d%s / %d%s",
                 round_double(w.tmax), unit, round_double(w.tmin), unit);

    /* Load the forecast before rendering: %r and %p read it even without a tooltip. */
    struct day_forecast days[FORECAST_MAX_DAYS];
    int ndays = load_forecast(cfg, fahrenheit, lat, lon, days);

    int aqi = -1;
    double pm25 = -1;
    if (fetch_air_quality(cfg->api_key, lat, lon, cfg->timeout_s, &aqi, &pm25) == 0) {
        w.ok_aqi = 1;
        w.aqi = aqi;
        w.ok_pm25 = pm25 >= 0;
        w.pm25 = pm25;
    }

    char tip[8192];
    build_tooltip(cfg, use24, &w, days, ndays, tip, sizeof tip);

    /* Render custom one-line format (wttr.in-style placeholders). */
    char text[1024] = "";
    render_text(cfg, use24, &w, text, sizeof text);

    if (cfg->plain) {
        printf("%s\n", text);
        fflush(stdout);
        free(body);
        return;
    }

    char clsbuf[64];
    snprintf(clsbuf, sizeof clsbuf, "weather-%s", cls);
    fputs("{", stdout);
    json_field("text", text);
    fputs(",", stdout);
    json_field("alt", owm_lookup(w.icon)->word);
    fputs(",", stdout);
    json_field("feels_like", w.feelbuf);
    fputs(",", stdout);
    json_field("wind", w.windbuf);
    fputs(",", stdout);
    json_field("class", clsbuf);
    fputs(",", stdout);
    json_field("tooltip", tip);
    fputs("}\n", stdout);
    fflush(stdout);
    free(body);
    return;

bad_response:
    emit_error(cfg->plain, "invalid weather data from OpenWeatherMap API");
    json_free(root);
    free(body);
    return;
}
