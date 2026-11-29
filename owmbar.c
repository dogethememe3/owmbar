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

#define HOST      "api.openweathermap.org"
#define PORT      "443"
#define MAX_RESP  (1UL << 18) /* max response size, 256 KiB */

/* OpenWeatherMap icon code (first two digits) -> icon, word */
static const struct owm {
    const char *code;
    const char *icon;
    const char *word;
} owm[] = {
    {"01", "☀️",  "sunny"},       {"02", "🌤️", "partly_cloudy"},
    {"03", "☁️",  "cloudy"},      {"04", "☁️",  "cloudy"},
    {"09", "🌧️", "raining"},     {"10", "🌦️", "light_rain"},
    {"11", "⛈️", "storm"},       {"13", "❄️",  "snow"},
    {"45", "🌫️", "mist"},        {"48", "🌫️", "mist"},
    {"50", "🌫️", "mist"},        {"51", "🌫️", "mist"},
    {"52", "🌫️", "mist"},        {"53", "🌫️", "mist"},
    {"70", "🌦️", "light_rain"},  {"71", "🌦️", "light_rain"},
    {"72", "🌧️", "raining"},     {"73", "🌧️", "raining"},
    {"74", "🌧️", "raining"},     {"75", "🌧️", "raining"},
    {"76", "🌧️", "raining"},     {"77", "🌧️", "raining"},
    {"80", "🌧️", "raining"},     {"81", "🌧️", "raining"},
    {"82", "🌧️", "raining"},     {"95", "⛈️", "storm"},
    {"96", "⛈️", "storm"},       {"99", "⛈️", "storm"},
};

/* Fallback entry for unknown icon codes. */
static const struct owm owm_fallback = {"", "☁️", "cloudy"};

/* Look up an OpenWeatherMap icon code (first two digits); returns the
 * matching table entry, or the fallback entry for unknown codes. */
static const struct owm *owm_lookup(const char *code)
{
    if (code[0] && code[1]) {
        char prefix[3] = {code[0], code[1], 0};
        for (size_t i = 0; i < sizeof owm / sizeof owm[0]; i++)
            if (strcmp(owm[i].code, prefix) == 0)
                return &owm[i];
    }
    return &owm_fallback;
}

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
            "  --lang CODE                    API language code (e.g. de, fr); defaults to system locale\n"
            "  --interval SECONDS             refresh interval in seconds (default: 3600)\n"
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

/* --- config file ------------------------------------------------------ */

/* Tooltip measurement fields, in default display order. */
enum tooltip_field {
    TOOLTIP_WIND = 0,
    TOOLTIP_HUMIDITY,
    TOOLTIP_PRESSURE,
    TOOLTIP_VISIBILITY,
    TOOLTIP_CLOUD_COVER,
    TOOLTIP_HIGH_LOW,
    TOOLTIP_SUNRISE,
    TOOLTIP_SUNSET,
    TOOLTIP_NFIELDS
};

static const char *tooltip_field_names[] = {
    "wind", "humidity", "pressure", "visibility",
    "cloud-cover", "high-low", "sunrise", "sunset",
};

/* Parse a comma-separated list of tooltip field names into order (at most
 * TOOLTIP_NFIELDS entries) and set *nfields; unknown tokens are skipped.
 * Returns 0 on success, -1 if any token was unknown. */
static int parse_tooltip_order(const char *val, int *order, int *nfields)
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
        if (len >= sizeof name) {
            bad = 1;
            continue;
        }
        memcpy(name, start, len);
        name[len] = 0;
        int idx = -1;
        for (int i = 0; i < TOOLTIP_NFIELDS; i++) {
            if (strcmp(name, tooltip_field_names[i]) == 0) {
                idx = i;
                break;
            }
        }
        if (idx < 0) {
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

struct config {
    char api_key[128];
    char lat[32];
    char lon[32];
    int have_key, have_lat, have_lon;
    int location_ip; /* 1 = resolve from IP (default), 0 = use lat/lon */
    int fahrenheit;  /* 1 = fahrenheit, 0 = celsius (default) */
    int use24;       /* 1 = 24h (default), 0 = 12h */
    char lang[8];    /* API language code (from config) */
    int have_lang;   /* 1 = lang set in config file */
    double interval; /* refresh interval in seconds (default 3600) */
    int timeout_s;   /* network timeout in seconds (default 15) */
    char forecast_date_format[64]; /* strftime format of the forecast day header */
    int forecast_days; /* days shown in the forecast table (default 0 = all) */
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
};

/* Unknown config keys already warned about (config is reloaded every refresh cycle). */
static char warned_keys[8][64];
static int n_warned_keys = 0;

/* Invalid config values already warned about. */
static char warned_bad[8][128];
static int n_warned_bad = 0;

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

/* Warn once per invalid config value (config is reloaded every refresh
 * cycle); suppress when the table is full. */
static void warn_bad_value(const char *key, const char *val)
{
    char msg[128];
    snprintf(msg, sizeof msg, "%s=%s", key, val);
    int seen = 0;
    for (int i = 0; i < n_warned_bad; i++) {
        if (strcmp(warned_bad[i], msg) == 0) {
            seen = 1;
            break;
        }
    }
    if (!seen && (size_t)n_warned_bad < sizeof warned_bad / sizeof warned_bad[0]) {
        snprintf(warned_bad[n_warned_bad++], sizeof warned_bad[0], "%s", msg);
        fprintf(stderr, "owmbar: invalid config value: %s\n", msg);
    }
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

static int load_config(const char *path, struct config *cfg)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    cfg->location_ip = 1; /* default: resolve location from IP */
    cfg->fahrenheit = 0;  /* default: celsius */
    cfg->use24 = 1;       /* default: 24h */
    cfg->interval = 3600.0; /* default: 1 hour */
    cfg->timeout_s = 15;   /* default: 15 seconds */
    cfg->forecast_days = 0; /* default: all days */
    cfg->tooltip_nfields = TOOLTIP_NFIELDS; /* default: all fields, in order */
    for (int i = 0; i < TOOLTIP_NFIELDS; i++)
        cfg->tooltip_order[i] = i;
    snprintf(cfg->forecast_date_format, sizeof cfg->forecast_date_format,
             "%s", "%a %d/%m"); /* default: e.g. "Sat 29/11" */
    char line[512];
    while (fgets(line, sizeof line, f)) {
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
            if (strcmp(val, "manual") == 0)
                cfg->location_ip = 0;
            else if (strcmp(val, "ip") != 0)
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
            double v = atof(val);
            if (isfinite(v) && v > 0 && v <= 86400.0)
                cfg->interval = v;
            else
                warn_bad_value(p, val);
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
        } else if (strcmp(p, "format") == 0) {
            copy_cfg_value(p, val, cfg->format, sizeof cfg->format);
        } else if (strcmp(p, "tooltip-order") == 0) {
            /* Comma-separated list of field names; fields are shown in the
             * listed order and unlisted fields are hidden. */
            if (parse_tooltip_order(val, cfg->tooltip_order,
                                    &cfg->tooltip_nfields) != 0)
                warn_bad_value(p, val);
        } else {
            /* The config is reloaded every refresh cycle, so warn once per
             * unknown key instead of spamming stderr every interval. */
            int seen = 0;
            for (int i = 0; i < n_warned_keys; i++) {
                if (strcmp(warned_keys[i], p) == 0) {
                    seen = 1;
                    break;
                }
            }
            if (!seen) {
                if ((size_t)n_warned_keys < sizeof warned_keys / sizeof warned_keys[0]) {
                    snprintf(warned_keys[n_warned_keys++],
                             sizeof warned_keys[0], "%s", p);
                    fprintf(stderr, "owmbar: unknown config key: %s\n", p);
                }
            }
        }
    }
    fclose(f);
    return 0;
}

/* Create all missing parent directories of path (root to leaf). */
static int mkdir_parents(const char *path)
{
    char dir[PATH_MAX];
    snprintf(dir, sizeof dir, "%s", path);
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
static int ensure_config(const char *path)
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
        "# lat=\n"
        "# lon=\n"
        "# units=celsius|fahrenheit\n"
        "# time-format=24|12\n"
        "# lang=<code>  # language for API descriptions (default: system locale)\n"
        "# interval=3600\n"
        "# forecast-days=1-5 (0 = no forecast)\n"
        "# format=%c %t\n"
        "# tooltip-order=wind,humidity,pressure,visibility,cloud-cover,high-low,sunrise,sunset\n";
    if (write(fd, tmpl, sizeof tmpl - 1) < 0) {
        close(fd);
        return -1;
    }
    close(fd);
    return 0;
}

