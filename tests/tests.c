/* Test suite for owmbar. Not compiled by default; built and run by
 * `make check`. Includes all module sources so the tests can reach their
 * static functions; OWMBAR_TEST excludes the production main() from the
 * include. */
#define OWMBAR_TEST
#include "../src/icons.c"
#include "../src/country.c"
#include "../src/json.c"
#include "../src/net.c"
#include "../src/config.c"
#include "../src/location.c"
#include "../src/forecast.c"
#include "../src/time.c"
#include "../src/str.c"
#include "../src/tooltip.c"
#include "../src/forecast_table.c"
#include "../src/main.c"
#include "../src/fetch.c"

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

    /* The precipitation field is parsed by name. */
    FILE *f4 = fopen(path, "w");
    if (f4) {
        fputs("api_key=abc123\ntooltip-order=precipitation\n", f4);
        fclose(f4);
        struct config cfg4 = {0};
        CHECK(load_config(path, &cfg4) == 0);
        CHECK(cfg4.tooltip_nfields == 1);
        CHECK(cfg4.tooltip_order[0] == TOOLTIP_PRECIP);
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

static void test_forecast_table(void)
{
    /* The forecast table must fit within FORECAST_TABLE_MAX_WIDTH columns,
     * otherwise lines wrap in the tooltip and break the grid. */
    struct day_forecast days[3];
    for (int d = 0; d < 3; d++) {
        struct tm t;
        memset(&t, 0, sizeof t);
        t.tm_year = 2026 - 1900;
        t.tm_mon = 10; /* November */
        t.tm_mday = 30;
        t.tm_hour = 1;
        time_t ts = mktime(&t) + (time_t)d * 86400;
        localtime_r(&ts, &days[d].tmt);
        days[d].nblocks = 8;
        days[d].tmax = d == 0 ? -8.0 : d == 1 ? -5.0 : -2.0;
        days[d].tmin = d == 0 ? -10.0 : d == 1 ? -7.0 : -4.0;
        days[d].ok_tmax = days[d].ok_tmin = 1;
        for (int b = 0; b < 8; b++) {
            struct forecast_block *blk = &days[d].blocks[b];
            blk->temp = d == 0 ? -9.0 : d == 1 ? -6.0 : -3.0;
            blk->pop = (d == 1 && b == 0) ? 0.3 : 0.0;
            blk->pod = (d == 2 && b == 4) ? 0.5 : 0.0;
            snprintf(blk->icon, sizeof blk->icon, "%s", "01d");
            blk->tmt.tm_hour = 1 + 3 * b;
        }
    }

    struct config cfg = {0};
    strcpy(cfg.forecast_date_format, "%a %d/%m");

    struct weather w = {0};
    w.unit = "°C";

    char tip[4096];
    append_forecast_table(tip, sizeof tip, 0, days, 3, 1, &cfg, &w);
    tip[sizeof tip - 1] = '\0';

    /* Strip HTML tags so the measured width matches the rendered width. */
    char plain[4096];
    size_t o = 0;
    for (const char *p = tip; *p; p++) {
        if (*p == '<') {
            while (*p && *p != '>')
                p++;
            continue; /* skip the tag including '>' */
        }
        plain[o++] = *p;
    }
    plain[o] = '\0';

    const char *labels[8] = {"01", "04", "07", "10", "13", "16", "19", "22"};
    char *line = strtok(plain, "\n");
    int nlines = 0;
    while (line != NULL) {
        nlines++;
        CHECK((int)utf8_charlen(line) <= FORECAST_TABLE_MAX_WIDTH);
        if (nlines == 1) {
            /* Header row contains every day's date. */
            CHECK(strstr(line, "30/11") != NULL);
            CHECK(strstr(line, "01/12") != NULL);
            CHECK(strstr(line, "02/12") != NULL);
        } else if (nlines <= 9) {
            const char *label = labels[nlines - 2];
            size_t ll = strlen(label);
            CHECK(strncmp(line, label, ll) == 0 && line[ll] == ' ');
            /* Every day's column must be non-empty on every row. */
            CHECK(strstr(line, "-9°C") != NULL);
            CHECK(strstr(line, "-6°C") != NULL);
            CHECK(strstr(line, "-3°C") != NULL);
            if (nlines == 2)
                CHECK(strstr(line, "30%") != NULL); /* rain chance */
            if (nlines == 6)
                CHECK(strstr(line, "0.5mm") != NULL); /* precipitation */
        } else {
            /* High/low row: one below the 3-hour steps. */
            CHECK(strstr(line, "-8°C/-10°C") != NULL);
            CHECK(strstr(line, "-5°C/-7°C") != NULL);
            CHECK(strstr(line, "-2°C/-4°C") != NULL);
        }
        line = strtok(NULL, "\n");
    }
    CHECK(nlines == 10); /* header + one row per 3-hour step + high/low */
}

static void test_tooltip_precipitation(void)
{
    /* Pre-populate the forecast cache so build_tooltip doesn't hit the network. */
    struct day_forecast days[2];
    memset(days, 0, sizeof days);
    time_t now_ts = time(NULL);
    struct tm now_tm = {0};
    localtime_r(&now_ts, &now_tm);
    char today[11], tomorrow[11];
    strftime(today, sizeof today, "%Y-%m-%d", &now_tm);
    struct tm t2 = now_tm;
    t2.tm_mday++;
    time_t ts2 = mktime(&t2);
    localtime_r(&ts2, &t2);
    strftime(tomorrow, sizeof tomorrow, "%Y-%m-%d", &t2);

    days[0].nblocks = 8;
    for (int b = 0; b < 8; b++) {
        days[0].blocks[b].pod = 0.5; /* 4.0 mm total today */
        snprintf(days[0].blocks[b].icon, sizeof days[0].blocks[b].icon, "%s", "01");
    }
    snprintf(days[0].date, sizeof days[0].date, "%s", today);
    days[1].nblocks = 8;
    for (int b = 0; b < 8; b++) {
        days[1].blocks[b].pod = 0.2;
        snprintf(days[1].blocks[b].icon, sizeof days[1].blocks[b].icon, "%s", "01");
    }
    snprintf(days[1].date, sizeof days[1].date, "%s", tomorrow);

    memcpy(cached_days, days, sizeof cached_days);
    cached_ndays = 2;
    cached_at = time(NULL);
    cached_fahrenheit = 0;
    snprintf(cached_lat, sizeof cached_lat, "%s", "52.5");
    snprintf(cached_lon, sizeof cached_lon, "%s", "13.4");

    struct config cfg = {0};
    strcpy(cfg.api_key, "abc123");
    cfg.tooltip_nfields = TOOLTIP_NFIELDS;
    for (int i = 0; i < TOOLTIP_NFIELDS; i++)
        cfg.tooltip_order[i] = i;

    struct weather w = {0};
    w.unit = "°C";
    snprintf(w.desc, sizeof w.desc, "%s", "clear sky");

    char tip[4096];
    build_tooltip(&cfg, 0, 1, "52.5", "13.4", &w, tip, sizeof tip);
    CHECK(strstr(tip, "Precipitation: 4 mm") != NULL);

    /* No precipitation today -> line hidden. */
    for (int b = 0; b < 8; b++)
        days[0].blocks[b].pod = 0;
    memcpy(cached_days, days, sizeof cached_days);
    build_tooltip(&cfg, 0, 1, "52.5", "13.4", &w, tip, sizeof tip);
    CHECK(strstr(tip, "Precipitation:") == NULL);

    /* Unlisted fields are hidden even when data is present. */
    for (int b = 0; b < 8; b++)
        days[0].blocks[b].pod = 0.5;
    memcpy(cached_days, days, sizeof cached_days);
    cfg.tooltip_nfields = 1;
    cfg.tooltip_order[0] = TOOLTIP_WIND;
    build_tooltip(&cfg, 0, 1, "52.5", "13.4", &w, tip, sizeof tip);
    CHECK(strstr(tip, "Precipitation:") == NULL);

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
    CHECK(cfg.forecast_days == 3 && cfg.no_forecast == 0); /* forecast-days=7 not applied, default kept */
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

static void test_iso_country_name(void)
{
    CHECK(strcmp(iso_country_name("PL"), "Poland") == 0);
    CHECK(strcmp(iso_country_name("US"), "United States") == 0);
    CHECK(strcmp(iso_country_name("TW"), "Taiwan") == 0);
    /* Unknown code falls back to the raw code. */
    CHECK(strcmp(iso_country_name("XX"), "XX") == 0);
    /* Empty or NULL input is returned unchanged. */
    CHECK(iso_country_name("") == "");
    CHECK(iso_country_name(NULL) == NULL);
}

static void test_tooltip_label(void)
{
    CHECK(strcmp(tooltip_label("en", TOOLTIP_WIND), "Wind:") == 0);
    CHECK(strcmp(tooltip_label("", TOOLTIP_WIND), "Wind:") == 0);
    /* Unsupported languages fall back to English. */
    CHECK(strcmp(tooltip_label("ja", TOOLTIP_WIND), "Wind:") == 0);
    CHECK(strcmp(tooltip_last_updated("ja"), "Last updated:") == 0);
    CHECK(strcmp(tooltip_label("de", TOOLTIP_HUMIDITY), "Luftfeuchtigkeit:") == 0);
    CHECK(strcmp(tooltip_label("de", TOOLTIP_SUNSET), "Sonnenuntergang:") == 0);
    CHECK(strcmp(tooltip_label("pl", TOOLTIP_PRESSURE), "Ciśnienie:") == 0);
    CHECK(strcmp(tooltip_label("pl", TOOLTIP_SUNRISE), "Wschód") == 0);
    CHECK(strcmp(tooltip_label("fr", TOOLTIP_WIND), "Vent:") == 0);
    CHECK(strcmp(tooltip_label("ru", TOOLTIP_WIND), "Ветер:") == 0);
    CHECK(strcmp(tooltip_label("uk", TOOLTIP_WIND), "Вітер:") == 0);
    CHECK(strcmp(tooltip_label("cs", TOOLTIP_WIND), "Vět:") == 0);
    CHECK(strcmp(tooltip_label("sk", TOOLTIP_WIND), "Vetr:") == 0);
    CHECK(strcmp(tooltip_label("hu", TOOLTIP_WIND), "Szél:") == 0);
    CHECK(strcmp(tooltip_label("it", TOOLTIP_WIND), "Vento:") == 0);
    CHECK(strcmp(tooltip_label("es", TOOLTIP_WIND), "Viento:") == 0);
    CHECK(strcmp(tooltip_label("nl", TOOLTIP_WIND), "Wind:") == 0);
    CHECK(strcmp(tooltip_label("en", TOOLTIP_PRECIP), "Precipitation:") == 0);
    CHECK(strcmp(tooltip_label("de", TOOLTIP_PRECIP), "Niederschlag:") == 0);
    CHECK(strcmp(tooltip_label("pl", TOOLTIP_PRECIP), "Opad:") == 0);
    /* Out-of-range fields return an empty string. */
    CHECK(tooltip_label("en", TOOLTIP_NFIELDS) == "");
    CHECK(tooltip_label("en", -1) == "");
    CHECK(strcmp(tooltip_last_updated("de"), "Letzte Aktualisierung:") == 0);
    CHECK(strcmp(tooltip_last_updated("pl"), "Ostatnia aktualizacja:") == 0);
    CHECK(strcmp(tooltip_last_updated("fr"), "Dernière mise à jour:") == 0);
    CHECK(strcmp(tooltip_last_updated("ru"), "Последнее обновление:") == 0);
    CHECK(strcmp(tooltip_last_updated("uk"), "Останнє оновлення:") == 0);
    CHECK(strcmp(tooltip_last_updated("cs"), "Poslední aktualizace:") == 0);
    CHECK(strcmp(tooltip_last_updated("sk"), "Posledná aktualizácia:") == 0);
    CHECK(strcmp(tooltip_last_updated("hu"), "Frissítve:") == 0);
    CHECK(strcmp(tooltip_last_updated("it"), "Ultimo aggiornamento:") == 0);
    CHECK(strcmp(tooltip_last_updated("es"), "Última actualización:") == 0);
    CHECK(strcmp(tooltip_last_updated("nl"), "Laatste update:") == 0);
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
    test_forecast_table();
    test_tooltip_precipitation();
    test_iso_country_name();
    test_tooltip_label();
    test_sleep_seconds();
    test_dechunk();
    test_bad_values();
    test_warn_once_overflow();
    printf("ran %d tests, %d failures\n", n_tests, n_failures);
    return n_failures == 0 ? 0 : 1;
}
