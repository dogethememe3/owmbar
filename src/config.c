#define _POSIX_C_SOURCE 200809
#include <ctype.h>
#include <errno.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "config.h"
#include "location.h"

static const char *tooltip_field_names[] = {
    "wind", "feels-like", "humidity", "pressure", "visibility",
    "cloud-cover", "high-low", "sunrise", "sunset",
    "precipitation", "precip-now", "air-quality",
};
/* The names array must stay index-aligned with enum tooltip_field:
 * parse_tooltip_order iterates TOOLTIP_NFIELDS entries, so a mismatch
 * would read out of bounds. Fail the build instead (negative array size). */
typedef char tooltip_field_names_align_check[
    (sizeof(tooltip_field_names) / sizeof(tooltip_field_names[0])
        == TOOLTIP_NFIELDS) ? 1 : -1];

static const char *forecast_field_names[] = {
    "wind", "gust", "feels-like", "humidity",
};
/* Same index-alignment guarantee as tooltip_field_names above. */
typedef char forecast_field_names_align_check[
    (sizeof(forecast_field_names) / sizeof(forecast_field_names[0])
        == FORECAST_NFIELDS) ? 1 : -1];
/* Parse a comma-separated list of field names (names[0..nnames-1]) into
 * order (at most nnames entries) and set *nfields; unknown tokens are
 * skipped. Returns 0 on success, -1 if any token was unknown. If bad_field
 * is non-NULL, the first unknown token is copied into it (truncated). */
static int parse_field_list(const char *val, const char *const *names,
                            int nnames, int *order, int *nfields,
                            char *bad_field, size_t bad_sz)
{
    *nfields = 0;
    int bad = 0;
    const char *tok = val;
    while (*tok) {
        while (*tok == ' ' || *tok == '\t' || *tok == ',')
            tok++;
        if (!*tok)
            break;
        const char *start = tok;
        while (*tok && *tok != ',' && *tok != ' ' && *tok != '\t')
            tok++;
        size_t len = (size_t)(tok - start);
        char name[32];
        if (len >= sizeof name)
            len = sizeof name - 1; /* truncate; a long token cannot match */
        memcpy(name, start, len);
        name[len] = 0;
        int idx = -1;
        for (int i = 0; i < nnames; i++) {
            if (strcmp(name, names[i]) == 0) {
                idx = i;
                break;
            }
        }
        if (idx < 0) {
            if (!bad && bad_field && bad_sz > 0)
                snprintf(bad_field, bad_sz, "%s", name);
            bad = 1;
            continue;
        }
        int dup = 0;
        for (int j = 0; j < *nfields; j++) {
            if (order[j] == idx)
                dup = 1;
        }
        if (!dup)
            order[(*nfields)++] = idx;
    }
    return bad ? -1 : 0;
}

int parse_tooltip_order(const char *val, int *order, int *nfields,
                        char *bad_field, size_t bad_sz)
{
    return parse_field_list(val, tooltip_field_names, TOOLTIP_NFIELDS,
                            order, nfields, bad_field, bad_sz);
}

int parse_forecast_fields(const char *val, int *order, int *nfields,
                          char *bad_field, size_t bad_sz)
{
    return parse_field_list(val, forecast_field_names, FORECAST_NFIELDS,
                            order, nfields, bad_field, bad_sz);
}
/* Warn-once storage: the config is reloaded every refresh cycle, so repeated
 * problems must not spam stderr. Each table holds the full messages already
 * printed; once full, further distinct messages are silently dropped. */
struct warn_table {
    char entries[16][160];
    int n;
};

static struct warn_table warned_keys = {0};
static struct warn_table warned_bad = {0};

/* Print "prefix msg" the first time it is seen; later repeats are suppressed
 * (warned_bad) and the table never grows past its capacity. */
static void warn_once(struct warn_table *t, const char *prefix, const char *msg)
{
    char line[sizeof t->entries[0]];
    snprintf(line, sizeof line, "%s%s", prefix, msg);
    for (int i = 0; i < t->n; i++) {
        if (strcmp(t->entries[i], line) == 0)
            return;
    }
    if (t->n >= (int)(sizeof t->entries / sizeof t->entries[0]))
        return; /* table full: stay silent like before */
    snprintf(t->entries[t->n++], sizeof t->entries[0], "%s", line);
    fprintf(stderr, "%s\n", line);
}

/* Warn once per invalid config value (config is reloaded every refresh
 * cycle); suppress when the table is full. */
static void warn_bad_value(const char *key, const char *val)
{
    /* key and val each come from a config line of at most 511 characters */
    char msg[1024];
    snprintf(msg, sizeof msg, "%s=%s", key, val);
    warn_once(&warned_bad, "invalid config value: ", msg);
}

/* Copy a config value into dst; returns 0 on success or -1 if val would be
 * truncated (warns once in that case). */
static int copy_cfg_value(const char *key, const char *val, char *dst, size_t sz)
{
    if (strlen(val) >= sz) {
        warn_bad_value(key, val);
        return -1;
    }
    snprintf(dst, sz, "%s", val);
    return 0;
}
/* Parse a 0/1 boolean config value; warn on anything else. */