/* valid finite number (optional sign, digits, optional fraction)? */
static int is_number(const char *s)
{
    char *end;
    double v = strtod(s, &end);
    return end != s && *end == 0 && isfinite(v);
}

/* --- TLS (same pattern as cwttr) -------------------------------------- */

/* Resolve host:port with a timeout; returns 0 on success, -1 on failure. */
static int resolve_host(const char *host, const char *port, struct addrinfo **res, int timeout_s);

/*
 * Connect with a timeout, so an unresponsive server cannot hang the
 * program. Returns 0 on success, -1 on failure or timeout.
 */
static int connect_with_timeout(int fd, const struct sockaddr *addr, socklen_t addrlen, int timeout_s)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0)
        return -1;
    int rc = connect(fd, addr, addrlen);
    if (rc == 0) {
        fcntl(fd, F_SETFL, flags);
        return 0;
    }
    if (rc == -1 && errno == EINPROGRESS) {
        struct pollfd pfd = {fd, POLLOUT, 0};
        int pr = poll(&pfd, 1, timeout_s * 1000);
        fcntl(fd, F_SETFL, flags);
        if (pr == 1) {
            int so_error = 0;
            socklen_t len = sizeof so_error;
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &len) != 0)
                return -1;
            return so_error == 0 ? 0 : -1;
        }
        return -1;
    }
    return -1;
}

/*
 * Lazily created and kept for the lifetime of the process (single-threaded
 * main path), so it is not recreated on every fetch.
 */
static SSL_CTX *ssl_ctx = NULL;

static int tls_connect(const char *host, const char *port,
                       SSL **ssl, int *fd_out, int timeout_s)
{
    if (!ssl_ctx) {
        ssl_ctx = SSL_CTX_new(TLS_client_method());
        if (!ssl_ctx)
            return -1;
        SSL_CTX_set_default_verify_paths(ssl_ctx);
        SSL_CTX_set_verify(ssl_ctx, SSL_VERIFY_PEER, NULL);
    }

    SSL *s = SSL_new(ssl_ctx);
    if (!s)
        return -1;

    struct addrinfo *res = NULL;
    if (resolve_host(host, port, &res, timeout_s) != 0) {
        SSL_free(s);
        return -1;
    }

    int fd = -1;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0)
            continue;
        if (connect_with_timeout(fd, ai->ai_addr, ai->ai_addrlen, timeout_s) == 0)
            break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) {
        SSL_free(s);
        return -1;
    }

    struct timeval tv = {timeout_s, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);

    SSL_set_fd(s, fd);
    SSL_set_tlsext_host_name(s, host);
    /* Verify the certificate against the hostname; without this any cert
     * trusted by the system CA store would pass the handshake. */
    X509_VERIFY_PARAM *param = SSL_get0_param(s);
    if (!param || X509_VERIFY_PARAM_set1_host(param, host, 0) != 1) {
        close(fd);
        SSL_free(s);
        return -1;
    }
    X509_VERIFY_PARAM_set_hostflags(param, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
    if (SSL_connect(s) != 1) {
        close(fd);
        SSL_free(s);
        return -1;
    }

    *ssl = s;
    *fd_out = fd;
    return 0;
}

/* Return the value of a hex digit, or -1 if not a hex digit. */
static int hexval(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

/* Decode a "Transfer-Encoding: chunked" body in place; returns the new
 * length, or -1 on malformed framing. */
static size_t dechunk(char *buf, size_t len)
{
    size_t src = 0, dst = 0;
    for (;;) {
        /* Chunk size: up to 8 hex digits followed by CRLF. */
        unsigned long size = 0;
        size_t n = 0;
        while (n < 8 && src + n < len) {
            int h = hexval(buf[src + n]);
            if (h < 0)
                break;
            size = size * 16 + (unsigned long)h;
            n++;
        }
        if (n == 0 || src + n + 1 >= len || buf[src + n] != '\r' ||
            buf[src + n + 1] != '\n')
            return -1;
        src += n + 2;
        if (size > len - src)
            return -1;
        memcpy(buf + dst, buf + src, size);
        dst += size;
        src += size;
        if (src + 1 >= len || buf[src] != '\r' || buf[src + 1] != '\n')
            return -1;
        src += 2;
        if (size == 0)
            break;
    }
    buf[dst] = 0;
    return dst;
}

/* Return 1 if the header section of resp (resp..sep) declares
 * "Transfer-Encoding: chunked". */
static int headers_chunked(const char *resp, const char *sep)
{
    const char *p = resp;
    while (p < sep) {
        /* +2 so the CRLF terminating the last header line (at sep) is found */
        const char *eol = memchr(p, '\r', (size_t)(sep - p) + 2);
        if (!eol)
            break;
        size_t len = (size_t)(eol - p);
        if (len > 18 && strncasecmp(p, "transfer-encoding:", 18) == 0) {
            const char *v = p + 18;
            while (v < eol && (*v == ' ' || *v == '\t'))
                v++;
            if ((size_t)(eol - v) == 7 && strncasecmp(v, "chunked", 7) == 0)
                return 1;
        }
        p = eol + 2;
    }
    return 0;
}

/*
 * Perform a GET over TLS, returning the response body (NUL-terminated,
 * malloc'd) in *body. Returns 0 on HTTP 200, -1 on connection failure,
 * -2 on non-200 status. If status is not NULL, it is set to the HTTP
 * status code on a non-200 response (0 if it could not be parsed).
 */
static int fetch_json(const char *host, const char *port, const char *path,
                      char **body, int *status, int timeout_s)
{
    SSL *ssl;
    int fd;
    if (tls_connect(host, port, &ssl, &fd, timeout_s) != 0)
        return -1;

    char req[1024];
    int n = snprintf(req, sizeof req,
                     "GET %s HTTP/1.1\r\n"
                     "Host: %s\r\n"
                     "User-Agent: owmbar/1.0\r\n"
                     "Accept: application/json\r\n"
                     "Connection: close\r\n\r\n",
                     path, host);

    /* Start with a small buffer and grow it as needed, up to MAX_RESP. */
    size_t cap = 4096;
    char *resp = malloc(cap);
    if (!resp) {
        SSL_shutdown(ssl);
        SSL_free(ssl);
        close(fd);
        return -1;
    }
    int ok = n > 0 && (size_t)n < sizeof req && SSL_write(ssl, req, n) == n;
    if (ok) {
        size_t len = 0;
        ssize_t r;
        while (len < MAX_RESP) {
            if (len == cap) {
                size_t ncap = cap * 2;
                if (ncap > MAX_RESP)
                    ncap = MAX_RESP;
                char *nb = realloc(resp, ncap);
                if (!nb) {
                    free(resp);
                    SSL_shutdown(ssl);
                    SSL_free(ssl);
                    close(fd);
                    return -1;
                }
                resp = nb;
                cap = ncap;
            }
            r = SSL_read(ssl, resp + len, (int)(cap - len));
            if (r <= 0)
                break;
            len += (size_t)r;
        }
        if (len == MAX_RESP || r < 0) {
            /* The response was truncated: either the buffer filled up or the
             * connection dropped mid-response. Treat it as a failure instead
             * of parsing a partial body, which could otherwise be returned
             * as success. */
            free(resp);
            return -1;
        }
        resp[len] = 0;
    }
    SSL_shutdown(ssl);
    SSL_free(ssl);
    close(fd);

    /* Parse the status line generically so HTTP/1.0 and HTTP/1.1 responses
     * are both recognized. */
    int code = 0;
    if (ok && sscanf(resp, "HTTP/%*d.%*d %d", &code) == 1) {
        if (code == 200) {
            const char *b = strstr(resp, "\r\n\r\n");
            if (b) {
                int chunked = headers_chunked(resp, b);
                /* Reuse the response buffer for the body instead of copying
                 * it a second time. */
                size_t blen = strlen(b + 4);
                memmove(resp, b + 4, blen + 1);
                *body = resp;
                if (chunked && dechunk(*body, strlen(*body)) == (size_t)-1) {
                    /* The server declared chunked encoding but the body is
                     * not valid chunk framing. */
                    free(*body);
                    return -1;
                }
                return 0;
            }
        } else if (status) {
            /* Record the status code on every non-200 response so retries
             * don't act on a stale code from a previous attempt. */
            *status = code;
        }
    }
    free(resp);
    return ok ? -2 : -1;
}

/* --- JSON parser ------------------------------------------------------- */

enum json_type { JSON_NULL, JSON_BOOL, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT };

struct json_value;

struct json_member {
    char *key;                 /* malloc'd, unescaped */
    struct json_value *value;
};

struct json_value {
    enum json_type type;
    union {
        double number;
        int boolean;
        char *string;          /* malloc'd, NUL-terminated, unescaped */
        struct json_value **items;   /* array: nitems elements */
        struct json_member *members; /* object: nmembers members */
    };
    size_t nitems;    /* arrays */
    size_t nmembers;  /* objects */
};

/* Free a parsed JSON value tree recursively. */
static void json_free(struct json_value *v)
{
    if (!v)
        return;
    switch (v->type) {
    case JSON_STRING:
        free(v->string);
        break;
    case JSON_ARRAY:
        for (size_t i = 0; i < v->nitems; i++)
            json_free(v->items[i]);
        free(v->items);
        break;
    case JSON_OBJECT:
        for (size_t i = 0; i < v->nmembers; i++) {
            free(v->members[i].key);
            json_free(v->members[i].value);
        }
        free(v->members);
        break;
    default:
        break;
    }
    free(v);
}

/* Skip whitespace. */
static void json_skip_ws(const char **p, const char *end)
{
    while (*p < end && (**p == ' ' || **p == '\t' || **p == '\n' || **p == '\r'))
        (*p)++;
}

/* Value of a hex digit, or -1. */
static int json_hexval(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

/* Encode codepoint cp as UTF-8 into out; returns the number of bytes written. */
static int json_encode_utf8(unsigned int cp, char *out)
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    } else if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    } else if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    } else {
        out[0] = (char)(0xF0 | (cp >> 18));
        out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[3] = (char)(0x80 | (cp & 0x3F));
        return 4;
    }
}

