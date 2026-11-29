/* owmbar — minimal weather display for waybar (OpenWeatherMap backend).
 *
 * Fetches https://api.openweathermap.org/data/2.5/weather over TLS, then prints
 * one line of JSON suitable for waybar custom-script modules:
 *
*   {"text":"18°C/16°C","alt":"light_rain","class":"weather-light_rain",
*    "tooltip":"<b>Light rain in the city</b>\nWind: 3.2 m/s from S\nHumidity: 64%\nPressure: 1013 hPa\nVisibility: 9.5 km\nSunrise: 07:12\nSunset: 16:45\nLast updated: 14/11 14:35\n<span font_family='monospace'>\n        <b>Fri 14/11</b> <b>Sat 15/11</b> <b>Sun 16/11</b>\n01     18°C 🌦️   17°C ☁️   17°C ☁️ \n04     17°C 🌦️   17°C ☁️   18°C ☀️ </span>"}
 *
 * The API key and location come from a config file (KEY=VALUE lines):
 *
 *   api_key=...
 *   lat=...
 *   lon=...
 *   location=ip|manual
 *
 * By default the location is resolved automatically from the client IP
 * (ipinfo.io); set location=manual to use lat/lon from the config instead.
 *
 * The config file contains an API key — keep it 0600. On first run the
 * config directory (~/.config/owmbar) and file are created with a template
 * (empty api_key, location=ip); fill in the api_key to use the bar.
 *
 * Dependencies: libc + OpenSSL only.
 *
 * Usage: owmbar [--units celsius|fahrenheit] [--time-format 24|12]
 *        [--lang CODE] [--interval SECONDS] [--timeout SECONDS] [--config PATH]
 *        [--lat LAT] [--lon LON] [--forecast-date-format FORMAT]
 *        [--format FORMAT] [--plain] [--no-forecast] [--refresh] [--no-tooltip]
 *        [--tooltip-order LIST] [--rain-chance auto|always] [--once] [-F] [-A] [-h]
 */
#define _POSIX_C_SOURCE 200809
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include "config.h"
#include "json.h"
#include "location.h"
#include "lookup.h"
#include "net.h"
#include "tooltip.h"

/* Compass points for wind direction */
static const char *compass[16] = {
    "N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
    "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"
};
static void usage(void)
{
    fprintf(stderr,
            "usage: owmbar [-F] [-A] [--units celsius|fahrenheit] "
            "[--time-format 24|12] [--lang CODE] [--config PATH] [-h]\n"
            "  --units celsius|fahrenheit     temperature units (default: celsius)\n"
            "  --time-format 24|12            24-hour (default) or 12-hour time\n"
            "  --lang CODE                    language for API descriptions and tooltip labels (de, pl); defaults to system locale\n"
            "  --interval SECONDS             refresh interval in seconds (default: 3600; cannot be used with --once)\n"
            "  --timeout SECONDS              network timeout in seconds (default: 15)\n"
            "  -c, --config PATH            config file (default: ~/.config/owmbar/config)\n"
            "  --lat LAT                      latitude (requires --lon; overrides config)\n"
            "  --lon LON                      longitude (requires --lat; overrides config)\n"
            "  --forecast-date-format FORMAT  strftime format of the forecast day header\n"
            "  --format FORMAT              custom one-line format (wttr.in-style, e.g. %%c %%t)\n"
            "  --plain                        print plain text instead of JSON\n"
            "  --no-forecast                do not show the forecast table\n"
            "  --refresh                      signal the running instance to refresh immediately and exit\n"
            "  --no-tooltip                 do not show the tooltip\n"
            "  --tooltip-order LIST         comma-separated tooltip fields in display order (default: all)\n"
            "  --rain-chance auto|always      always show rain chance in the forecast table\n"
            "  --once                         fetch once and exit\n"
            "  --no-errors                    do not print any error output\n"
            "  -F                             fahrenheit\n"
            "  -A                             12-hour (AM/PM) time\n"
            "  -h, --help                     show this help\n");
}

/* Print an error for a missing option argument and exit 1. */
static int need_arg(const char *opt)
{
    fprintf(stderr, "owmbar: %s requires an argument\n", opt);
    usage();
    return 1;
}
/* --no-errors: suppress all error output. */
static int no_errors = 0;

/* Set by the SIGUSR1 handler (sent by `owmbar --refresh`): the next refresh
 * cycle refetches immediately instead of using the cached forecast. */