int load_config(const char *path, struct config *cfg)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    cfg->location_ip = 1; /* default: resolve location from IP */
    snprintf(cfg->location_providers, sizeof cfg->location_providers, "%s", "ipinfo");
    cfg->fahrenheit = 0;  /* default: celsius */
    cfg->use24 = 1;       /* default: 24h */
    cfg->interval = 3600.0; /* default: 1 hour */
    cfg->timeout_s = 15;   /* default: 15 seconds */
    cfg->forecast_days = 3; /* default: 3 days */
    cfg->forecast_step = 3; /* default: every 3-hour block */
    cfg->tooltip_nfields = TOOLTIP_NFIELDS; /* default: all fields, in order */
    for (int i = 0; i < TOOLTIP_NFIELDS; i++)
        cfg->tooltip_order[i] = i;
    cfg->forecast_nfields = 0; /* default: no extra per-block metrics */
    snprintf(cfg->forecast_date_format, sizeof cfg->forecast_date_format,
             "%s", "%a %d/%m"); /* default: e.g. "Sat 29/11" */
    char line[512];
    while (fgets(line, sizeof line, f)) {
        /* A line without a newline was truncated by fgets: consume the
         * remainder so it is not reparsed as a fresh key=value line. */
        if (!strchr(line, '\n')) {
            int c;
            while ((c = fgetc(f)) != EOF && c != '\n')
                ;
            continue;
        }
        char *p = line;
        while (*p && isspace((unsigned char)*p))
            p++;
        if (*p == '#' || *p == '\n' || !*p)
            continue;
        char *eq = strchr(p, '=');
        if (!eq)
            continue;
        *eq = 0;
        char *val = eq + 1;
        while (*val && isspace((unsigned char)*val))
            val++;
        char *kend = p + strlen(p);
        while (kend > p && isspace((unsigned char)kend[-1]))
            *--kend = 0;
        char *vend = val + strlen(val);
        while (vend > val && isspace((unsigned char)vend[-1]))
            *--vend = 0;
        if (!val[0])
            continue;
        if (strcmp(p, "api_key") == 0) {
            if (copy_cfg_value(p, val, cfg->api_key, sizeof cfg->api_key) == 0)
                cfg->have_key = 1;
        } else if (strcmp(p, "lat") == 0) {
            if (copy_cfg_value(p, val, cfg->lat, sizeof cfg->lat) == 0)
                cfg->have_lat = 1;
        } else if (strcmp(p, "lon") == 0) {
            if (copy_cfg_value(p, val, cfg->lon, sizeof cfg->lon) == 0)
                cfg->have_lon = 1;
        } else if (strcmp(p, "location") == 0) {
            if (strcmp(val, "manual") == 0) {
                cfg->location_ip = 0;
                cfg->location_city = 0;
            } else if (strcmp(val, "city") == 0) {
                cfg->location_ip = 0;
                cfg->location_city = 1;
            } else if (strcmp(val, "ip") != 0)
                warn_bad_value(p, val);
        } else if (strcmp(p, "city") == 0) {
            if (copy_cfg_value(p, val, cfg->city, sizeof cfg->city) == 0)
                cfg->have_city = 1;
        } else if (strcmp(p, "location-providers") == 0) {
            /* Comma-separated list of IP geolocation providers, tried in
             * order; only known provider names are accepted. */
            if (location_provider_list_valid(val))
                copy_cfg_value(p, val, cfg->location_providers,
                               sizeof cfg->location_providers);
            else
                warn_bad_value(p, val);
        } else if (strcmp(p, "units") == 0) {
            if (strcmp(val, "fahrenheit") == 0)
                cfg->fahrenheit = 1;
            else if (strcmp(val, "celsius") == 0)
                cfg->fahrenheit = 0;
            else
                warn_bad_value(p, val);
        } else if (strcmp(p, "time-format") == 0) {
            if (strcmp(val, "12") == 0)
                cfg->use24 = 0;
            else if (strcmp(val, "24") == 0)
                cfg->use24 = 1;
            else
                warn_bad_value(p, val);
        } else if (strcmp(p, "lang") == 0) {
            if (copy_cfg_value(p, val, cfg->lang, sizeof cfg->lang) == 0)
                cfg->have_lang = 1;
        } else if (strcmp(p, "rain-chance") == 0) {
            if (strcmp(val, "always") == 0)
                cfg->rain_chance_always = 1;
            else if (strcmp(val, "auto") != 0)
                warn_bad_value(p, val);
        } else if (strcmp(p, "interval") == 0) {
            char *end;
            double v = strtod(val, &end);
            if (end == val || *end != 0 || !isfinite(v) || !(v > 0) || v > 86400.0)
                warn_bad_value(p, val);
            else
                cfg->interval = v;
        } else if (strcmp(p, "timeout") == 0) {
            char *end;
            long v = strtol(val, &end, 10);
            if (end == val || *end != 0 || v < 1 || v > 86400) {
                warn_bad_value(p, val);
            } else {
                cfg->timeout_s = (int)v;
            }
        } else if (strcmp(p, "forecast-date-format") == 0) {
            copy_cfg_value(p, val, cfg->forecast_date_format,
                           sizeof cfg->forecast_date_format);
        } else if (strcmp(p, "last-updated-format") == 0) {
            copy_cfg_value(p, val, cfg->last_updated_format,
                           sizeof cfg->last_updated_format);
        } else if (strcmp(p, "forecast-days") == 0) {
            char *end;
            long v = strtol(val, &end, 10);
            if (end == val || *end != 0) {
                warn_bad_value(p, val);
            } else if (v == 0) {
                cfg->no_forecast = 1;
            } else if (v >= 1 && v <= 5) {
                cfg->forecast_days = (int)v;
            } else {
                warn_bad_value(p, val);
            }
        } else if (strcmp(p, "forecast-step") == 0) {
            if (strcmp(val, "3") == 0)
                cfg->forecast_step = 3;
            else if (strcmp(val, "6") == 0)
                cfg->forecast_step = 6;
            else
                warn_bad_value(p, val);
        } else if (strcmp(p, "format") == 0) {
            copy_cfg_value(p, val, cfg->format, sizeof cfg->format);
        } else if (strcmp(p, "tooltip-order") == 0) {
            /* Comma-separated list of field names; fields are shown in the
             * listed order and unlisted fields are hidden. */
            if (parse_tooltip_order(val, cfg->tooltip_order,
                                    &cfg->tooltip_nfields, NULL, 0) != 0)
                warn_bad_value(p, val);
        } else if (strcmp(p, "forecast-fields") == 0) {
            /* Comma-separated list of per-block metrics appended to the
             * forecast table cells, in the listed order. */
            if (parse_forecast_fields(val, cfg->forecast_fields,
                                      &cfg->forecast_nfields, NULL, 0) != 0)
                warn_bad_value(p, val);
        } else {
            warn_once(&warned_keys, "unknown config key: ", p);
        }
    }
    fclose(f);
    return 0;
}
/* Create all missing parent directories of path (root to leaf). Returns -1
 * if path does not fit in PATH_MAX; truncating it would create directories
 * along a shortened path and then operate on the wrong file. */