/*
 * Parse a JSON string value. *p points at the opening quote; on success it is
 * advanced past the closing quote and *out receives a malloc'd, unescaped,
 * NUL-terminated string. Returns 0 on success, -1 on malformed input.
 */
static int json_parse_string(const char **p, const char *end, char **out)
{
    const char *s = *p;
    if (s >= end || *s != '"')
        return -1;
    s++;
    size_t cap = 32, len = 0;
    char *buf = malloc(cap);
    if (!buf)
        return -1;
    int closed = 0;
    while (s < end) {
        char c = *s;
        if (c == '"') {
            s++;
            closed = 1;
            break;
        }
        if (c != '\\') {
            /* raw byte (incl. multi-byte UTF-8); grow and copy */
            if (len + 1 >= cap) {
                cap *= 2;
                char *nb = realloc(buf, cap);
                if (!nb) { free(buf); return -1; }
                buf = nb;
            }
            buf[len++] = c;
            s++;
            continue;
        }
        /* escape sequence */
        s++;
        if (s >= end)
            goto fail;
        char e = *s;
        unsigned int cp;
        switch (e) {
        case '"':  cp = '"'; s++; break;
        case '\\': cp = '\\'; s++; break;
        case '/':  cp = '/'; s++; break;
        case 'b':  cp = '\b'; s++; break;
        case 'f':  cp = '\f'; s++; break;
        case 'n':  cp = '\n'; s++; break;
        case 'r':  cp = '\r'; s++; break;
        case 't':  cp = '\t'; s++; break;
        case 'u':
            if (s + 4 >= end)
                goto fail;
            cp = 0;
            for (int i = 0; i < 4; i++) {
                int h = json_hexval(s[1 + i]);
                if (h < 0)
                    goto fail;
                cp = (cp << 4) | (unsigned int)h;
            }
            s += 5;
            /* surrogate pair? */
            if (cp >= 0xD800 && cp <= 0xDBFF) {
                if (s + 5 >= end || *s != '\\' || s[1] != 'u')
                    goto fail;
                unsigned int lo = 0;
                for (int i = 0; i < 4; i++) {
                    int h = json_hexval(s[2 + i]);
                    if (h < 0)
                        goto fail;
                    lo = (lo << 4) | (unsigned int)h;
                }
                if (lo < 0xDC00 || lo > 0xDFFF)
                    goto fail;
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                s += 6;
            } else if (cp >= 0xD800 && cp <= 0xDFFF) {
                /* Unpaired surrogate: not valid UTF-8. */
                goto fail;
            }
            break;
        default:
            goto fail;
        }
        char enc[4];
        int n = json_encode_utf8(cp, enc);
        if (len + (size_t)n + 1 >= cap) {
            cap *= 2;
            char *nb = realloc(buf, cap);
            if (!nb) { free(buf); return -1; }
            buf = nb;
        }
        memcpy(buf + len, enc, n);
        len += (size_t)n;
    }
    if (!closed)
        goto fail;
    buf[len] = 0;
    *out = buf;
    *p = s;
    return 0;
fail:
    free(buf);
    return -1;
}

/* Parse a JSON number starting at *p (a digit or '-'); advances *p past it. */
static int json_parse_number(const char **p, const char *end, double *out)
{
    const char *s = *p;
    if (s >= end || (*s != '-' && (*s < '0' || *s > '9')))
        return -1;
    const char *start = s;
    while (s < end && (*s == '-' || *s == '+' || *s == '.' || *s == 'e' || *s == 'E' ||
                       (*s >= '0' && *s <= '9')))
        s++;
    size_t len = (size_t)(s - start);
    char tmp[64];
    if (len >= sizeof tmp)
        return -1;
    memcpy(tmp, start, len);
    tmp[len] = 0;
    char *endp;
    double v = strtod(tmp, &endp);
    if (endp != tmp + len)
        return -1;
    if (!isfinite(v))
        return -1; /* reject overflow to infinity */
    *out = v;
    *p = s;
    return 0;
}

/* Maximum nesting depth accepted by the JSON parser. */
#define JSON_MAX_DEPTH 64

/*
 * Parse a JSON value starting at *p (after skipping whitespace); advances *p
 * past it and sets *out to the malloc'd value. Returns 0 on success, -1 on
 * malformed input (and frees any partial allocation).
 */
static int json_parse_value(const char **p, const char *end, struct json_value **out,
                            int depth)
{
    if (depth > JSON_MAX_DEPTH)
        return -1;
    json_skip_ws(p, end);
    const char *s = *p;
    if (s >= end)
        return -1;
    char c = *s;

    struct json_value *v = malloc(sizeof *v);
    if (!v)
        return -1;

    int rc = -1;
    switch (c) {
    case '{':
        v->type = JSON_OBJECT;
        v->nmembers = 0;
        v->members = NULL;
        s++;
        json_skip_ws(&s, end);
        if (s < end && *s == '}') {
            s++;
            rc = 0;
        } else {
            for (;;) {
                json_skip_ws(&s, end);
                if (s >= end || *s != '"')
                    break;
                char *key = NULL;
                if (json_parse_string(&s, end, &key) != 0)
                    break;
                json_skip_ws(&s, end);
                if (s >= end || *s != ':') {
                    free(key);
                    break;
                }
                s++;
                struct json_value *val = NULL;
                if (json_parse_value(&s, end, &val, depth + 1) != 0) {
                    free(key);
                    break;
                }
                struct json_member *nm = realloc(v->members, (v->nmembers + 1) * sizeof *v->members);
                if (!nm) {
                    free(key);
                    json_free(val);
                    break;
                }
                v->members = nm;
                v->members[v->nmembers].key = key;
                v->members[v->nmembers].value = val;
                v->nmembers++;
                json_skip_ws(&s, end);
                if (s < end && *s == ',') {
                    s++;
                    continue;
                }
                if (s < end && *s == '}') {
                    s++;
                    rc = 0;
                    break;
                }
                break; /* unexpected character */
            }
        }
        if (rc == 0) {
            *p = s;
            *out = v;
        }
        break;
    case '[':
        v->type = JSON_ARRAY;
        v->nitems = 0;
        v->items = NULL;
        s++;
        json_skip_ws(&s, end);
        if (s < end && *s == ']') {
            s++;
            rc = 0;
        } else {
            for (;;) {
                json_skip_ws(&s, end);
                struct json_value *item = NULL;
                if (json_parse_value(&s, end, &item, depth + 1) != 0)
                    break;
                struct json_value **ni = realloc(v->items, (v->nitems + 1) * sizeof *v->items);
                if (!ni) {
                    json_free(item);
                    break;
                }
                v->items = ni;
                v->items[v->nitems++] = item;
                json_skip_ws(&s, end);
                if (s < end && *s == ',') {
                    s++;
                    continue;
                }
                if (s < end && *s == ']') {
                    s++;
                    rc = 0;
                    break;
                }
                break; /* unexpected character */
            }
        }
        if (rc == 0) {
            *p = s;
            *out = v;
        }
        break;
    case '"':
        if (json_parse_string(&s, end, &v->string) == 0) {
            v->type = JSON_STRING;
            *p = s;
            *out = v;
            rc = 0;
        }
        break;
    case 't':
        if (s + 4 <= end && strncmp(s, "true", 4) == 0) {
            v->type = JSON_BOOL;
            v->boolean = 1;
            s += 4;
            *p = s;
            *out = v;
            rc = 0;
        }
        break;
    case 'f':
        if (s + 5 <= end && strncmp(s, "false", 5) == 0) {
            v->type = JSON_BOOL;
            v->boolean = 0;
            s += 5;
            *p = s;
            *out = v;
            rc = 0;
        }
        break;
    case 'n':
        if (s + 4 <= end && strncmp(s, "null", 4) == 0) {
            v->type = JSON_NULL;
            s += 4;
            *p = s;
            *out = v;
            rc = 0;
        }
        break;
    default:
        v->type = JSON_NUMBER;
        if (json_parse_number(&s, end, &v->number) == 0) {
            *p = s;
            *out = v;
            rc = 0;
        }
        break;
    }

    if (rc != 0)
        json_free(v);
    return rc;
}