static volatile sig_atomic_t refresh_requested = 0;

static void on_refresh_signal(int sig)
{
    (void)sig;
    refresh_requested = 1;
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
static void emit_error(int plain, const char *reason)
{
    if (no_errors)
        return;
    if (plain) {
        fprintf(stderr, "owmbar: %s\n", reason);
        return;
    }
    char msg[128];
    snprintf(msg, sizeof msg, "owmbar: %s", reason);
    fputs("{", stdout);
    json_field("text", "⚠️");
    fputs(",", stdout);
    json_field("class", "weather-error");
    fputs(",", stdout);
    json_field("tooltip", msg);
    fputs("}\n", stdout);
    fflush(stdout);
}

/* Sleep for secs seconds, returning early if *wake is set by a signal. */
static void sleep_seconds(double secs, volatile sig_atomic_t *wake)
{
    if (wake && *wake)
        return;
    struct timespec ts = {0};
    ts.tv_sec = (time_t)secs;
    ts.tv_nsec = (long)((secs - ts.tv_sec) * 1000000000.0);
    while (nanosleep(&ts, &ts) == -1) {
        if (errno != EINTR || !wake || !*wake)
            continue;
        break;
    }
}
/* Fetch from the API and print one line of JSON (success or error). */
static void do_fetch(const struct config *cfg, int fahrenheit, int use24)
{
    char lat[32], lon[32];
    if (resolve_location(cfg, lat, sizeof lat, lon, sizeof lon) != 0) {
        emit_error(cfg->plain, "cannot resolve location from IP and no cached location");
        return;
    }

    char lang[8];
    resolve_lang(cfg, lang, sizeof lang);

    char query[512];
    build_query("/data/2.5/weather", lat, lon, cfg->api_key, fahrenheit, lang,
                query, sizeof query);

    char *body = NULL;
    int status = 0;
    int rc = -1;
    /* Retry connection failures and rate limits so a brief API outage or
     * rate limit doesn't leave the module showing an error for a whole
     * interval; other HTTP errors are deterministic and not retried. */
    for (int attempt = 0; attempt < 3; attempt++) {
        rc = fetch_json(HOST, PORT, query, &body, &status, cfg->timeout_s);
        if (rc == 0)
            break;
        int retry = (rc == -1) || (rc == -2 && status == 429);
        if (!retry)
            break;
        if (attempt + 1 < 3)
            sleep_seconds(status == 429 ? 60.0 : 5.0, NULL);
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
        emit_error(cfg->plain, "bad response from OpenWeatherMap API");
        json_free(root);
        free(body);
        return;
    }

    /* The current API nests measurements: temperature/humidity/pressure under
     * "main", wind under "wind", sunrise/sunset under "sys". */
    const struct json_value *main = json_obj_get(root, "main");
    const struct json_value *wind_obj = json_obj_get(root, "wind");
    const struct json_value *sys = json_obj_get(root, "sys");

    if (json_obj_num(main, "temp", &w.temp) != 0 ||
        json_obj_num(main, "feels_like", &w.feels) != 0) {
        emit_error(cfg->plain, "bad response from OpenWeatherMap API");
        json_free(root);
        free(body);
        return;
    }
    w.ok_hum = json_obj_num(main, "humidity", &w.humidity) == 0;
    w.ok_wind = json_obj_num(wind_obj, "speed", &w.wind) == 0;
    w.ok_pres = json_obj_num(main, "pressure", &w.pressure) == 0;
    w.ok_vis = json_obj_num(root, "visibility", &w.visibility) == 0;
    w.ok_deg = json_obj_num(wind_obj, "deg", &w.deg) == 0;
    w.ok_clouds = json_obj_num(json_obj_get(root, "clouds"), "all", &w.clouds) == 0;
    w.ok_tmax = json_obj_num(main, "temp_max", &w.tmax) == 0;
    w.ok_tmin = json_obj_num(main, "temp_min", &w.tmin) == 0;
    json_obj_num(sys, "sunrise", &w.sunrise);
    json_obj_num(sys, "sunset", &w.sunset);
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

    if (w.ok_wind && w.wind > 0) {
        /* Clamp the direction to [0, 360) so the compass index is always
         * in range (safe: the parser rejects non-finite numbers). */
        double d = fmod(w.deg, 360.0);
        if (d < 0)
            d += 360.0;
        snprintf(w.wb, sizeof w.wb, w.ok_deg ? "%.1f %s from %s" : "%.1f %s",
                 w.wind, wind_unit, compass[(int)((d + 11.25) / 22.5) % 16]);
    }
    if (w.ok_hum && w.humidity >= 0 && w.humidity <= 100)
        snprintf(w.hbuf, sizeof w.hbuf, "%d", (int)w.humidity);
    if (w.ok_pres && w.pressure > 0)
        snprintf(w.pbuf, sizeof w.pbuf, "%d", (int)w.pressure);
    if (w.ok_vis && w.visibility > 0)
        snprintf(w.vbuf, sizeof w.vbuf, "%.1f", w.visibility / 1000.0);
    if (w.ok_clouds && w.clouds >= 0 && w.clouds <= 100)
        snprintf(w.cbuf, sizeof w.cbuf, "%d", round_double(w.clouds));
    if (w.ok_tmax && w.ok_tmin)
        snprintf(w.tlbuf, sizeof w.tlbuf, "%d%s / %d%s",
                 round_double(w.tmax), unit, round_double(w.tmin), unit);

    static char tip[8192];
    build_tooltip(cfg, fahrenheit, use24, lat, lon, &w, tip, sizeof tip);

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
}
#ifndef OWMBAR_TEST
/* Signal all running instances of this binary (SIGUSR1) so they refetch
 * immediately; returns 0 if at least one was signaled, -1 if none found. */
static int signal_running_owmbar(void)
{
    char self_exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", self_exe, sizeof self_exe - 1);
    if (n < 0 || (size_t)n >= sizeof self_exe)
        return -1;
    self_exe[n] = '\0';

    DIR *d = opendir("/proc");
    if (!d)
        return -1;
    int signaled = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        char *end;
        long pid = strtol(ent->d_name, &end, 10);
        if (end == ent->d_name || *end != 0 || pid <= 0 || pid == getpid())
            continue;
        char exe_path[PATH_MAX + 16];
        snprintf(exe_path, sizeof exe_path, "/proc/%ld/exe", pid);
        char exe[PATH_MAX];
        n = readlink(exe_path, exe, sizeof exe - 1);
        if (n < 0 || (size_t)n >= sizeof exe)
            continue; /* process vanished or exe not readable */
        exe[n] = '\0';
        if (strcmp(exe, self_exe) == 0 && kill((pid_t)pid, SIGUSR1) == 0)
            signaled++;
    }
    closedir(d);
    return signaled > 0 ? 0 : -1;
}