int mkdir_parents(const char *path)
{
    char dir[PATH_MAX];
    int n = snprintf(dir, sizeof dir, "%s", path);
    if (n < 0 || (size_t)n >= sizeof dir)
        return -1;
    size_t len = strlen(dir);
    for (size_t i = 1; i < len; i++) {
        if (dir[i] == '/') {
            dir[i] = 0;
            if (mkdir(dir, 0700) != 0 && errno != EEXIST)
                return -1;
            dir[i] = '/';
        }
    }
    return 0;
}

/* Create the config directory and a template config file if missing. */
int ensure_config(const char *path)
{
    if (mkdir_parents(path) != 0)
        return -1;
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        return errno == EEXIST ? 0 : -1;
    static const char tmpl[] =
        "# owmbar configuration\n"
        "# Put your OpenWeatherMap API key in api_key.\n"
        "api_key=\n"
        "location=ip\n"
        "# location=city resolves a city name via the geocoding API:\n"
        "# location=city\n"
        "# city=New York\n"
        "# available providers: ipinfo,ip-info,ipdata,openipdata,hackmyip,ipaddress-you,ipadresimne\n"
        "# location-providers=ipinfo\n"
        "# lat=\n"
        "# lon=\n"
        "# units=celsius\n"
        "# time-format=24\n"
        "# language for API descriptions (default: system locale)\n"
        "# lang=<code>\n"
        "# interval=3600\n"
        "# timeout=15\n"
        "# forecast-date-format=%a %d/%m\n"
        "# last-updated-format=\n"
        "# 0 = no forecast\n"
        "# forecast-days=3\n"
        "# forecast-step=3\n"
        "# forecast-fields=\n"
        "# rain-chance=auto\n"
        "# format=\n"
        "# tooltip-order=wind,humidity,pressure,visibility,cloud-cover,high-low,sunrise,sunset\n";
    if (write(fd, tmpl, sizeof tmpl - 1) != (ssize_t)(sizeof tmpl - 1)) {
        close(fd);
        unlink(path);
        return -1;
    }
    close(fd);
    return 0;
}

/* valid finite number (optional sign, digits, optional fraction)? */
int is_number(const char *s)
{
    char *end;
    double v = strtod(s, &end);
    return end != s && *end == 0 && isfinite(v);
}
/* Language code to pass to the API: from the config file if set, otherwise
 * derived from the system locale (LC_ALL or LANG); empty means English. */
void resolve_lang(const struct config *cfg, char *out, size_t outsz)
{
    const char *locale = NULL;
    if (cfg->have_lang) {
        snprintf(out, outsz, "%s", cfg->lang);
        return;
    }
    locale = getenv("LC_ALL");
    if (!locale || !locale[0])
        locale = getenv("LANG");
    if (!locale || !locale[0]) {
        out[0] = 0;
        return;
    }
    size_t i = 0;
    for (const char *p = locale; *p && *p != '_' && *p != '.' && i + 1 < outsz; p++)
        out[i++] = (char)tolower((unsigned char)*p);
    out[i] = 0;
}