/* Parse a complete JSON document [s, s+len) into a tree. Returns 0 on success. */
static int json_parse(const char *s, size_t len, struct json_value **out)
{
    const char *end = s + len;
    struct json_value *v = NULL;
    if (json_parse_value(&s, end, &v, 0) != 0)
        return -1;
    json_skip_ws(&s, end);
    if (s != end) {
        json_free(v);
        return -1;
    }
    *out = v;
    return 0;
}

/* Return the value of member `key` in object v, or NULL if absent. */
static const struct json_value *json_obj_get(const struct json_value *v, const char *key)
{
    if (!v || v->type != JSON_OBJECT)
        return NULL;
    for (size_t i = 0; i < v->nmembers; i++)
        if (strcmp(v->members[i].key, key) == 0)
            return v->members[i].value;
    return NULL;
}

/* Return the string value of member `key` in object v, or NULL. */
static const char *json_obj_str(const struct json_value *v, const char *key)
{
    const struct json_value *m = json_obj_get(v, key);
    if (!m || m->type != JSON_STRING)
        return NULL;
    return m->string;
}

/* Return 0 on success (sets *out), -1 if the member is absent or not a number. */
static int json_obj_num(const struct json_value *v, const char *key, double *out)
{
    const struct json_value *m = json_obj_get(v, key);
    if (!m || m->type != JSON_NUMBER)
        return -1;
    *out = m->number;
    return 0;
}

/* round to nearest int (half away from zero); clamp out-of-range values so
 * a corrupted API response cannot cause undefined behavior */
static int round_double(double v)
{
    if (v > (double)INT_MAX)
        return INT_MAX;
    if (v < (double)INT_MIN)
        return INT_MIN;
    return (int)(v + (v >= 0 ? 0.5 : -0.5));
}

/* --- location resolution ------------------------------------------------ */

/*
 * Resolve lat/lon from the client IP via https://ipinfo.io (no key needed).
 * The response contains "loc": "lat,lon".
 */
static int resolve_ip_location(char *lat, size_t lat_sz, char *lon, size_t lon_sz, int timeout_s)
{
    char *body;
    if (fetch_json("ipinfo.io", "443", "/", &body, NULL, timeout_s) != 0)
        return -1;
    struct json_value *root = NULL;
    int rc = -1;
    if (json_parse(body, strlen(body), &root) == 0) {
        const char *loc = json_obj_str(root, "loc");
        if (loc) {
            const char *comma = strchr(loc, ',');
            if (comma) {
                size_t lat_len = (size_t)(comma - loc);
                size_t lon_len = strlen(comma + 1);
                if (lat_len < lat_sz && lon_len < lon_sz) {
                    memcpy(lat, loc, lat_len);
                    lat[lat_len] = 0;
                    memcpy(lon, comma + 1, lon_len);
                    lon[lon_len] = 0;
                    if (is_number(lat) && is_number(lon))
                        rc = 0;
                }
            }
        }
        json_free(root);
    }
    free(body);
    return rc;
}

/* Path of the location cache file in the XDG cache directory; 0 on success. */
static int location_cache_path(char *out, size_t outsz)
{
    char dir[PATH_MAX];
    const char *cache_home = getenv("XDG_CACHE_HOME");
    if (cache_home && cache_home[0]) {
        if (snprintf(dir, sizeof dir, "%s/owmbar", cache_home) >= (int)sizeof dir)
            return -1;
    } else {
        const char *home = getenv("HOME");
        if (!home)
            return -1;
        if (snprintf(dir, sizeof dir, "%s/.cache/owmbar", home) >= (int)sizeof dir)
            return -1;
    }
    return snprintf(out, outsz, "%s/last_location", dir) < (int)outsz ? 0 : -1;
}

/*
 * Cache the resolved location in the XDG cache directory so it can be used as
 * a fallback when the IP lookup is unavailable.
 */
static void save_location_cache(const char *lat, const char *lon)
{
    char file[PATH_MAX + 16];
    if (location_cache_path(file, sizeof file) != 0)
        return;
    /* mkdir_parents creates every directory above the file (including the
     * cache subdirectory), but not the file itself. */
    if (mkdir_parents(file) != 0)
        return;
    FILE *f = fopen(file, "w");
    if (!f)
        return;
    fprintf(f, "%s,%s\n", lat, lon);
    fclose(f);
}

/* Load the cached location. Returns 0 on success, -1 if none is cached. */
static int load_location_cache(char *lat, size_t lat_sz, char *lon, size_t lon_sz)
{
    char file[PATH_MAX + 16];
    if (location_cache_path(file, sizeof file) != 0)
        return -1;
    FILE *f = fopen(file, "r");
    if (!f)
        return -1;
    char line[128] = "";
    if (!fgets(line, sizeof line, f)) {
        fclose(f);
        return -1;
    }
    fclose(f);
    line[strcspn(line, "\r\n")] = 0;
    char *comma = strchr(line, ',');
    if (!comma)
        return -1;
    *comma = 0;
    if (!is_number(line) || !is_number(comma + 1))
        return -1;
    snprintf(lat, lat_sz, "%s", line);
    snprintf(lon, lon_sz, "%s", comma + 1);
    return 0;
}

/* --- forecast ------------------------------------------------------------ */

struct forecast_block {
    struct tm tmt;
    double temp;
    double pop; /* probability of precipitation (0-1) */
    double pod; /* precipitation amount (mm) */
    double gust; /* wind gust speed */
    double dew; /* dew point temperature */
    int ok_gust, ok_dew;
    char icon[16];
};

struct day_forecast {
    char date[11]; /* YYYY-MM-DD */
    struct tm tmt; /* local time of the first block (for the day header) */
    int nblocks;
    struct forecast_block blocks[8];
};

/* In-memory cache of the forecast; the API's grid updates every 3 hours, so
 * most hourly refreshes would refetch identical data. */
static struct day_forecast cached_days[5];
static int cached_ndays = 0;
static time_t cached_at = 0;
static int cached_fahrenheit = -1;
static char cached_lat[32] = "", cached_lon[32] = "";

/* Whether the cached forecast may be reused: fresh enough (the API's grid
 * updates every 3 hours) and for the same location and units. */
static int forecast_cache_valid(const char *lat, const char *lon, int fahrenheit)
{
    return time(NULL) - cached_at < 10800 && cached_ndays > 0 &&
           cached_fahrenheit == fahrenheit &&
           strcmp(cached_lat, lat) == 0 && strcmp(cached_lon, lon) == 0;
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
static int fetch_forecast(const char *host, const char *port, const char *path,
                          struct day_forecast *days, int timeout_s)
{
    char *body;
    if (fetch_json(host, port, path, &body, NULL, timeout_s) != 0)
        return 0;

    struct json_value *root = NULL;
    if (json_parse(body, strlen(body), &root) != 0) {
        free(body);
        return 0;
    }

    struct day_forecast all[6];
    for (int i = 0; i < 6; i++)
        all[i].nblocks = 0;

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
                blk->gust = 0;
                blk->ok_gust = json_obj_num(json_obj_get(el, "wind"), "gust", &blk->gust) == 0;
                blk->dew = 0;
                blk->ok_dew = json_obj_num(json_obj_get(el, "main"), "dew_point", &blk->dew) == 0;
                snprintf(blk->icon, sizeof blk->icon, "%s", icon ? icon : "");
                all[i].nblocks++;
            }
        }
    }
    json_free(root);
    free(body);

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