int main(int argc, char **argv)
{
    /* -1 = not set on the command line (fall back to the config file) */
    int use24 = -1, fahrenheit = -1, rain_chance_always = -1, no_forecast = -1, refresh_forecast = 0, plain = -1, no_tooltip = -1, once = 0;
    double interval = -1.0;
    int timeout_s = -1;
    char forecast_date_format[64] = "";
    char format[128] = "";
    char tooltip_order[256] = "";
    char cli_lat[32] = "";
    char cli_lon[32] = "";
    char cli_lang[8] = "";
    const char *config_path = NULL;
    /* Output is piped to waybar; flush each JSON line immediately even when
     * stdout is not a terminal. */
    setvbuf(stdout, NULL, _IONBF, 0);
    /* Follow the system locale for time formatting (AM/PM markers in 12h mode). */
    setlocale(LC_TIME, "");
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--units")) {
            if (i + 1 >= argc)
                return need_arg("--units");
            if (!strcmp(argv[i + 1], "celsius")) {
                fahrenheit = 0;
                i++;
            } else if (!strcmp(argv[i + 1], "fahrenheit")) {
                fahrenheit = 1;
                i++;
            } else {
                fprintf(stderr, "owmbar: --units must be celsius or fahrenheit\n");
                return 1;
            }
        } else if (!strcmp(argv[i], "--time-format")) {
            if (i + 1 >= argc)
                return need_arg("--time-format");
            if (!strcmp(argv[i + 1], "12")) {
                use24 = 0;
                i++;
            } else if (!strcmp(argv[i + 1], "24")) {
                use24 = 1;
                i++;
            } else {
                fprintf(stderr, "owmbar: --time-format must be 12 or 24\n");
                return 1;
            }
        } else if (!strcmp(argv[i], "--lang")) {
            if (i + 1 >= argc)
                return need_arg("--lang");
            if (strlen(argv[i + 1]) >= sizeof cli_lang) {
                fprintf(stderr, "owmbar: --lang too long\n");
                return 1;
            }
            snprintf(cli_lang, sizeof cli_lang, "%s", argv[i + 1]);
            i++;
        } else if (!strcmp(argv[i], "-c") || !strcmp(argv[i], "--config")) {
            if (i + 1 >= argc)
                return need_arg("--config");
            config_path = argv[++i];
        } else if (!strcmp(argv[i], "--interval")) {
            if (i + 1 >= argc)
                return need_arg("--interval");
            interval = atof(argv[i + 1]);
            if (!isfinite(interval) || !(interval > 0) || interval > 86400.0) {
                fprintf(stderr, "owmbar: --interval must be between 0 and 86400\n");
                return 1;
            }
            i++;
        } else if (!strcmp(argv[i], "--timeout")) {
            if (i + 1 >= argc)
                return need_arg("--timeout");
            char *end;
            long v = strtol(argv[i + 1], &end, 10);
            if (end == argv[i + 1] || *end != 0 || v < 1 || v > 86400) {
                fprintf(stderr, "owmbar: --timeout must be between 1 and 86400\n");
                return 1;
            }
            timeout_s = (int)v;
            i++;
        } else if (!strcmp(argv[i], "--forecast-date-format")) {
            if (i + 1 >= argc)
                return need_arg("--forecast-date-format");
            snprintf(forecast_date_format, sizeof forecast_date_format, "%s", argv[i + 1]);
            i++;
        } else if (!strcmp(argv[i], "--format")) {
            if (i + 1 >= argc)
                return need_arg("--format");
            snprintf(format, sizeof format, "%s", argv[i + 1]);
            if (strlen(format) == sizeof format - 1) {
                fprintf(stderr, "owmbar: --format too long\n");
                return 1;
            }
            i++;
        } else if (!strcmp(argv[i], "--rain-chance")) {
            if (i + 1 >= argc)
                return need_arg("--rain-chance");
            if (!strcmp(argv[i + 1], "always")) {
                rain_chance_always = 1;
                i++;
            } else if (!strcmp(argv[i + 1], "auto")) {
                rain_chance_always = 0;
                i++;
            } else {
                fprintf(stderr, "owmbar: --rain-chance must be auto or always\n");
                return 1;
            }
        } else if (!strcmp(argv[i], "--no-forecast")) {
            no_forecast = 1;
        } else if (!strcmp(argv[i], "--refresh")) {
            refresh_forecast = 1;
        } else if (!strcmp(argv[i], "--plain")) {
            plain = 1;
        } else if (!strcmp(argv[i], "--no-tooltip")) {
            no_tooltip = 1;
        } else if (!strcmp(argv[i], "--tooltip-order")) {
            if (i + 1 >= argc)
                return need_arg("--tooltip-order");
            int order[TOOLTIP_NFIELDS];
            int nfields = 0;
            if (parse_tooltip_order(argv[i + 1], order, &nfields) != 0) {
                fprintf(stderr, "owmbar: --tooltip-order: unknown field in '%s'\n",
                        argv[i + 1]);
                return 1;
            }
            snprintf(tooltip_order, sizeof tooltip_order, "%s", argv[i + 1]);
            i++;
        } else if (!strcmp(argv[i], "--lat")) {
            if (i + 1 >= argc)
                return need_arg("--lat");
            if (!is_number(argv[i + 1])) {
                fprintf(stderr, "owmbar: --lat must be a number\n");
                return 1;
            }
            snprintf(cli_lat, sizeof cli_lat, "%s", argv[i + 1]);
            i++;
        } else if (!strcmp(argv[i], "--lon")) {
            if (i + 1 >= argc)
                return need_arg("--lon");
            if (!is_number(argv[i + 1])) {
                fprintf(stderr, "owmbar: --lon must be a number\n");
                return 1;
            }
            snprintf(cli_lon, sizeof cli_lon, "%s", argv[i + 1]);
            i++;
        } else if (!strcmp(argv[i], "--once")) {
            once = 1;
        } else if (!strcmp(argv[i], "--no-errors")) {
            no_errors = 1;
        } else if (!strcmp(argv[i], "-F") || !strcmp(argv[i], "--fahrenheit")) {
            fahrenheit = 1;
        } else if (!strcmp(argv[i], "-A") || !strcmp(argv[i], "--ampm")) {
            use24 = 0;
        } else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            usage();
            return 0;
        } else {
            fprintf(stderr, "owmbar: unexpected argument: %s\n", argv[i]);
            return 1;
        }
    }

    if (once && interval >= 0) {
        fprintf(stderr, "owmbar: --interval cannot be used with --once\n");
        return 1;
    }

    if (refresh_forecast && !once) {
        /* Signal the running instance to refetch immediately and exit */
        if (signal_running_owmbar() != 0) {
            fprintf(stderr, "owmbar: no running owmbar instance\n");
            return 1;
        }
        return 0;
    }

    char path[PATH_MAX];
    if (config_path) {
        if (snprintf(path, sizeof path, "%s", config_path) >= (int)sizeof path) {
            emit_error(plain > 0, "config path too long");
            return 0;
        }
    } else {
        const char *home = getenv("HOME");
        if (!home) {
            emit_error(plain > 0, "no HOME set");
            return 0;
        }
        const char *xdg = getenv("XDG_CONFIG_HOME");
        if (xdg && xdg[0])
            snprintf(path, sizeof path, "%s/owmbar/config", xdg);
        else
            snprintf(path, sizeof path, "%s/.config/owmbar/config", home);
    }

    if (ensure_config(path) != 0) {
        emit_error(plain > 0, "cannot create config directory or file");
        return 0;
    }

    /* Handle SIGUSR1 (sent by `owmbar --refresh`): request an immediate
     * refetch on the next cycle. */
    struct sigaction sa = {0};
    sa.sa_handler = on_refresh_signal;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGUSR1, &sa, NULL) != 0) {
        emit_error(plain > 0, "cannot install refresh signal handler");
        return 0;
    }

    for (;;) {
        struct config cfg = {0};
        const char *reason = NULL;
        if (load_config(path, &cfg) != 0)
            reason = "cannot open config file";
        else if (!cfg.have_key)
            reason = "missing api_key in config file";
        else {
            int cli_lat_set = cli_lat[0] != '\0';
            int cli_lon_set = cli_lon[0] != '\0';
            if (cli_lat_set != cli_lon_set)
                reason = "--lat and --lon must be given together";
            else if (cli_lat_set) {
                snprintf(cfg.lat, sizeof cfg.lat, "%s", cli_lat);
                snprintf(cfg.lon, sizeof cfg.lon, "%s", cli_lon);
                cfg.have_lat = cfg.have_lon = 1;
                cfg.location_ip = 0; /* CLI coordinates override IP resolution */
            }
            if (cli_lang[0]) {
                snprintf(cfg.lang, sizeof cfg.lang, "%s", cli_lang);
                cfg.have_lang = 1; /* CLI language overrides the config file */
            }
            if (rain_chance_always >= 0)
                cfg.rain_chance_always = rain_chance_always;
            if (no_forecast >= 0)
                cfg.no_forecast = no_forecast;
            if (refresh_requested) {
                refresh_requested = 0;
                cfg.refresh_forecast = 1; /* one-cycle refresh triggered by SIGUSR1 */
            }
            if (timeout_s >= 0)
                cfg.timeout_s = timeout_s;
            if (plain >= 0)
                cfg.plain = plain;
            if (no_tooltip >= 0)
                cfg.no_tooltip = no_tooltip;
        }
        if (!reason && !cfg.location_ip) {
            if (!cfg.have_lat || !is_number(cfg.lat))
                reason = "missing or invalid lat in config file";
            else if (!cfg.have_lon || !is_number(cfg.lon))
                reason = "missing or invalid lon in config file";
        }
        double eff_interval = (interval >= 0) ? interval
                            : (reason == NULL) ? cfg.interval : 3600.0;
        if (reason) {
            emit_error(plain > 0, reason);
        } else {
            int eff_fahrenheit = (fahrenheit >= 0) ? fahrenheit : cfg.fahrenheit;
            int eff_use24 = (use24 >= 0) ? use24 : cfg.use24;
            if (forecast_date_format[0])
                snprintf(cfg.forecast_date_format, sizeof cfg.forecast_date_format, "%s", forecast_date_format);
            if (format[0])
                snprintf(cfg.format, sizeof cfg.format, "%s", format);
            if (tooltip_order[0])
                parse_tooltip_order(tooltip_order, cfg.tooltip_order,
                                    &cfg.tooltip_nfields);
            do_fetch(&cfg, eff_fahrenheit, eff_use24);
        }
        if (once)
            break;
        sleep_seconds(eff_interval, &refresh_requested);
    }
}
#endif
