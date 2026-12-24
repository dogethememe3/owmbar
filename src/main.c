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
 *   location=ip|manual|city
 *
 * By default the location is resolved automatically from the client IP
 * (ipinfo.io); set location=manual to use lat/lon from the config instead, or
 * location=city with city=NAME to resolve a city name via the geocoding API.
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
 *        [--last-updated-format FORMAT] [--format FORMAT] [--plain] [--no-forecast]
 *        [--refresh] [--no-tooltip]
 *        [--tooltip-order LIST] [--forecast-fields LIST] [--forecast-step 3|6]
 *        [--rain-chance auto|always] [--once] [-h]
 */
#define _POSIX_C_SOURCE 200809
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "config.h"
#include "fetch.h"
#include "location.h"
#include "main.h"

static void usage(void)
{
    fprintf(stderr,
            "usage: owmbar [--units celsius|fahrenheit] "
            "[--time-format 24|12] [--lang CODE] [--config PATH] [-h]\n"
            "  --units celsius|fahrenheit     temperature units (default: celsius)\n"
            "  --time-format 24|12            24-hour (default) or 12-hour time\n"
            "  --lang CODE                    language for API descriptions and tooltip labels (de, pl, fr, ru, uk, cs, sk, hu, it, es, nl); defaults to system locale\n"
            "  --interval SECONDS             refresh interval in seconds (default: 3600; cannot be used with --once)\n"
            "  --timeout SECONDS              network timeout in seconds (default: 15)\n"
            "  -c, --config PATH              config file (default: ~/.config/owmbar/config)\n"
            "  --lat LAT                      latitude (requires --lon; overrides config)\n"
            "  --lon LON                      longitude (requires --lat; overrides config)\n"
            "  --city NAME                    resolve the location by city name (overrides config)\n"
            "  --forecast-date-format FORMAT  strftime format of the forecast day header\n"
            "  --last-updated-format FORMAT   strftime format of the last updated timestamp (default: dd/mm hh:mm)\n"
            "  --format FORMAT                custom one-line format (wttr.in-style, e.g. %%c %%t)\n"
            "  --plain                        print plain text instead of JSON\n"
            "  --no-forecast                  do not show the forecast table\n"
            "  --refresh                      signal the running instance to refresh immediately and exit\n"
            "  --no-tooltip                   do not show the tooltip\n"
            "  --tooltip-order LIST           comma-separated tooltip fields in display order (default: all)\n"
            "  --forecast-fields LIST         comma-separated per-block metrics in the table (wind, gust, feels-like, humidity)\n"
            "  --forecast-step 3|6            hours between forecast table rows (default: 3)\n"
            "  --rain-chance auto|always      always show rain chance in the forecast table\n"
            "  --once                         fetch once and exit\n"
            "  --no-errors                    do not print runtime error output\n"
            "  -h, --help                     show this help\n");
}

/* Print an error for a missing option argument and exit 1. */
static int need_arg(const char *opt)
{
    fprintf(stderr, "%s requires an argument\n", opt);
    usage();
    return 1;
}

/* Return the argument following the current option and advance *i past it;
 * on a missing argument, print usage and return NULL. */
static const char *next_arg(char **argv, int argc, int *i, const char *opt)
{
    if (*i + 1 >= argc) {
        need_arg(opt);
        return NULL;
    }
    return argv[++*i];
}

/* Copy the argument following the current option into dst (NUL-terminated)
 * and advance *i past it; reject values that would not fit. Returns 0 on
 * success, -1 on a missing or oversized argument (message already printed). */
static int take_arg(char **argv, int argc, int *i, const char *opt,
                    char *dst, size_t sz)
{
    const char *v = next_arg(argv, argc, i, opt);
    if (!v)
        return -1;
    if (strlen(v) >= sz) {
        fprintf(stderr, "%s too long\n", opt);
        return -1;
    }
    snprintf(dst, sz, "%s", v);
    return 0;
}
/* Set by the SIGUSR1 handler (sent by `owmbar --refresh`): the next refresh
 * cycle refetches immediately instead of using the cached forecast. */
static volatile sig_atomic_t refresh_requested = 0;

static void on_refresh_signal(int sig)
{
    (void)sig;
    refresh_requested = 1;
}
/* Sleep for secs seconds, returning early if *wake is set by a signal. */
void sleep_seconds(double secs, volatile sig_atomic_t *wake)
{
    if (wake && *wake)
        return;
    struct timespec ts = {0};
    ts.tv_sec = (time_t)secs;
    ts.tv_nsec = (long)((secs - ts.tv_sec) * 1000000000.0);
    while (nanosleep(&ts, &ts) == -1) {
        if (errno != EINTR)
            break; /* invalid argument or other failure: don't spin forever */
        if (wake && *wake)
            break;
    }
}
#ifndef OWMBAR_TEST
/* Signal all running instances of this binary (SIGUSR1) so they refetch
 * immediately; returns 0 if at least one was signaled, -1 if none found. */