/* append s to buf at pos, bounded; returns new position */
static int append(char *buf, size_t size, int pos, const char *s)
{
    if ((size_t)pos >= size)
        return pos;
    size_t l = strlen(s);
    if ((size_t)pos + l + 1 > size)
        l = size - (size_t)pos - 1;
    if (l > 0)
        memcpy(buf + pos, s, l);
    buf[pos + (int)l] = 0;
    return pos + (int)l;
}

/* Number of UTF-8 characters in s. */
static size_t utf8_charlen(const char *s)
{
    size_t n = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if ((*p & 0xC0) == 0x80)
            continue; /* continuation byte */
        n++;
    }
    return n;
}

/* Left-align s in out, space-padded to width w (bounded by n bytes). */
static void pad_left(char *out, size_t n, const char *s, int w)
{
    size_t bytes = strlen(s);
    if (bytes > n - 1)
        bytes = n - 1;
    size_t chars = utf8_charlen(s);
    size_t total = (size_t)w;
    if (chars > total)
        chars = total;
    if (total > n - 1)
        total = n - 1;
    size_t pad = (total > chars) ? total - chars : 0;
    if (bytes + pad > n - 1)
        pad = n - 1 - bytes;
    memcpy(out, s, bytes);
    for (size_t i = bytes; i < bytes + pad; i++)
        out[i] = ' ';
    out[bytes + pad] = 0;
}

/* 12-hour value (1-12) and AM/PM marker for tm; the marker is taken from the
 * current LC_TIME locale so it follows the system language */
static void fmt_12h(const struct tm *tm, int *hour_out, char *ampm, size_t ampm_n)
{
    int h = tm->tm_hour % 12;
    if (h == 0)
        h = 12;
    if (strftime(ampm, ampm_n, "%p", tm) == 0 || !ampm[0])
        snprintf(ampm, ampm_n, "%s", tm->tm_hour >= 12 ? "PM" : "AM");
    *hour_out = h;
}

/* "14:35" (24h) or "2:35 PM" (12h) from a local time */
static void fmt_time(const struct tm *tm, int use24, char *out, size_t n)
{
    if (use24)
        snprintf(out, n, "%02d:%02d", tm->tm_hour, tm->tm_min);
    else {
        int h;
        char ampm[16];
        fmt_12h(tm, &h, ampm, sizeof ampm);
        snprintf(out, n, "%d:%02d %s", h, tm->tm_min, ampm);
    }
}

/* Format a Unix timestamp as a local time string ("14:35" or "2:35 PM"). */
static void fmt_unix(time_t ts, int use24, char *out, size_t n)
{
    struct tm tm;
    if (!localtime_r(&ts, &tm))
        out[0] = 0;
    else
        fmt_time(&tm, use24, out, n);
}

/* "01" (24h) or "1 AM" (12h) — hour only, for forecast row labels */
static void fmt_hour(const struct tm *tm, int use24, char *out, size_t n)
{
    if (use24)
        snprintf(out, n, "%02d", tm->tm_hour);
    else {
        int h;
        char ampm[16];
        fmt_12h(tm, &h, ampm, sizeof ampm);
        snprintf(out, n, "%d %s", h, ampm);
    }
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

/* File-scope storage for DNS results: the detached resolver thread writes
 * only here, so a late result can never touch the caller's stack frame. */
static int dns_gen = 0; /* generation of the in-flight lookup */
static struct addrinfo *dns_res = NULL;
static int dns_rc = 2; /* 2 = pending, 0 = resolved, -1 = failed */

struct dns_args {
    const char *host;
    const char *port;
    int gen; /* generation of this lookup */
};

/* Detached resolver thread: runs getaddrinfo and writes the result only to
 * file-scope storage, so a late result can never touch the caller's stack. */
static void *dns_resolve_thread(void *arg)
{
    struct dns_args *a = arg;
    struct addrinfo hints = {0};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
    if (getaddrinfo(a->host, a->port, &hints, &res) == 0) {
        if (a->gen == dns_gen) {
            /* Store in file-scope storage first, then signal completion. */
            dns_res = res;
            dns_rc = 0;
        } else {
            /* A newer lookup has started: discard this stale result. */
            freeaddrinfo(res);
        }
    } else if (a->gen == dns_gen) {
        dns_rc = -1; /* -1 = failed, 0 = resolved */
    }
    return NULL;
}

/*
 * Resolve host:port with a timeout, so an unresponsive DNS server cannot
 * hang the program. Resolution runs in a detached thread; on success the
 * result is handed to the caller, which must freeaddrinfo() it. Returns 0
 * on success, -1 on failure or timeout.
 */
static int resolve_host(const char *host, const char *port, struct addrinfo **res, int timeout_s)
{
    /* Static argument: never freed, so the detached thread can never write
     * to freed memory (it may still be running getaddrinfo when we time out).
     * Safe because resolve_host is only called from the single-threaded main
     * path. */
    static struct dns_args a;
    freeaddrinfo(dns_res); /* free result leaked by a timed-out lookup */
    dns_res = NULL;
    a.host = host;
    a.port = port;
    a.gen = ++dns_gen;
    dns_rc = 2; /* 2 = pending, 0 = resolved, -1 = failed */
    pthread_t t;
    if (pthread_create(&t, NULL, dns_resolve_thread, &a) != 0)
        return -1;
    pthread_detach(t);
    struct timespec ts = {0, 100 * 1000000}; /* 100 ms */
    for (int i = 0; i < timeout_s * 10; i++) {
        nanosleep(&ts, &ts);
        if (dns_rc == 0) {
            *res = dns_res;
            dns_res = NULL; /* ownership transfers to the caller */
            return 0;
        }
        if (dns_rc == -1)
            return -1;
    }
    return -1; /* timed out */
}

/* Language code to pass to the API: from the config file if set, otherwise
 * derived from the system locale (LC_ALL or LANG); empty means English. */
static void resolve_lang(const struct config *cfg, char *out, size_t outsz)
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

/* Build an API query path for the given location and units. */
static void build_query(const char *path, const char *lat, const char *lon,
                        const char *api_key, int fahrenheit, const char *lang,
                        char *out, size_t outsz)
{
    snprintf(out, outsz, "/%s?lat=%s&lon=%s&appid=%s&units=%s",
             path, lat, lon, api_key, fahrenheit ? "imperial" : "metric");
    if (lang[0])
        snprintf(out + strlen(out), outsz - strlen(out), "&lang=%s", lang);
}

/* Weather fields parsed from the API response. */
struct weather {
    double temp, feels, humidity, wind, pressure, visibility, deg, sunrise, sunset;
    double clouds; /* cloud cover (%) */
    double tmax, tmin; /* today's high/low temperature */
    int ok_hum, ok_wind, ok_pres, ok_vis, ok_deg, ok_clouds, ok_tmax, ok_tmin;
    char icon[16];
    char desc[128];
    char name[64];
    int t, f;              /* rounded temperature / feels-like */
    const char *unit;      /* "°C" or "°F" */
    const char *wind_unit; /* "m/s" or "mph" */
    char feelbuf[32];
    char windbuf[32];
    char wb[32], hbuf[16], pbuf[16], vbuf[16], cbuf[16], tlbuf[32];
};

/* Resolve the location (from IP or config) into lat/lon buffers.
 * Returns 0 on success, -1 if it could not be resolved. */
static int resolve_location(const struct config *cfg, char *lat, size_t lat_sz,
                            char *lon, size_t lon_sz)
{
    if (cfg->location_ip) {
        if (resolve_ip_location(lat, lat_sz, lon, lon_sz, cfg->timeout_s) != 0) {
            if (load_location_cache(lat, lat_sz, lon, lon_sz) != 0)
                return -1;
        } else {
            save_location_cache(lat, lon);
        }
    } else {
        snprintf(lat, lat_sz, "%s", cfg->lat);
        snprintf(lon, lon_sz, "%s", cfg->lon);
    }
    return 0;
}

/* Build the tooltip (description, measurements, last updated and forecast
 * table). No-op when the tooltip is disabled or in plain mode. */
static void build_tooltip(const struct config *cfg, int fahrenheit, int use24,
                          const char *lat, const char *lon, const struct weather *w,
                          char *tip, size_t tip_sz)
{
    if (cfg->no_tooltip || cfg->plain)
        return;

    int tl = 0;
    char tbuf[32];
    tl = append(tip, tip_sz, tl, "<b>");
    tl = append(tip, tip_sz, tl, w->desc[0] ? w->desc : "Unknown");
    if (w->name[0]) {
        tl = append(tip, tip_sz, tl, " in ");
        tl = append(tip, tip_sz, tl, w->name);
    }
    tl = append(tip, tip_sz, tl, "</b>\n");
    for (int i = 0; i < cfg->tooltip_nfields; i++) {
        switch (cfg->tooltip_order[i]) {
        case TOOLTIP_WIND:
            if (w->ok_wind && w->wind > 0) {
                tl = append(tip, tip_sz, tl, "Wind: ");
                tl = append(tip, tip_sz, tl, w->wb);
                tl = append(tip, tip_sz, tl, "\n");
            }
            break;
        case TOOLTIP_HUMIDITY:
            if (w->ok_hum && w->humidity >= 0 && w->humidity <= 100) {
                tl = append(tip, tip_sz, tl, "Humidity: ");
                tl = append(tip, tip_sz, tl, w->hbuf);
                tl = append(tip, tip_sz, tl, "%\n");
            }
            break;
        case TOOLTIP_PRESSURE:
            if (w->ok_pres && w->pressure > 0) {
                tl = append(tip, tip_sz, tl, "Pressure: ");
                tl = append(tip, tip_sz, tl, w->pbuf);
                tl = append(tip, tip_sz, tl, " hPa\n");
            }
            break;
        case TOOLTIP_VISIBILITY:
            if (w->ok_vis && w->visibility > 0) {
                tl = append(tip, tip_sz, tl, "Visibility: ");
                tl = append(tip, tip_sz, tl, w->vbuf);
                tl = append(tip, tip_sz, tl, " km\n");
            }
            break;
        case TOOLTIP_CLOUD_COVER:
            if (w->ok_clouds && w->clouds >= 0 && w->clouds <= 100) {
                tl = append(tip, tip_sz, tl, "Cloud cover: ");
                tl = append(tip, tip_sz, tl, w->cbuf);
                tl = append(tip, tip_sz, tl, "%\n");
            }
            break;
        case TOOLTIP_HIGH_LOW:
            if (w->ok_tmax && w->ok_tmin) {
                tl = append(tip, tip_sz, tl, "High/Low: ");
                tl = append(tip, tip_sz, tl, w->tlbuf);
                tl = append(tip, tip_sz, tl, "\n");
            }
            break;
        case TOOLTIP_SUNRISE:
            if (w->sunrise > 0) {
                fmt_unix((time_t)w->sunrise, use24, tbuf, sizeof tbuf);
                tl = append(tip, tip_sz, tl, "Sunrise: ");
                tl = append(tip, tip_sz, tl, tbuf);
                tl = append(tip, tip_sz, tl, "\n");
            }
            break;
        case TOOLTIP_SUNSET:
            if (w->sunset > 0) {
                fmt_unix((time_t)w->sunset, use24, tbuf, sizeof tbuf);
                tl = append(tip, tip_sz, tl, "Sunset: ");
                tl = append(tip, tip_sz, tl, tbuf);
                tl = append(tip, tip_sz, tl, "\n");
            }
            break;
        default:
            break;
        }
    }

    struct tm now_tm = {0};
    time_t now_ts = time(NULL);
    if (!localtime_r(&now_ts, &now_tm))
        now_tm = (struct tm){0};
    char upddate[16];
    strftime(upddate, sizeof upddate, "%d/%m", &now_tm);
    fmt_time(&now_tm, use24, tbuf, sizeof tbuf);
    tl = append(tip, tip_sz, tl, "Last updated: ");
    tl = append(tip, tip_sz, tl, upddate);
    tl = append(tip, tip_sz, tl, " ");
    tl = append(tip, tip_sz, tl, tbuf);

    char lang[8];
    resolve_lang(cfg, lang, sizeof lang);
    char fquery[512];
    build_query("/data/2.5/forecast", lat, lon, cfg->api_key, fahrenheit, lang,
                fquery, sizeof fquery);
    struct day_forecast days[5];
    int ndays;
    if (cfg->no_forecast) {
        ndays = 0;
    } else if (!cfg->refresh_forecast && forecast_cache_valid(lat, lon, fahrenheit)) {
        memcpy(days, cached_days, sizeof days);
        ndays = cached_ndays;
    } else {
        ndays = fetch_forecast(HOST, PORT, fquery, days, cfg->timeout_s);
        if (ndays > 0) {
            memcpy(cached_days, days, sizeof days);
            cached_ndays = ndays;
            cached_at = time(NULL);
            cached_fahrenheit = fahrenheit;
            snprintf(cached_lat, sizeof cached_lat, "%s", lat);
            snprintf(cached_lon, sizeof cached_lon, "%s", lon);
        }
    }
    if (cfg->forecast_days > 0 && ndays > cfg->forecast_days)
        ndays = cfg->forecast_days;
    if (ndays > 0) {
        /* Horizontal table: one column per day, one row per 3-hour step. */
        char header[5][64];
        char cell[5][8][64];
        char label[8][36];
        int colw[5];
        int nrows = days[0].nblocks;
        if (nrows > 8)
            nrows = 8;
        int lblw = 0;
        for (int b = 0; b < nrows; b++) {
            char ftbuf[32];
            fmt_hour(&days[0].blocks[b].tmt, use24, ftbuf, sizeof ftbuf);
            snprintf(label[b], sizeof label[b], "%s", ftbuf);
            if ((int)utf8_charlen(label[b]) > lblw)
                lblw = (int)utf8_charlen(label[b]);
        }
        for (int d = 0; d < ndays; d++) {
    #pragma GCC diagnostic push
    #pragma GCC diagnostic ignored "-Wformat-nonliteral"
            strftime(header[d], sizeof header[d], cfg->forecast_date_format, &days[d].tmt);
    #pragma GCC diagnostic pop
            colw[d] = (int)utf8_charlen(header[d]);
            for (int b = 0; b < nrows; b++) {
                if (b < days[d].nblocks) {
                    const struct forecast_block *blk = &days[d].blocks[b];
                    char rain[8] = "", precip[16] = "", gust[16] = "", dew[16] = "";
                    if (blk->pop > 0 || cfg->rain_chance_always)
                        snprintf(rain, sizeof rain, " %d%%",
                                 (int)(blk->pop * 100.0 + 0.5));
                    if (blk->pod > 0) {
                        if (blk->pod < 1.0)
                            snprintf(precip, sizeof precip, " %.1fmm", blk->pod);
                        else
                            snprintf(precip, sizeof precip, " %dmm",
                                     (int)(blk->pod + 0.5));
                    }
                    if (blk->ok_gust)
                        snprintf(gust, sizeof gust, " %.1f %s", blk->gust, w->wind_unit);
                    if (blk->ok_dew)
                        snprintf(dew, sizeof dew, " %d%s", round_double(blk->dew), w->unit);
                    snprintf(cell[d][b], sizeof cell[d][b], "%4d%s %s%s%s%s%s",
                             round_double(blk->temp), w->unit,
                             owm_lookup(blk->icon)->icon, rain, precip, gust, dew);
                } else
                    cell[d][b][0] = 0;
                if ((int)utf8_charlen(cell[d][b]) > colw[d])
                    colw[d] = (int)utf8_charlen(cell[d][b]);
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
        for (int b = 0; b < nrows; b++) {
            if (b > 0)
                tl = append(tip, tip_sz, tl, "\n");
            pad_left(pad, sizeof pad, label[b], lblw);
            tl = append(tip, tip_sz, tl, pad);
            tl = append(tip, tip_sz, tl, " ");
            for (int d = 0; d < ndays; d++) {
                if (d > 0)
                    tl = append(tip, tip_sz, tl, " ");
                pad_left(pad, sizeof pad, cell[d][b], colw[d]);
                tl = append(tip, tip_sz, tl, pad);
            }
        }
        tl = append(tip, tip_sz, tl, "</span>");
    }
}

/* Render the one-line text (custom format or default temperature display). */
static void render_text(const struct config *cfg, int use24, const struct weather *w,
                        char *text, size_t text_sz)
{
    if (cfg->format[0]) {
        char sunbuf[16] = "", setbuf[16] = "";
        if (w->sunrise > 0)
            fmt_unix((time_t)w->sunrise, use24, sunbuf, sizeof sunbuf);
        if (w->sunset > 0)
            fmt_unix((time_t)w->sunset, use24, setbuf, sizeof setbuf);
        int x = 0;
        /* Append to text at position x; on truncation clamp x to the last
         * writable position and break out of the switch below. */
#define FMT_APPEND(fmt, ...) do { \
            int n = snprintf(text + x, text_sz - x, fmt, ##__VA_ARGS__); \
            if (n < 0 || (size_t)n >= text_sz - (size_t)x) { \
                x = (int)text_sz - 1; \
                break; \
            } \
            x += n; \
        } while (0)
        for (const char *p = cfg->format; *p && x < (int)text_sz - 1; p++) {
            if (*p == '%' && p[1]) {
                switch (p[1]) {
                case 'c':
                    FMT_APPEND("%s", owm_lookup(w->icon)->icon);
                    break;
                case 'C':
                    FMT_APPEND("%s", w->desc[0] ? w->desc : "");
                    break;
                case 't':
                    FMT_APPEND("%d%s", w->t, w->unit);
                    break;
                case 'f':
                    FMT_APPEND("%s", w->feelbuf);
                    break;
                case 'h':
                    if (w->ok_hum && w->humidity >= 0 && w->humidity <= 100)
                        FMT_APPEND("%d%%", (int)w->humidity);
                    break;
                case 'w':
                    if (w->ok_wind && w->wind > 0)
                        FMT_APPEND("%s", w->wb);
                    break;
                case 'P':
                    if (w->ok_pres && w->pressure > 0)
                        FMT_APPEND("%d hPa", (int)w->pressure);
                    break;
                case 'l':
                    FMT_APPEND("%s", w->name[0] ? w->name : "");
                    break;
                case 'S':
                    FMT_APPEND("%s", sunbuf);
                    break;
                case 's':
                    FMT_APPEND("%s", setbuf);
                    break;
                default:
                    FMT_APPEND("%%%c", p[1]);
                    break;
                }
                p++;
            } else {
                text[x++] = *p;
            }
        }
#undef FMT_APPEND
        text[x] = 0;
    } else {
        snprintf(text, text_sz, "%d%s/%d%s", w->t, w->unit, w->f, w->unit);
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

#ifdef OWMBAR_TEST
/* --- tests (make check) ------------------------------------------------- */

static int n_tests = 0;
static int n_failures = 0;

#define CHECK(cond) do { \
    n_tests++; \
    if (!(cond)) { \
        n_failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

static void test_json_parse(void)
{
    struct json_value *v = NULL;

    CHECK(json_parse("{\"a\":1}", 7, &v) == 0);
    if (v) {
        double d = 0;
        CHECK(v->type == JSON_OBJECT);
        CHECK(json_obj_num(v, "a", &d) == 0 && d == 1.0);
        json_free(v);
        v = NULL;
    }

    CHECK(json_parse("not json", 8, &v) != 0);
    CHECK(json_parse("{\"a\":}", 7, &v) != 0);
    CHECK(json_parse("", 0, &v) != 0);

    /* Numbers that overflow to infinity are rejected. */
    CHECK(json_parse("1e400", 5, &v) != 0);
    CHECK(json_parse("-1e400", 6, &v) != 0);
    CHECK(json_parse("1e308", 5, &v) == 0);
    if (v) {
        json_free(v);
        v = NULL;
    }

    /* Out-of-range numbers clamp instead of undefined behavior. */
    CHECK(round_double(1e308) == INT_MAX);
    CHECK(round_double(-1e308) == INT_MIN);
    CHECK(round_double(1.5) == 2);
    CHECK(round_double(-1.5) == -2);

    /* Nesting depth cap: 64 levels parse, 65 levels fail. */
    char buf[256];
    for (int i = 0; i < 64; i++)
        buf[i] = '[';
    buf[64] = '1';
    for (int i = 0; i < 64; i++)
        buf[65 + i] = ']';
    buf[129] = 0;
    CHECK(json_parse(buf, 129, &v) == 0);
    if (v) {
        json_free(v);
        v = NULL;
    }
    for (int i = 0; i < 65; i++)
        buf[i] = '[';
    buf[65] = '1';
    for (int i = 0; i < 65; i++)
        buf[66 + i] = ']';
    buf[132] = 0;
    CHECK(json_parse(buf, 132, &v) != 0);

    /* Unpaired surrogates are rejected. */
    CHECK(json_parse("{\"a\":\"\\uDC00\"}", 14, &v) != 0);
    /* Surrogate pairs decode to 4-byte UTF-8 (U+1F600). */
    CHECK(json_parse("{\"a\":\"\\uD83D\\uDE00\"}", 20, &v) == 0);
    if (v) {
        const char *s = json_obj_str(v, "a");
        CHECK(s != NULL && strcmp(s, "\xF0\x9F\x98\x80") == 0);
        json_free(v);
        v = NULL;
    }
}

static void test_is_number(void)
{
    CHECK(is_number("3.5") == 1);
    CHECK(is_number("-5") == 1);
    CHECK(is_number("abc") == 0);
    CHECK(is_number("") == 0);
    CHECK(is_number("1e400") == 0);
}

static void test_load_config(void)
{
    const char *path = "/tmp/owmbar-test-config";
    FILE *f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "FAIL: cannot create %s\n", path);
        return;
    }
    fputs("api_key=abc123\nunits=fahrenheit\ninterval=300\ntimeout=30\nlocation=manual\n"
          "lat=40.7128\nlon=-74.0060\n", f);
    fclose(f);

    struct config cfg = {0};
    CHECK(load_config(path, &cfg) == 0);
    CHECK(cfg.have_key == 1);
    CHECK(cfg.fahrenheit == 1);
    CHECK(cfg.interval == 300.0);
    CHECK(cfg.timeout_s == 30);
    CHECK(cfg.location_ip == 0);
    CHECK(is_number(cfg.lat) && is_number(cfg.lon));

    remove(path);
}

static void test_truncated_values(void)
{
    const char *path = "/tmp/owmbar-test-config-trunc";
    FILE *f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "FAIL: cannot create %s\n", path);
        return;
    }
    fputs("api_key=", f);
    for (int i = 0; i < 130; i++)
        fputc('a', f);
    fputs("\nlang=abcdefghijklmnop\nformat=%c%t\n", f);
    fclose(f);

    struct config cfg = {0};
    CHECK(load_config(path, &cfg) == 0);
    CHECK(cfg.have_key == 0);   /* truncated api_key is rejected */
    CHECK(cfg.have_lang == 0);  /* truncated lang is rejected */
    CHECK(strcmp(cfg.format, "%c%t") == 0); /* short format accepted */

    remove(path);
}

static void test_tooltip_order(void)
{
    const char *path = "/tmp/owmbar-test-config-tooltip";
    FILE *f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "FAIL: cannot create %s\n", path);
        return;
    }
    fputs("api_key=abc123\ntooltip-order=sunset,wind,humidity\n", f);
    fclose(f);

    struct config cfg = {0};
    CHECK(load_config(path, &cfg) == 0);
    CHECK(cfg.tooltip_nfields == 3);
    CHECK(cfg.tooltip_order[0] == TOOLTIP_SUNSET);
    CHECK(cfg.tooltip_order[1] == TOOLTIP_WIND);
    CHECK(cfg.tooltip_order[2] == TOOLTIP_HUMIDITY);

    /* Default: all fields, in order. */
    FILE *f2 = fopen(path, "w");
    if (f2) {
        fputs("api_key=abc123\n", f2);
        fclose(f2);
        struct config cfg2 = {0};
        CHECK(load_config(path, &cfg2) == 0);
        CHECK(cfg2.tooltip_nfields == TOOLTIP_NFIELDS);
        for (int i = 0; i < TOOLTIP_NFIELDS; i++)
            CHECK(cfg2.tooltip_order[i] == i);
    }

    /* Unknown tokens are skipped with a warning; duplicates skipped. */
    FILE *f3 = fopen(path, "w");
    if (f3) {
        fputs("api_key=abc123\ntooltip-order=wind,bogus,wind,humidity\n", f3);
        fclose(f3);
        struct config cfg3 = {0};
        CHECK(load_config(path, &cfg3) == 0);
        CHECK(cfg3.tooltip_nfields == 2);
        CHECK(cfg3.tooltip_order[0] == TOOLTIP_WIND);
        CHECK(cfg3.tooltip_order[1] == TOOLTIP_HUMIDITY);
    }

    remove(path);
}