#ifdef __linux__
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
#else
static int signal_running_owmbar(void)
{
    return -1; /* /proc is Linux-only; --refresh cannot work elsewhere */
}
#endif

int main(int argc, char **argv)
{
    /* -1 = not set on the command line (fall back to the config file) */
    int use24 = -1, fahrenheit = -1, rain_chance_always = -1, no_forecast = -1, refresh_forecast = 0, plain = -1, no_tooltip = -1, once = 0;
    double interval = -1.0;
    int timeout_s = -1;
    int forecast_step = 0; /* 0 = not set on the command line (valid: 3 or 6) */
    char forecast_date_format[64] = "";
    char last_updated_format[64] = "";
    char format[128] = "";
    char tooltip_order[256] = "";
    char forecast_fields[256] = "";
    char cli_lat[32] = "";
    char cli_lon[32] = "";
    char cli_city[128] = "";
    char cli_lang[8] = "";
    const char *config_path = NULL;
    /* Output is piped to waybar; flush each JSON line immediately even when
     * stdout is not a terminal. */
    setvbuf(stdout, NULL, _IONBF, 0);
    /* Follow the system locale for time formatting (AM/PM markers in 12h mode). */
    setlocale(LC_TIME, "");
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--units")) {
            const char *v = next_arg(argv, argc, &i, "--units");
            if (!v)
                return 1;
            if (!strcmp(v, "celsius")) {
                fahrenheit = 0;
            } else if (!strcmp(v, "fahrenheit")) {
                fahrenheit = 1;
            } else {
                fprintf(stderr, "--units must be celsius or fahrenheit\n");
                return 1;
            }
        } else if (!strcmp(argv[i], "--time-format")) {
            const char *v = next_arg(argv, argc, &i, "--time-format");
            if (!v)
                return 1;
            if (!strcmp(v, "12")) {
                use24 = 0;
            } else if (!strcmp(v, "24")) {
                use24 = 1;
            } else {
                fprintf(stderr, "--time-format must be 12 or 24\n");
                return 1;
            }
        } else if (!strcmp(argv[i], "--lang")) {
            if (take_arg(argv, argc, &i, "--lang", cli_lang, sizeof cli_lang) != 0)
                return 1;
        } else if (!strcmp(argv[i], "-c") || !strcmp(argv[i], "--config")) {
            config_path = next_arg(argv, argc, &i, "--config");
            if (!config_path)
                return 1;
        } else if (!strcmp(argv[i], "--interval")) {
            const char *v = next_arg(argv, argc, &i, "--interval");
            if (!v)
                return 1;
            char *end;
            interval = strtod(v, &end);
            if (end == v || *end != 0 || !isfinite(interval) || !(interval > 0) ||
                interval > 86400.0) {
                fprintf(stderr, "--interval must be greater than 0 and at most 86400\n");
                return 1;
            }
        } else if (!strcmp(argv[i], "--timeout")) {
            const char *v = next_arg(argv, argc, &i, "--timeout");
            if (!v)
                return 1;
            char *end;
            long val = strtol(v, &end, 10);
            if (end == v || *end != 0 || val < 1 || val > 86400) {
                fprintf(stderr, "--timeout must be between 1 and 86400\n");
                return 1;
            }
            timeout_s = (int)val;
        } else if (!strcmp(argv[i], "--forecast-date-format")) {
            if (take_arg(argv, argc, &i, "--forecast-date-format",
                         forecast_date_format, sizeof forecast_date_format) != 0)
                return 1;
        } else if (!strcmp(argv[i], "--last-updated-format")) {
            if (take_arg(argv, argc, &i, "--last-updated-format",
                         last_updated_format, sizeof last_updated_format) != 0)
                return 1;
        } else if (!strcmp(argv[i], "--format")) {
            if (take_arg(argv, argc, &i, "--format", format, sizeof format) != 0)
                return 1;
        } else if (!strcmp(argv[i], "--rain-chance")) {
            const char *v = next_arg(argv, argc, &i, "--rain-chance");
            if (!v)
                return 1;
            if (!strcmp(v, "always")) {
                rain_chance_always = 1;
            } else if (!strcmp(v, "auto")) {
                rain_chance_always = 0;
            } else {
                fprintf(stderr, "--rain-chance must be auto or always\n");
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
            if (take_arg(argv, argc, &i, "--tooltip-order", tooltip_order,
                         sizeof tooltip_order) != 0)
                return 1;
            int order[TOOLTIP_NFIELDS];
            int nfields = 0;
            char bad_field[32];
            if (parse_tooltip_order(tooltip_order, order, &nfields,
                                    bad_field, sizeof bad_field) != 0) {
                fprintf(stderr, "--tooltip-order has unknown field %s\n",
                        bad_field);
                return 1;
            }
        } else if (!strcmp(argv[i], "--forecast-fields")) {
            if (take_arg(argv, argc, &i, "--forecast-fields", forecast_fields,
                         sizeof forecast_fields) != 0)
                return 1;
            int order[FORECAST_NFIELDS];
            int nfields = 0;
            char bad_field[32];
            if (parse_forecast_fields(forecast_fields, order, &nfields,
                                      bad_field, sizeof bad_field) != 0) {
                fprintf(stderr, "--forecast-fields has unknown field %s\n",
                        bad_field);
                return 1;
            }
        } else if (!strcmp(argv[i], "--forecast-step")) {
            const char *v = next_arg(argv, argc, &i, "--forecast-step");
            if (!v)
                return 1;
            if (!strcmp(v, "3")) {
                forecast_step = 3;
            } else if (!strcmp(v, "6")) {
                forecast_step = 6;
            } else {
                fprintf(stderr, "--forecast-step must be 3 or 6\n");
                return 1;
            }
        } else if (!strcmp(argv[i], "--lat")) {
            if (take_arg(argv, argc, &i, "--lat", cli_lat, sizeof cli_lat) != 0)
                return 1;
            if (!is_number(cli_lat)) {
                fprintf(stderr, "--lat must be a number\n");
                return 1;
            }
        } else if (!strcmp(argv[i], "--lon")) {
            if (take_arg(argv, argc, &i, "--lon", cli_lon, sizeof cli_lon) != 0)
                return 1;
            if (!is_number(cli_lon)) {
                fprintf(stderr, "--lon must be a number\n");
                return 1;
            }
        } else if (!strcmp(argv[i], "--city")) {
            if (take_arg(argv, argc, &i, "--city", cli_city, sizeof cli_city) != 0)
                return 1;
            if (!cli_city[0]) {
                fprintf(stderr, "--city must not be empty\n");
                return 1;
            }
        } else if (!strcmp(argv[i], "--once")) {
            once = 1;
        } else if (!strcmp(argv[i], "--no-errors")) {
            no_errors = 1;
        } else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            usage();
            return 0;
        } else {
            fprintf(stderr, "unexpected argument: %s\n", argv[i]);
            return 1;
        }
    }

    if (once && interval >= 0) {
        fprintf(stderr, "--interval cannot be used with --once\n");
        return 1;
    }

    if ((cli_lat[0] != '\0') != (cli_lon[0] != '\0')) {
        fprintf(stderr, "--lat and --lon must be given together\n");
        return 1;
    }

    if (refresh_forecast && !once) {
        /* Signal the running instance to refetch immediately and exit */
        if (signal_running_owmbar() != 0) {
            fprintf(stderr, "no running owmbar instance\n");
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
            /* --lat/--lon pairing is validated at parse time, so a set
             * cli_lat implies a set cli_lon here. */
            if (cli_city[0] != '\0') {
                snprintf(cfg.city, sizeof cfg.city, "%s", cli_city);
                cfg.have_city = 1;
                cfg.location_city = 1; /* CLI city overrides config resolution */
                cfg.location_ip = 0;
            }
            if (cli_lat[0] != '\0') {
                snprintf(cfg.lat, sizeof cfg.lat, "%s", cli_lat);
                snprintf(cfg.lon, sizeof cfg.lon, "%s", cli_lon);
                cfg.have_lat = cfg.have_lon = 1;
                cfg.location_ip = 0; /* CLI coordinates override IP resolution */
                cfg.location_city = 0; /* and take precedence over --city */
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
            if (forecast_step > 0)
                cfg.forecast_step = forecast_step;
        }
        if (!reason && !cfg.location_ip) {
            if (cfg.location_city) {
                if (!cfg.have_city)
                    reason = "missing city in config file";
            } else if (!cfg.have_lat || !is_number(cfg.lat))
                reason = "missing or invalid lat in config file";
            else if (!cfg.have_lon || !is_number(cfg.lon))
                reason = "missing or invalid lon in config file";
            else if (!location_coords_valid(cfg.lat, cfg.lon))
                reason = "lat/lon out of range in config file";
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
            if (last_updated_format[0])
                snprintf(cfg.last_updated_format, sizeof cfg.last_updated_format, "%s", last_updated_format);
            if (format[0])
                snprintf(cfg.format, sizeof cfg.format, "%s", format);
            if (tooltip_order[0])
                parse_tooltip_order(tooltip_order, cfg.tooltip_order,
                                    &cfg.tooltip_nfields, NULL, 0);
            if (forecast_fields[0])
                parse_forecast_fields(forecast_fields, cfg.forecast_fields,
                                      &cfg.forecast_nfields, NULL, 0);
            do_fetch(&cfg, eff_fahrenheit, eff_use24);
        }
        if (once)
            break;
        sleep_seconds(eff_interval, &refresh_requested);
    }
}
#endif