static void test_pad_left(void)
{
    char buf[16];
    pad_left(buf, sizeof buf, "ab", 5);
    CHECK(strcmp(buf, "ab   ") == 0);
    pad_left(buf, sizeof buf, "hello", 3);
    CHECK(strcmp(buf, "hello") == 0);
    pad_left(buf, 4, "hello", 3);
    CHECK(strcmp(buf, "hel") == 0);
}

static void test_fmt_unix(void)
{
    setenv("TZ", "UTC", 1);
    tzset();
    char buf[32];
    fmt_unix(0, 1, buf, sizeof buf);
    CHECK(strcmp(buf, "00:00") == 0);
    fmt_unix(37235, 0, buf, sizeof buf); /* 1970-01-01 10:20 UTC */
    CHECK(strcmp(buf, "10:20 AM") == 0);
}

static void test_forecast_cache(void)
{
    /* An empty cache is never valid. */
    cached_ndays = 0;
    CHECK(!forecast_cache_valid("52.5", "13.4", 0));

    /* A fresh cache for the same location and units is valid... */
    cached_ndays = 1;
    cached_at = time(NULL);
    cached_fahrenheit = 0;
    snprintf(cached_lat, sizeof cached_lat, "%s", "52.5");
    snprintf(cached_lon, sizeof cached_lon, "%s", "13.4");
    CHECK(forecast_cache_valid("52.5", "13.4", 0));

    /* ...but not for different units or location, and once it goes stale. */
    CHECK(!forecast_cache_valid("52.5", "13.4", 1));
    CHECK(!forecast_cache_valid("1.0", "2.0", 0));
    cached_at = time(NULL) - 10801;
    CHECK(!forecast_cache_valid("52.5", "13.4", 0));

    /* Reset so other tests see a clean cache. */
    cached_ndays = 0;
    cached_at = 0;
    cached_fahrenheit = -1;
    cached_lat[0] = '\0';
    cached_lon[0] = '\0';
}

static void *raise_sigusr1_to_main(void *arg)
{
    pthread_t main_tid = *(pthread_t *)arg;
    sleep_seconds(0.3, NULL);
    pthread_kill(main_tid, SIGUSR1);
    return NULL;
}

static void test_sleep_seconds(void)
{
    struct sigaction sa = {0};
    sa.sa_handler = on_refresh_signal;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGUSR1, &sa, NULL) != 0)
        return;

    refresh_requested = 0;
    pthread_t main_tid = pthread_self(), t;
    if (pthread_create(&t, NULL, raise_sigusr1_to_main, &main_tid) == 0) {
        struct timespec start, end;
        clock_gettime(CLOCK_MONOTONIC, &start);
        sleep_seconds(5.0, &refresh_requested);
        clock_gettime(CLOCK_MONOTONIC, &end);
        double elapsed = (double)(end.tv_sec - start.tv_sec) +
                         (double)(end.tv_nsec - start.tv_nsec) / 1e9;
        CHECK(refresh_requested == 1);
        CHECK(elapsed < 3.0); /* woke early instead of sleeping the full 5s */
        pthread_join(t, NULL);
    }

    refresh_requested = 0;
    struct sigaction def = {0};
    def.sa_handler = SIG_DFL;
    sigemptyset(&def.sa_mask);
    sigaction(SIGUSR1, &def, NULL);
}

static void test_bad_values(void)
{
    const char *path = "/tmp/owmbar-test-config-bad";
    FILE *f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "FAIL: cannot create %s\n", path);
        return;
    }
    fputs("api_key=abc123\nunits=farenheit\ninterval=inf\nforecast-days=7\ntimeout=abc\n"
          "location=manual\nlat=40.7128\nlon=-74.0060\n", f);
    fclose(f);

    /* Capture stderr via dup2 to a temp file. */
    const char *errpath = "/tmp/owmbar-test-stderr";
    int errfd = open(errpath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (errfd < 0) {
        fprintf(stderr, "FAIL: cannot create %s\n", errpath);
        return;
    }
    int old_err = dup2(errfd, 2);
    if (old_err < 0) {
        close(errfd);
        return;
    }

    struct config cfg = {0};
    CHECK(load_config(path, &cfg) == 0);
    CHECK(cfg.fahrenheit == 0); /* units=farenheit not applied */
    CHECK(cfg.interval == 3600.0); /* interval=inf not applied */
    CHECK(cfg.forecast_days == 0 && cfg.no_forecast == 0); /* forecast-days=7 not applied */
    CHECK(cfg.timeout_s == 15); /* timeout=abc not applied, default kept */

    struct config cfg2 = {0};
    CHECK(load_config(path, &cfg2) == 0);

    close(old_err);
    close(errfd);

    /* Each bad value warned exactly once across the two loads. */
    FILE *ef = fopen(errpath, "r");
    if (ef) {
        char line[256];
        int n_units = 0, n_interval = 0, n_days = 0, n_timeout = 0;
        while (fgets(line, sizeof line, ef)) {
            if (strstr(line, "units=farenheit"))
                n_units++;
            else if (strstr(line, "interval=inf"))
                n_interval++;
            else if (strstr(line, "forecast-days=7"))
                n_days++;
            else if (strstr(line, "timeout=abc"))
                n_timeout++;
        }
        fclose(ef);
        CHECK(n_units == 1);
        CHECK(n_interval == 1);
        CHECK(n_days == 1);
        CHECK(n_timeout == 1);
    }
    remove(errpath);
    remove(path);
}

static void test_dechunk(void)
{
    char buf[64];
    const char *ok = "5\r\nHello\r\n6\r\nWorld!\r\n0\r\n\r\n";
    memcpy(buf, ok, strlen(ok));
    CHECK(dechunk(buf, strlen(ok)) == 11);
    CHECK(strcmp(buf, "HelloWorld!") == 0);

    /* Malformed framing is rejected. */
    const char *bad1 = "5\r\nHello\r\n6\r\nWorld!\r\n0\r\n";
    memcpy(buf, bad1, strlen(bad1));
    CHECK(dechunk(buf, strlen(bad1)) == (size_t)-1);
    const char *bad2 = "x\r\nHello\r\n0\r\n\r\n";
    memcpy(buf, bad2, strlen(bad2));
    CHECK(dechunk(buf, strlen(bad2)) == (size_t)-1);
    const char *bad3 = "5\r\nHello";
    memcpy(buf, bad3, strlen(bad3));
    CHECK(dechunk(buf, strlen(bad3)) == (size_t)-1);

    /* Chunked header detection is case-insensitive and line-anchored. */
    const char *resp = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n";
    CHECK(headers_chunked(resp, strstr(resp, "\r\n\r\n")) == 1);
    const char *resp2 = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n\r\n";
    CHECK(headers_chunked(resp2, strstr(resp2, "\r\n\r\n")) == 0);
    const char *resp3 = "HTTP/1.1 200 OK\r\nX-Transfer-Encoding: chunked\r\n\r\n";
    CHECK(headers_chunked(resp3, strstr(resp3, "\r\n\r\n")) == 0);
}

static void test_warn_once_overflow(void)
{
    const char *path = "/tmp/owmbar-test-config-unknown";
    FILE *f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "FAIL: cannot create %s\n", path);
        return;
    }
    fputs("api_key=abc123\n", f);
    for (int i = 0; i < 10; i++)
        fprintf(f, "unknownkey%d=%d\n", i, i);
    fclose(f);

    const char *errpath = "/tmp/owmbar-test-stderr";
    int errfd = open(errpath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (errfd < 0) {
        fprintf(stderr, "FAIL: cannot create %s\n", errpath);
        return;
    }
    int old_err = dup2(errfd, 2);
    if (old_err < 0) {
        close(errfd);
        return;
    }

    struct config cfg = {0};
    CHECK(load_config(path, &cfg) == 0);
    struct config cfg2 = {0};
    CHECK(load_config(path, &cfg2) == 0);

    close(old_err);
    close(errfd);

    /* Each unknown key warned at most once across the two loads, even though
     * more than 8 keys overflow the warn-once table. */
    FILE *ef = fopen(errpath, "r");
    if (ef) {
        char line[256];
        int counts[10] = {0};
        while (fgets(line, sizeof line, ef)) {
            for (int i = 0; i < 10; i++) {
                char pat[32];
                snprintf(pat, sizeof pat, "unknownkey%d", i);
                if (strstr(line, pat))
                    counts[i]++;
            }
        }
        fclose(ef);
        for (int i = 0; i < 10; i++)
            CHECK(counts[i] <= 1);
    }
    remove(errpath);
    remove(path);
}

int main(void)
{
    test_json_parse();
    test_is_number();
    test_load_config();
    test_truncated_values();
    test_tooltip_order();
    test_pad_left();
    test_fmt_unix();
    test_forecast_cache();
    test_sleep_seconds();
    test_dechunk();
    test_bad_values();
    test_warn_once_overflow();
    printf("ran %d tests, %d failures\n", n_tests, n_failures);
    return n_failures == 0 ? 0 : 1;
}
#endif
