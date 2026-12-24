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

    /* Spec-invalid number shapes are rejected. */
    CHECK(json_parse("5.", 2, &v) != 0);
    CHECK(json_parse("-.5", 3, &v) != 0);
    CHECK(json_parse("1e", 2, &v) != 0);
    CHECK(json_parse("1e+", 3, &v) != 0);
    CHECK(json_parse("1-2", 3, &v) != 0);
    CHECK(json_parse("{\"a\":5.}", 8, &v) != 0);
    CHECK(json_parse("1.5e3", 5, &v) == 0);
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
          "lat=40.7128\nlon=-74.0060\nforecast-fields=wind,humidity\n", f);
    fclose(f);

    struct config cfg = {0};
    CHECK(load_config(path, &cfg) == 0);
    CHECK(cfg.have_key == 1);
    CHECK(cfg.fahrenheit == 1);
    CHECK(cfg.interval == 300.0);
    CHECK(cfg.timeout_s == 30);
    CHECK(cfg.location_ip == 0);
    CHECK(is_number(cfg.lat) && is_number(cfg.lon));
    CHECK(cfg.forecast_nfields == 2);
    CHECK(cfg.forecast_fields[0] == FORECAST_WIND);
    CHECK(cfg.forecast_fields[1] == FORECAST_HUMIDITY);

    /* An over-long line is consumed in full; its tail must not be reparsed
     * as a fresh key=value line. */
    f = fopen(path, "w");
    if (f) {
        fputs("api_key=", f);
        for (int i = 0; i < 520; i++)
            fputc('a', f);
        fputs("units=fahrenheit\n", f);
        fclose(f);
        struct config cfg2 = {0};
        CHECK(load_config(path, &cfg2) == 0);
        CHECK(cfg2.have_key == 0); /* the long key is truncated and rejected */
        CHECK(cfg2.fahrenheit == 0); /* the line tail was not reparsed */
    }

    remove(path);
}

static void test_location_providers(void)
{
    /* Known and unknown provider names. */
    CHECK(location_provider_valid("ipinfo") == 1);
    CHECK(location_provider_valid("ipadresimne") == 1);
    CHECK(location_provider_valid("bogus") == 0);
    CHECK(location_provider_valid("") == 0);

    /* Comma-separated lists of known names are valid. */
    CHECK(location_provider_list_valid("ipinfo") == 1);
    CHECK(location_provider_list_valid("ipinfo,ip-info") == 1);
    CHECK(location_provider_list_valid(
            "ipinfo,ip-info,ipdata,openipdata,hackmyip,ipaddress-you,ipadresimne") == 1);
    CHECK(location_provider_list_valid("ipinfo,bogus") == 0);
    CHECK(location_provider_list_valid("bogus") == 0);
    CHECK(location_provider_list_valid("") == 0);
    /* No tokens (only separators) is not a valid list. */
    CHECK(location_provider_list_valid(",") == 0);
    CHECK(location_provider_list_valid(",ipinfo,") == 1);

    char lat[32], lon[32];
    struct json_value *v = NULL;

    /* ipinfo.io: "loc": "lat,lon" */
    CHECK(json_parse("{\"loc\":\"40.7128,-74.0060\"}", strlen("{\"loc\":\"40.7128,-74.0060\"}"), &v) == 0);
    if (v) {
        CHECK(parse_loc(v, lat, sizeof lat, lon, sizeof lon) == 0);
        CHECK(strcmp(lat, "40.7128") == 0 && strcmp(lon, "-74.0060") == 0);
        json_free(v);
        v = NULL;
    }

    /* ipinfo.io: a non-numeric loc is rejected. */
    CHECK(json_parse("{\"loc\":\"abc\"}", strlen("{\"loc\":\"abc\"}"), &v) == 0);
    if (v) {
        CHECK(parse_loc(v, lat, sizeof lat, lon, sizeof lon) != 0);
        json_free(v);
        v = NULL;
    }

    /* ipinfo.io: out-of-range coordinates are rejected. */
    CHECK(json_parse("{\"loc\":\"91.0,-74.0060\"}", strlen("{\"loc\":\"91.0,-74.0060\"}"), &v) == 0);
    if (v) {
        CHECK(parse_loc(v, lat, sizeof lat, lon, sizeof lon) != 0);
        json_free(v);
        v = NULL;
    }
    CHECK(json_parse("{\"loc\":\"40.7128,181.0\"}", strlen("{\"loc\":\"40.7128,181.0\"}"), &v) == 0);
    if (v) {
        CHECK(parse_loc(v, lat, sizeof lat, lon, sizeof lon) != 0);
        json_free(v);
        v = NULL;
    }

    /* Boundary coordinates are accepted. */
    CHECK(json_parse("{\"loc\":\"90.0,180.0\"}", strlen("{\"loc\":\"90.0,180.0\"}"), &v) == 0);
    if (v) {
        CHECK(parse_loc(v, lat, sizeof lat, lon, sizeof lon) == 0);
        json_free(v);
        v = NULL;
    }

    /* ipdata.free / openipdata.org: numeric latitude/longitude. */
    CHECK(json_parse("{\"latitude\":40.7128,\"longitude\":-74.0060}",
                     strlen("{\"latitude\":40.7128,\"longitude\":-74.0060}"), &v) == 0);
    if (v) {
        CHECK(parse_num_pair(v, "latitude", "longitude", lat, sizeof lat, lon, sizeof lon) == 0);
        CHECK(is_number(lat) && is_number(lon));
        json_free(v);
        v = NULL;
    }

    /* Out-of-range coordinates are rejected. */
    CHECK(json_parse("{\"latitude\":91,\"longitude\":-74.0060}",
                     strlen("{\"latitude\":91,\"longitude\":-74.0060}"), &v) == 0);
    if (v) {
        CHECK(parse_num_pair(v, "latitude", "longitude", lat, sizeof lat, lon, sizeof lon) != 0);
        json_free(v);
        v = NULL;
    }
    CHECK(json_parse("{\"latitude\":40.7128,\"longitude\":181}",
                     strlen("{\"latitude\":40.7128,\"longitude\":181}"), &v) == 0);
    if (v) {
        CHECK(parse_num_pair(v, "latitude", "longitude", lat, sizeof lat, lon, sizeof lon) != 0);
        json_free(v);
        v = NULL;
    }

    /* ip-info.com: falls back to numbers when loc is missing. */
    CHECK(json_parse("{\"latitude\":40.7128,\"longitude\":-74.0060}",
                     strlen("{\"latitude\":40.7128,\"longitude\":-74.0060}"), &v) == 0);
    if (v) {
        CHECK(parse_ip_info(v, lat, sizeof lat, lon, sizeof lon) == 0);
        CHECK(is_number(lat) && is_number(lon));
        json_free(v);
        v = NULL;
    }

    /* hackmyip.com: nested data.location, string values. */
    CHECK(json_parse("{\"data\":{\"location\":{\"latitude\":\"50.79646\",\"longitude\":\"19.12409\"}}}",
                     strlen("{\"data\":{\"location\":{\"latitude\":\"50.79646\",\"longitude\":\"19.12409\"}}}"), &v) == 0);
    if (v) {
        CHECK(parse_hackmyip(v, lat, sizeof lat, lon, sizeof lon) == 0);
        CHECK(strcmp(lat, "50.79646") == 0 && strcmp(lon, "19.12409") == 0);
        json_free(v);
        v = NULL;
    }

    /* hackmyip.com: out-of-range coordinates are rejected. */
    CHECK(json_parse("{\"data\":{\"location\":{\"latitude\":\"999\",\"longitude\":\"19.12409\"}}}",
                     strlen("{\"data\":{\"location\":{\"latitude\":\"999\",\"longitude\":\"19.12409\"}}}"), &v) == 0);
    if (v) {
        CHECK(parse_hackmyip(v, lat, sizeof lat, lon, sizeof lon) != 0);
        json_free(v);
        v = NULL;
    }

    /* ipaddress.you: nested geo_city.location, numbers. */
    CHECK(json_parse("{\"geo_city\":{\"location\":{\"latitude\":37.751,\"longitude\":-122.419}}}",
                     strlen("{\"geo_city\":{\"location\":{\"latitude\":37.751,\"longitude\":-122.419}}}"), &v) == 0);
    if (v) {
        CHECK(parse_ipaddress_you(v, lat, sizeof lat, lon, sizeof lon) == 0);
        CHECK(is_number(lat) && is_number(lon));
        json_free(v);
        v = NULL;
    }

    /* ipadresimne.net: nested location, numbers. */
    CHECK(json_parse("{\"location\":{\"latitude\":37.422,\"longitude\":-122.085}}",
                     strlen("{\"location\":{\"latitude\":37.422,\"longitude\":-122.085}}"), &v) == 0);
    if (v) {
        CHECK(parse_ipadresimne(v, lat, sizeof lat, lon, sizeof lon) == 0);
        CHECK(is_number(lat) && is_number(lon));
        json_free(v);
        v = NULL;
    }

    /* Config file parsing: a valid list is stored, an invalid one keeps the
     * default. */
    const char *path = "/tmp/owmbar-test-providers";
    FILE *f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "FAIL: cannot create %s\n", path);
        return;
    }
    fputs("api_key=abc123\nlocation-providers=ipinfo,ip-info\n", f);
    fclose(f);
    struct config cfg = {0};
    CHECK(load_config(path, &cfg) == 0);
    CHECK(strcmp(cfg.location_providers, "ipinfo,ip-info") == 0);
    remove(path);

    f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "FAIL: cannot create %s\n", path);
        return;
    }
    fputs("api_key=abc123\nlocation-providers=ipinfo,bogus\n", f);
    fclose(f);
    struct config cfg2 = {0};
    CHECK(load_config(path, &cfg2) == 0);
    CHECK(strcmp(cfg2.location_providers, "ipinfo") == 0);
    remove(path);
}

static void test_city_location(void)
{
    /* URL encoding: unreserved characters pass through, everything else is
     * percent-encoded. */
    char enc[64];
    CHECK(url_encode("New York", enc, sizeof enc) == 0);
    CHECK(strcmp(enc, "New%20York") == 0);
    CHECK(url_encode("a-b.c_d~e", enc, sizeof enc) == 0);
    CHECK(strcmp(enc, "a-b.c_d~e") == 0);
    CHECK(url_encode("x&y=z", enc, sizeof enc) == 0);
    CHECK(strcmp(enc, "x%26y%3Dz") == 0);
    CHECK(url_encode("abcd", enc, 4) == -1); /* would not fit */
    CHECK(url_encode("", enc, sizeof enc) == 0);
    CHECK(enc[0] == 0);

    /* Geocoding response: the first list entry's lat/lon, formatted like
     * parse_num_pair. */
    struct json_value *root = NULL;
    const char *body = "[{\"lat\":52.5,\"lon\":13.4,\"name\":\"Warsaw\"}]";
    CHECK(json_parse(body, strlen(body), &root) == 0);
    char lat[32], lon[32];
    CHECK(geocode_parse_list(root, lat, sizeof lat, lon, sizeof lon) == 0);
    CHECK(strcmp(lat, "52.500000") == 0);
    CHECK(strcmp(lon, "13.400000") == 0);
    json_free(root);
    body = "[]";
    CHECK(json_parse(body, strlen(body), &root) == 0);
    CHECK(geocode_parse_list(root, lat, sizeof lat, lon, sizeof lon) == -1);
    json_free(root);

    /* Manual mode: config lat/lon are used as-is and range-validated. */
    struct config mcfg = {0};
    mcfg.location_ip = 0;
    mcfg.location_city = 0;
    snprintf(mcfg.lat, sizeof mcfg.lat, "%s", "52.5");
    snprintf(mcfg.lon, sizeof mcfg.lon, "%s", "13.4");
    CHECK(resolve_location(&mcfg, lat, sizeof lat, lon, sizeof lon) == 0);
    CHECK(strcmp(lat, "52.5") == 0);
    snprintf(mcfg.lat, sizeof mcfg.lat, "%s", "999");
    CHECK(resolve_location(&mcfg, lat, sizeof lat, lon, sizeof lon) == -1);

    /* Config: location=city with a city key. */
    const char *path = "/tmp/owmbar-test-config-city";
    FILE *f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "FAIL: cannot create %s\n", path);
        return;
    }
    fputs("api_key=abc\nlocation=city\ncity=Warsaw\n", f);
    fclose(f);
    struct config cfg = {0};
    CHECK(load_config(path, &cfg) == 0);
    CHECK(cfg.location_ip == 0);
    CHECK(cfg.location_city == 1);
    CHECK(cfg.have_city == 1);
    CHECK(strcmp(cfg.city, "Warsaw") == 0);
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

    /* A custom last-updated-format is stored; empty means default. */
    FILE *f5 = fopen(path, "w");
    if (f5) {
        fputs("api_key=abc123\nlast-updated-format=%d.%m.%Y %H:%M\n", f5);
        fclose(f5);
        struct config cfg5 = {0};
        CHECK(load_config(path, &cfg5) == 0);
        CHECK(strcmp(cfg5.last_updated_format, "%d.%m.%Y %H:%M") == 0);
    }
    FILE *f6 = fopen(path, "w");
    if (f6) {
        fputs("api_key=abc123\nlast-updated-format=\n", f6);
        fclose(f6);
        struct config cfg6 = {0};
        CHECK(load_config(path, &cfg6) == 0);
        CHECK(cfg6.last_updated_format[0] == '\0');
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

static void test_pad_right(void)
{
    char buf[16];
    pad_right(buf, sizeof buf, "ab", 5);
    CHECK(strcmp(buf, "   ab") == 0);
    pad_right(buf, sizeof buf, "hello", 3);
    CHECK(strcmp(buf, "hello") == 0);
    pad_right(buf, 4, "hello", 3);
    CHECK(strcmp(buf, "hel") == 0);
    pad_right(buf, 0, "ab", 5); /* no-op on an empty buffer */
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

    /* fmt_now: "dd/mm hh:mm" (24h) or "dd/mm h:mm AM/PM" (12h) by default. */
    struct tm now_tm = {0};
    time_t now_ts = time(NULL);
    localtime_r(&now_ts, &now_tm);
    char nowbuf[32];
    CHECK(fmt_now(1, "", nowbuf, sizeof nowbuf) == 11);
    CHECK(nowbuf[2] == '/' && nowbuf[5] == ' ' && nowbuf[8] == ':');
    /* 12h renders the hour as 1-12: two digits (14 chars total) for 10, 11
     * and 12, one digit (13 chars) otherwise. fmt_12h maps hour 0 to 12. */
    int h12 = now_tm.tm_hour % 12;
    if (h12 == 0)
        h12 = 12;
    CHECK(fmt_now(0, "", nowbuf, sizeof nowbuf) == (h12 >= 10 ? 14 : 13));
    /* The date part matches the current local date. */
    char nowdate[16];
    strftime(nowdate, sizeof nowdate, "%d/%m", &now_tm);
    CHECK(strncmp(nowbuf, nowdate, 5) == 0);

    /* A custom format is applied verbatim as a strftime format, regardless
     * of the 24h/12h setting. */
    char custombuf[32];
    char expected[32];
    int expected_len = (int)strftime(expected, sizeof expected, "%d.%m.%Y %H:%M", &now_tm);
    CHECK(fmt_now(1, "%d.%m.%Y %H:%M", custombuf, sizeof custombuf) == expected_len);
    CHECK(strcmp(custombuf, expected) == 0);
    CHECK(fmt_now(0, "%d.%m.%Y %H:%M", custombuf, sizeof custombuf) == expected_len);
    CHECK(strcmp(custombuf, expected) == 0);
    /* 12-hour custom format with the locale AM/PM marker. */
    CHECK(fmt_now(0, "%d/%m %I:%M %p", custombuf, sizeof custombuf) > 0);
    CHECK(custombuf[5] == ' ' && custombuf[8] == ':' && custombuf[11] == ' ');

    /* A custom format whose result does not fit is reported as failure:
     * strftime returns 0 on truncation and leaves the buffer untouched,
     * which callers would otherwise render as garbage. */
    char tiny[8];
    CHECK(fmt_now(1, "%Y%m%d%H%M%S", tiny, sizeof tiny) == -1);

    /* The default format honors the same contract: a result that does not fit
     * is reported as failure (-1), not the would-be length snprintf returns
     * on truncation. The 24h default is always 11 chars, so 8 never fits. */
    char small[8];
    CHECK(fmt_now(1, "", small, sizeof small) == -1);
}

/* Append one forecast list entry to buf (inserting a comma as needed);
 * returns the new length. rain/snow are 3-hour precipitation amounts (mm),
 * rendered as "rain":{"3h":...} / "snow":{"3h":...} when non-zero (the
 * API omits them when dry). */
static size_t append_forecast_block(char *buf, size_t len, size_t cap,
                                    time_t ts, int has_temp, double temp,
                                    double pop, double rain, double snow)
{
    if (len > 0 && buf[len - 1] != '[')
        len += snprintf(buf + len, cap - len, ",");
    if (has_temp)
        len += snprintf(buf + len, cap - len,
                        "{\"dt\":%lld,\"main\":{\"temp\":%.1f},\"pop\":%.1f",
                        (long long)ts, temp, pop);
    else
        len += snprintf(buf + len, cap - len,
                        "{\"dt\":%lld,\"main\":{},\"pop\":%.1f",
                        (long long)ts, pop);
    if (rain > 0)
        len += snprintf(buf + len, cap - len, ",\"rain\":{\"3h\":%.1f}", rain);
    if (snow > 0)
        len += snprintf(buf + len, cap - len, ",\"snow\":{\"3h\":%.1f}", snow);
    len += snprintf(buf + len, cap - len, "}");
    return len;
}

/* Time of a block on 2026-12-03 + d days at the given hour (UTC). */
static time_t forecast_block_ts(int d, int hour)
{
    struct tm t = {0};
    t.tm_year = 2026 - 1900;
    t.tm_mon = 11; /* December */
    t.tm_mday = 3 + d;
    t.tm_hour = hour;
    return mktime(&t);
}

static void test_forecast_parse(void)
{
    setenv("TZ", "UTC", 1);
    tzset();

    struct json_value *root = NULL;
    struct day_forecast days[5];

    char buf[16384];
    size_t len;

    /* Four days: day 0 partial (4 blocks from 04:00), days 1-2 complete
     * (8 blocks), day 3 partial (6 blocks). Only complete days are
     * returned; the nearest rain chance comes from the partial day 0. */
    const int nblocks[4] = {4, 8, 8, 6};
    len = snprintf(buf, sizeof buf, "{\"list\":[");
    for (int d = 0; d < 4; d++) {
        for (int b = 0; b < nblocks[d]; b++)
            len = append_forecast_block(buf, len, sizeof buf,
                                        forecast_block_ts(d, 3 * b + (d == 0 ? 4 : 0)),
                                        1, 10.0 + d + b,
                                        (d == 0 && b == 0) ? 0.4 : 0.1,
                                        d == 1 && b == 0 ? 0.5 : 0.0,
                                        d == 2 && b == 3 ? 1.5 : 0.0);
    }
    len += snprintf(buf + len, sizeof buf - len, "]}");
    CHECK(json_parse(buf, strlen(buf), &root) == 0);
    if (root) {
        int ndays = parse_forecast_list(root, days, &nearest_pop, &nearest_pop_have);
        CHECK(ndays == 2); /* only the complete days 1 and 2 */
        CHECK(nearest_pop_have == 1);
        CHECK(nearest_pop == 0.4);
        CHECK(nearest_dew_have == 0); /* the synthetic blocks have no dew point */
        CHECK(strcmp(days[0].date, "2026-12-04") == 0);
        CHECK(days[0].nblocks == 8);
        CHECK(days[0].ok_tmax && days[0].ok_tmin);
        CHECK(days[0].tmax == 18.0 && days[0].tmin == 11.0);
        CHECK(days[1].tmax == 19.0 && days[1].tmin == 12.0);
        CHECK(days[0].blocks[0].precip == 0.5);
        CHECK(days[1].blocks[3].precip == 1.5);
        CHECK(days[0].blocks[1].precip == 0.0);
        json_free(root);
    }

    /* A day whose blocks all lack main.temp keeps its own slot and is
     * dropped from the result; the later day is returned intact. */
    root = NULL;
    nearest_pop = -1.0;
    nearest_pop_have = 0;
    len = snprintf(buf, sizeof buf, "{\"list\":[");
    for (int b = 0; b < 2; b++)
        len = append_forecast_block(buf, len, sizeof buf, forecast_block_ts(0, 3 * b),
                                    0, 0.0, 0.1, 0.0, 0.0);
    for (int b = 0; b < 8; b++)
        len = append_forecast_block(buf, len, sizeof buf, forecast_block_ts(1, 3 * b),
                                    1, 15.0, 0.2, 0.0, 0.0);
    len += snprintf(buf + len, sizeof buf - len, "]}");
    CHECK(json_parse(buf, strlen(buf), &root) == 0);
    if (root) {
        int ndays = parse_forecast_list(root, days, &nearest_pop, &nearest_pop_have);
        CHECK(ndays == 1);
        CHECK(strcmp(days[0].date, "2026-12-04") == 0);
        CHECK(days[0].nblocks == 8);
        CHECK(nearest_pop_have == 0); /* the nearest day has no valid blocks */
        json_free(root);
    }

    /* Out-of-range or missing dt values are skipped. */
    root = NULL;
    nearest_pop = -1.0;
    nearest_pop_have = 0;
    len = snprintf(buf, sizeof buf, "{\"list\":[");
    len = append_forecast_block(buf, len, sizeof buf, -1, 1, 10.0, 0.1, 0.0, 0.0);
    len = append_forecast_block(buf, len, sizeof buf, 5000000000, 1, 10.0, 0.1, 0.0, 0.0);
    len += snprintf(buf + len, sizeof buf - len, ",{\"main\":{\"temp\":10.0}}");
    len += snprintf(buf + len, sizeof buf - len, "]}");
    CHECK(json_parse(buf, strlen(buf), &root) == 0);
    if (root) {
        int ndays = parse_forecast_list(root, days, &nearest_pop, &nearest_pop_have);
        CHECK(ndays == 0);
        CHECK(nearest_pop_have == 0);
        json_free(root);
    }

    /* Empty or missing list. */
    root = NULL;
    nearest_pop = -1.0;
    nearest_pop_have = 0;
    len = snprintf(buf, sizeof buf, "{\"list\":[]}");
    CHECK(json_parse(buf, strlen(buf), &root) == 0);
    if (root) {
        int ndays = parse_forecast_list(root, days, &nearest_pop, &nearest_pop_have);
        CHECK(ndays == 0);
        CHECK(nearest_pop_have == 0);
        json_free(root);
    }
    root = NULL;
    len = snprintf(buf, sizeof buf, "{}");
    CHECK(json_parse(buf, strlen(buf), &root) == 0);
    if (root) {
        int ndays = parse_forecast_list(root, days, &nearest_pop, &nearest_pop_have);
        CHECK(ndays == 0);
        json_free(root);
    }

    /* Precipitation: rain.3h and snow.3h are summed per block; null means dry. */
    root = NULL;
    nearest_pop = -1.0;
    nearest_pop_have = 0;
    len = snprintf(buf, sizeof buf, "{\"list\":[");
    for (int b = 0; b < 8; b++)
        len = append_forecast_block(buf, len, sizeof buf, forecast_block_ts(0, 3 * b),
                                    1, 15.0, 0.0,
                                    b == 0 ? 0.5 : 0.0, b == 0 ? 0.2 : 0.0);
    len += snprintf(buf + len, sizeof buf - len,
                    ",{\"dt\":%lld,\"main\":{\"temp\":15.0},\"pop\":0.0,"
                    "\"rain\":null,\"snow\":null}",
                    (long long)forecast_block_ts(1, 0));
    len += snprintf(buf + len, sizeof buf - len, "]}");
    CHECK(json_parse(buf, strlen(buf), &root) == 0);
    if (root) {
        int ndays = parse_forecast_list(root, days, &nearest_pop, &nearest_pop_have);
        CHECK(ndays == 1);
        CHECK(days[0].nblocks == 8);
        CHECK(days[0].blocks[0].precip == 0.7);  /* rain + snow summed */
        CHECK(days[0].blocks[1].precip == 0.0);  /* null means dry */
        json_free(root);
    }

    /* More than 5 complete days are capped at 5. */
    root = NULL;
    nearest_pop = -1.0;
    nearest_pop_have = 0;
    len = snprintf(buf, sizeof buf, "{\"list\":[");
    for (int d = 0; d < 6; d++)
        for (int b = 0; b < 8; b++)
            len = append_forecast_block(buf, len, sizeof buf, forecast_block_ts(d, 3 * b),
                                        1, 10.0 + d, 0.0, 0.0, 0.0);
    len += snprintf(buf + len, sizeof buf - len, "]}");
    CHECK(json_parse(buf, strlen(buf), &root) == 0);
    if (root) {
        int ndays = parse_forecast_list(root, days, &nearest_pop, &nearest_pop_have);
        CHECK(ndays == 5);
        json_free(root);
    }
}

/* Parse a captured real /data/2.5/forecast response (tests/fixtures/
 * forecast.json, Bergen NO, 40 entries over 6 dates) and check the parser
 * against the actual API schema. The synthetic tests above build JSON from
 * the schema the parser was written against; this fixture locks in the real
 * schema (rain.3h / snow.3h precipitation, 40-entry 120h window) so a
 * schema-mirroring bug like the historical "pod" key cannot recur. The
 * per-block precipitation is recomputed independently from the raw JSON,
 * matched by timestamp. Run from the repository root (make check does). */
static void test_forecast_fixture(void)
{
    setenv("TZ", "UTC", 1);
    tzset();

    FILE *f = fopen("tests/fixtures/forecast.json", "r");
    CHECK(f != NULL);
    if (!f)
        return;
    char buf[65536]; /* the fixture is ~17 KiB */
    size_t len = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[len] = '\0';
    CHECK(len > 0);

    struct json_value *root = NULL;
    CHECK(json_parse(buf, len, &root) == 0);
    if (!root)
        return;

    /* The real response is a 40-entry (120h) list; cnt agrees with it. */
    const struct json_value *list = json_obj_get(root, "list");
    CHECK(list && list->type == JSON_ARRAY);
    CHECK(list->nitems == 40);
    double cnt = 0;
    CHECK(json_obj_num(root, "cnt", &cnt) == 0 && cnt == 40);

    struct day_forecast days[FORECAST_MAX_DAYS];
    nearest_pop = -1.0;
    nearest_pop_have = 0;
    nearest_dew = -999.0;
    nearest_dew_have = 0;
    int ndays = parse_forecast_list(root, days, &nearest_pop, &nearest_pop_have);
    CHECK(ndays >= 1 && ndays <= FORECAST_MAX_DAYS);
    /* The fixture's first block reports a dew point. */
    CHECK(nearest_dew_have == 1);
    CHECK(nearest_dew == -0.73);

    /* The fixture must contain precipitation, otherwise the per-block
     * precipitation checks below would be vacuous. */
    int wet = 0;
    for (size_t e = 0; e < list->nitems; e++) {
        const struct json_value *el = list->items[e];
        double r = 0, s = 0;
        const struct json_value *rain = json_obj_get(el, "rain");
        if (rain && rain->type == JSON_OBJECT)
            json_obj_num(rain, "3h", &r);
        const struct json_value *snow = json_obj_get(el, "snow");
        if (snow && snow->type == JSON_OBJECT)
            json_obj_num(snow, "3h", &s);
        if (r > 0 || s > 0)
            wet++;
    }
    CHECK(wet > 0);

    char prev_date[11] = "";
    for (int d = 0; d < ndays; d++) {
        CHECK(days[d].date[0] != 0);
        CHECK(strlen(days[d].date) == 10);
        CHECK(strcmp(days[d].date, prev_date) > 0); /* strictly increasing */
        snprintf(prev_date, sizeof prev_date, "%s", days[d].date);
        CHECK(days[d].nblocks >= 1 && days[d].nblocks <= FORECAST_BLOCKS_PER_DAY);
        /* Under UTC the API's 3-hour grid aligns with local midnight, so a
         * complete day runs 00:00 -> 21:00. (day_complete counts blocks and
         * is timezone-independent; see test_forecast_fixture_nonutc.) */
        CHECK(days[d].blocks[0].tmt.tm_hour == 0 && days[d].blocks[0].tmt.tm_min == 0);
        CHECK(days[d].blocks[days[d].nblocks - 1].tmt.tm_hour >= 21);
        CHECK(days[d].ok_tmax && days[d].ok_tmin);
        CHECK(days[d].tmax >= days[d].tmin);
        /* Plausible temperatures: guards against reading a wrong field
         * (e.g. pressure ~1000 would fail the upper bound). */
        CHECK(days[d].tmax >= -90 && days[d].tmax <= 60);
        CHECK(days[d].tmin >= -90 && days[d].tmin <= 60);

        for (int b = 0; b < days[d].nblocks; b++) {
            const struct forecast_block *blk = &days[d].blocks[b];
            CHECK(blk->pop >= 0 && blk->pop <= 1);
            CHECK(blk->precip >= 0);

            /* Recompute this block's precipitation from the raw entry with
             * the same timestamp: rain.3h + snow.3h, in that order. */
            struct tm tmt = blk->tmt; /* mktime normalizes in place; work on a copy */
            time_t ts = mktime(&tmt); /* TZ=UTC: tmt is the UTC breakdown */
            double expected = 0;
            int found = 0;
            for (size_t e = 0; e < list->nitems; e++) {
                const struct json_value *el = list->items[e];
                double dt = 0;
                if (json_obj_num(el, "dt", &dt) != 0)
                    continue;
                if ((time_t)dt != ts)
                    continue;
                found = 1;
                const struct json_value *rain = json_obj_get(el, "rain");
                if (rain && rain->type == JSON_OBJECT) {
                    double r = 0;
                    if (json_obj_num(rain, "3h", &r) == 0)
                        expected += r;
                }
                const struct json_value *snow = json_obj_get(el, "snow");
                if (snow && snow->type == JSON_OBJECT) {
                    double s = 0;
                    if (json_obj_num(snow, "3h", &s) == 0)
                        expected += s;
                }
                break;
            }
            CHECK(found);
            CHECK(blk->precip == expected);
        }
    }

    /* The nearest block's rain chance is the pop of the first entry with a
     * valid dt and temperature (the list is chronological). */
    if (nearest_pop_have) {
        for (size_t e = 0; e < list->nitems; e++) {
            const struct json_value *el = list->items[e];
            double dt = 0, temp = 0;
            if (json_obj_num(el, "dt", &dt) != 0)
                continue;
            if (json_obj_num(json_obj_get(el, "main"), "temp", &temp) != 0)
                continue;
            double pop = 0;
            json_obj_num(el, "pop", &pop);
            CHECK(nearest_pop == pop);
            break;
        }
    }

    json_free(root);
}

/* Regression: the forecast table must render for timezones whose UTC offset
 * is not a multiple of 3 hours. The API's blocks are aligned to UTC 3-hour
 * boundaries, so under e.g. Europe/Warsaw (UTC+1) the first block of a local
 * day lands at 01:00, not midnight. If day_complete required the first block
 * to be at midnight, every day would be rejected and the whole table dropped
 * (ndays == 0). Completeness must be decided by block count, which is
 * timezone-independent. */
static void test_forecast_fixture_nonutc(void)
{
    setenv("TZ", "Europe/Warsaw", 1);
    tzset();

    FILE *f = fopen("tests/fixtures/forecast.json", "r");
    CHECK(f != NULL);
    if (f) {
        char buf[65536]; /* the fixture is ~17 KiB */
        size_t len = fread(buf, 1, sizeof buf - 1, f);
        fclose(f);
        buf[len] = '\0';
        CHECK(len > 0);

        struct json_value *root = NULL;
        CHECK(json_parse(buf, len, &root) == 0);
        if (root) {
            struct day_forecast days[FORECAST_MAX_DAYS];
            nearest_pop = -1.0;
            nearest_pop_have = 0;
            int ndays = parse_forecast_list(root, days, &nearest_pop, &nearest_pop_have);
            CHECK(ndays >= 1); /* was 0 before the fix: the table vanished */
            for (int d = 0; d < ndays; d++)
                CHECK(days[d].nblocks == FORECAST_BLOCKS_PER_DAY);
            json_free(root);
        }
    }

    setenv("TZ", "UTC", 1);
    tzset();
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
            blk->precip = (d == 2 && b == 4) ? 0.5 : 0.0;
            snprintf(blk->icon, sizeof blk->icon, "%s", "01d");
            blk->tmt = days[d].tmt;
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

/* With forecast-fields selected, each cell must carry the chosen per-block
 * metrics after the precipitation, in the listed order and format. */
static void test_forecast_table_fields(void)
{
    struct day_forecast days[1];
    memset(days, 0, sizeof *days);
    struct tm t;
    memset(&t, 0, sizeof t);
    t.tm_year = 2026 - 1900;
    t.tm_mon = 11; /* December */
    t.tm_mday = 1;
    t.tm_hour = 1;
    time_t ts = mktime(&t);
    localtime_r(&ts, &days[0].tmt);
    days[0].nblocks = 1;
    days[0].ok_tmax = days[0].ok_tmin = 0; /* no H/L row */
    struct forecast_block *blk = &days[0].blocks[0];
    blk->temp = 3.0;
    blk->pop = 0.5;
    blk->wind = 7.4;
    blk->gust = 13.8;
    blk->feels_like = -3.0;
    blk->humidity = 97.0;
    snprintf(blk->icon, sizeof blk->icon, "%s", "01d");
    blk->tmt = days[0].tmt;
    blk->tmt.tm_hour = 1;

    struct config cfg = {0};
    strcpy(cfg.forecast_date_format, "%a %d/%m");
    CHECK(parse_forecast_fields("wind,gust,feels-like,humidity",
                                cfg.forecast_fields, &cfg.forecast_nfields,
                                NULL, 0) == 0);

    struct weather w = {0};
    w.unit = "°C";

    char tip[4096];
    append_forecast_table(tip, sizeof tip, 0, days, 1, 1, &cfg, &w);
    tip[sizeof tip - 1] = '\0';

    /* Each metric's formatted value must appear, in the listed order. */
    const char *p_wind = strstr(tip, "7.4");
    const char *p_gust = strstr(tip, "13.8");
    const char *p_feels = strstr(tip, "-3°C");
    const char *p_hum = strstr(tip, "97%");
    CHECK(p_wind != NULL && p_gust != NULL && p_feels != NULL && p_hum != NULL);
    if (p_wind && p_gust && p_feels && p_hum)
        CHECK(p_wind < p_gust && p_gust < p_feels && p_feels < p_hum);

    /* With no fields selected the cell must not carry the metrics. */
    struct config cfg0 = {0};
    strcpy(cfg0.forecast_date_format, "%a %d/%m");
    char tip0[4096];
    append_forecast_table(tip0, sizeof tip0, 0, days, 1, 1, &cfg0, &w);
    tip0[sizeof tip0 - 1] = '\0';
    CHECK(strstr(tip0, "7.4") == NULL);
    CHECK(strstr(tip0, "97%") == NULL);
}

/* Count the <b>...</b> spans in s; for each needle, set found[i] when the
 * needle appears inside any span. Returns the number of spans. */
static int count_bold_spans(const char *s, const char *const *needles,
                            int *found, int nneedles)
{
    int nbold = 0;
    const char *p = s;
    while ((p = strstr(p, "<b>")) != NULL) {
        const char *end = strstr(p + 3, "</b>");
        if (!end)
            break;
        nbold++;
        size_t len = (size_t)(end - (p + 3));
        char buf[80];
        if (len < sizeof buf) {
            memcpy(buf, p + 3, len);
            buf[len] = '\0';
            for (int i = 0; i < nneedles; i++)
                if (strstr(buf, needles[i]))
                    found[i] = 1;
        }
        p = end + 4;
    }
    return nbold;
}

/* With forecast-step=6 the table renders every other 3-hour block. */
static void test_forecast_table_step(void)
{
    struct day_forecast days[1];
    memset(days, 0, sizeof *days);
    struct tm t;
    memset(&t, 0, sizeof t);
    t.tm_year = 2026 - 1900;
    t.tm_mon = 11; /* December */
    t.tm_mday = 1;
    t.tm_hour = 1;
    time_t ts = mktime(&t);
    localtime_r(&ts, &days[0].tmt);
    days[0].nblocks = 8;
    days[0].ok_tmax = days[0].ok_tmin = 0; /* no H/L row */
    for (int b = 0; b < 8; b++) {
        struct forecast_block *blk = &days[0].blocks[b];
        blk->temp = 10.0 + b;
        snprintf(blk->icon, sizeof blk->icon, "%s", "01d");
        blk->tmt = days[0].tmt;
        blk->tmt.tm_hour = 1 + 3 * b;
    }

    struct config cfg = {0};
    strcpy(cfg.forecast_date_format, "%a %d/%m");
    cfg.forecast_step = 6;

    struct weather w = {0};
    w.unit = "°C";

    char tip[4096];
    append_forecast_table(tip, sizeof tip, 0, days, 1, 1, &cfg, &w);
    tip[sizeof tip - 1] = '\0';

    /* Strip HTML tags so the line structure matches the rendered grid. */
    char plain[4096];
    size_t o = 0;
    for (const char *p = tip; *p; p++) {
        if (*p == '<') {
            while (*p && *p != '>')
                p++;
            continue;
        }
        plain[o++] = *p;
    }
    plain[o] = '\0';

    /* Header + 4 rows (01, 07, 13, 19); the skipped blocks are absent. */
    const char *labels[4] = {"01", "07", "13", "19"};
    const char *temps[4] = {"10°C", "12°C", "14°C", "16°C"};
    int nlines = 0;
    char *line = strtok(plain, "\n");
    while (line != NULL) {
        nlines++;
        if (nlines >= 2 && nlines <= 5) {
            const char *label = labels[nlines - 2];
            size_t ll = strlen(label);
            CHECK(strncmp(line, label, ll) == 0 && line[ll] == ' ');
            CHECK(strstr(line, temps[nlines - 2]) != NULL);
        }
        line = strtok(NULL, "\n");
    }
    CHECK(nlines == 5); /* header + 4 rows, no H/L row */
    CHECK(strstr(plain, "11°C") == NULL); /* skipped blocks are not rendered */
    CHECK(strstr(plain, "13°C") == NULL);
    CHECK(strstr(plain, "15°C") == NULL);
    CHECK(strstr(plain, "17°C") == NULL);
}

/* The nearest upcoming block is bolded so the current slot stands out; past
 * blocks are not. With a 6-hour step the nearest rendered block is
 * highlighted instead. */
static void test_forecast_table_highlight(void)
{
    struct day_forecast days[2];
    memset(days, 0, sizeof *days);
    time_t now = time(NULL);
    for (int d = 0; d < 2; d++) {
        days[d].nblocks = 8;
        days[d].ok_tmax = days[d].ok_tmin = 0; /* no H/L row */
        for (int b = 0; b < 8; b++) {
            struct forecast_block *blk = &days[d].blocks[b];
            blk->temp = 20.0 + d * 10 + b;
            snprintf(blk->icon, sizeof blk->icon, "%s", "01d");
            /* Day 0: block 0 is 2h in the past, block 1 is 1h ahead and the
             * rest further out; day 1 is a full day ahead. */
            time_t bt = now + (time_t)(d * 24 + b * 3 - 2) * 3600;
            struct tm bt_tm;
            localtime_r(&bt, &bt_tm);
            blk->tmt = bt_tm;
        }
    }

    struct weather w = {0};
    w.unit = "°C";
    const char *needles[3] = {"20°C", "21°C", "22°C"};

    /* 3-hour step: the nearest upcoming block is day 0 block 1 (1h ahead). */
    struct config cfg = {0};
    strcpy(cfg.forecast_date_format, "%a %d/%m");
    char tip[4096];
    append_forecast_table(tip, sizeof tip, 0, days, 2, 1, &cfg, &w);
    tip[sizeof tip - 1] = '\0';

    int found[3] = {0};
    int nbold = count_bold_spans(tip, needles, found, 3);
    CHECK(nbold == 3); /* two day headers + the highlighted cell */
    CHECK(found[1]);   /* nearest upcoming block is bolded */
    CHECK(!found[0]);  /* past blocks are not */
    CHECK(!found[2]);  /* further-out blocks are not */

    /* 6-hour step: block 1 is skipped, so block 2 (4h ahead) is nearest. */
    struct config cfg6 = {0};
    strcpy(cfg6.forecast_date_format, "%a %d/%m");
    cfg6.forecast_step = 6;
    char tip6[4096];
    append_forecast_table(tip6, sizeof tip6, 0, days, 2, 1, &cfg6, &w);
    tip6[sizeof tip6 - 1] = '\0';

    found[0] = found[1] = found[2] = 0;
    nbold = count_bold_spans(tip6, needles, found, 3);
    CHECK(nbold == 3);
    CHECK(found[2]);   /* nearest rendered block is bolded */
    CHECK(!found[1]);  /* skipped blocks are not */
    CHECK(!found[0]);
}

static void test_tooltip_precipitation(void)
{
    /* Two days of forecast, passed directly to build_tooltip. */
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
        days[0].blocks[b].precip = 0.5; /* 4.0 mm total today */
        snprintf(days[0].blocks[b].icon, sizeof days[0].blocks[b].icon, "%s", "01");
    }
    snprintf(days[0].date, sizeof days[0].date, "%s", today);
    days[1].nblocks = 8;
    for (int b = 0; b < 8; b++) {
        days[1].blocks[b].precip = 0.2;
        snprintf(days[1].blocks[b].icon, sizeof days[1].blocks[b].icon, "%s", "01");
    }
    snprintf(days[1].date, sizeof days[1].date, "%s", tomorrow);

    struct config cfg = {0};
    strcpy(cfg.api_key, "abc123");
    cfg.tooltip_nfields = TOOLTIP_NFIELDS;
    for (int i = 0; i < TOOLTIP_NFIELDS; i++)
        cfg.tooltip_order[i] = i;

    struct weather w = {0};
    w.unit = "°C";
    snprintf(w.desc, sizeof w.desc, "%s", "clear sky");

    char tip[4096];
    build_tooltip(&cfg, 1, &w, days, 2, tip, sizeof tip);
    CHECK(strstr(tip, "Precipitation: <b>4 mm</b>") != NULL);

    /* The current-weather precipitation field (last hour) renders when set. */
    w.ok_precip_now = 1;
    w.precip_now = 0.34;
    build_tooltip(&cfg, 1, &w, days, 2, tip, sizeof tip);
    CHECK(strstr(tip, "Precipitation (1h): <b>0.3 mm</b>") != NULL);

    /* A reported zero is hidden like a missing value. */
    w.precip_now = 0;
    build_tooltip(&cfg, 1, &w, days, 2, tip, sizeof tip);
    CHECK(strstr(tip, "Precipitation (1h)") == NULL);
    w.ok_precip_now = 0;
    w.precip_now = 0;

    /* A custom last-updated-format is used in the tooltip. */
    strcpy(cfg.last_updated_format, "%d.%m.%Y %H:%M");
    build_tooltip(&cfg, 1, &w, days, 2, tip, sizeof tip);
    char expected[32];
    (void)strftime(expected, sizeof expected, "%d.%m.%Y %H:%M", &now_tm);
    char *p = strstr(tip, "Last updated: ");
    CHECK(p != NULL);
    CHECK(p != NULL && strncmp(p + strlen("Last updated: "), expected, strlen(expected)) == 0);

    /* A last-updated-format whose result does not fit omits the line
     * instead of rendering uninitialized buffer contents. */
    strcpy(cfg.last_updated_format, "%Y%m%d%H%M%S %Y%m%d%H%M%S %Y");
    build_tooltip(&cfg, 1, &w, days, 2, tip, sizeof tip);
    CHECK(strstr(tip, "Last updated:") == NULL);

    /* No precipitation today -> line hidden. */
    for (int b = 0; b < 8; b++)
        days[0].blocks[b].precip = 0;
    build_tooltip(&cfg, 1, &w, days, 2, tip, sizeof tip);
    CHECK(strstr(tip, "Precipitation:") == NULL);

    /* Unlisted fields are hidden even when data is present. */
    for (int b = 0; b < 8; b++)
        days[0].blocks[b].precip = 0.5;
    cfg.tooltip_nfields = 1;
    cfg.tooltip_order[0] = TOOLTIP_WIND;
    build_tooltip(&cfg, 1, &w, days, 2, tip, sizeof tip);
    CHECK(strstr(tip, "Precipitation:") == NULL);
}

static void test_tooltip_alignment(void)
{
    struct config cfg = {0};
    cfg.no_forecast = 1;
    cfg.have_lang = 1;
    strcpy(cfg.lang, "en");
    cfg.tooltip_nfields = TOOLTIP_NFIELDS;
    for (int i = 0; i < TOOLTIP_NFIELDS; i++)
        cfg.tooltip_order[i] = i;

    struct weather w = {0};
    w.unit = "°C";
    snprintf(w.desc, sizeof w.desc, "%s", "clear sky");
    w.ok_wind = 1;
    w.wind = 5.0;
    snprintf(w.wb, sizeof w.wb, "%s", "5 m/s");
    w.ok_hum = 1;
    w.humidity = 80;
    snprintf(w.hbuf, sizeof w.hbuf, "%s", "80");
    w.ok_feel = 1;
    w.f = 3;
    snprintf(w.feelbuf, sizeof w.feelbuf, "%s", "3°C");
    w.sunrise = 1700000000;

    char tip[4096];
    build_tooltip(&cfg, 1, &w, NULL, 0, tip, sizeof tip);
    /* The widest rendered label is "Feels like:" (11 chars); shorter
     * labels are right-aligned to that column, values are bold, and the
     * block is monospace, separated from the header by a blank line. */
    CHECK(strstr(tip, "      Wind: <b>5 m/s</b>") != NULL);
    CHECK(strstr(tip, "Feels like: <b>3°C</b>") != NULL);
    CHECK(strstr(tip, "  Humidity: <b>80%</b>") != NULL);
    CHECK(strstr(tip, "   Sunrise: <b>") != NULL);

    /* The field is hidden when the value is unavailable. */
    w.ok_feel = 0;
    build_tooltip(&cfg, 1, &w, NULL, 0, tip, sizeof tip);
    CHECK(strstr(tip, "Feels like:") == NULL);
    CHECK(strstr(tip, "</b>\n\n<span font_family='monospace'>") != NULL);

    /* With no field rendered there is no block and no separator: the
     * footer follows the header directly. */
    cfg.tooltip_nfields = 0;
    build_tooltip(&cfg, 1, &w, NULL, 0, tip, sizeof tip);
    CHECK(strstr(tip, "<span") == NULL);
    CHECK(strstr(tip, "</b>\nLast updated:") != NULL);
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
    fputs("api_key=abc123\nunits=farenheit\ninterval=inf\nforecast-days=7\nforecast-step=4\ntimeout=abc\n"
          "location=manual\nlat=40.7128\nlon=-74.0060\n", f);
    fclose(f);

    /* Capture stderr via dup2 to a temp file. */
    const char *errpath = "/tmp/owmbar-test-stderr";
    int errfd = open(errpath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (errfd < 0) {
        fprintf(stderr, "FAIL: cannot create %s\n", errpath);
        return;
    }
    int saved_err = dup(2);
    if (saved_err < 0) {
        close(errfd);
        return;
    }
    if (dup2(errfd, 2) < 0) {
        close(saved_err);
        close(errfd);
        return;
    }

    struct config cfg = {0};
    CHECK(load_config(path, &cfg) == 0);
    CHECK(cfg.fahrenheit == 0); /* units=farenheit not applied */
    CHECK(cfg.interval == 3600.0); /* interval=inf not applied */
    CHECK(cfg.forecast_days == 3 && cfg.no_forecast == 0); /* forecast-days=7 not applied, default kept */
    CHECK(cfg.forecast_step == 3); /* forecast-step=4 not applied, default kept */
    CHECK(cfg.timeout_s == 15); /* timeout=abc not applied, default kept */

    struct config cfg2 = {0};
    CHECK(load_config(path, &cfg2) == 0);

    close(errfd);
    dup2(saved_err, 2); /* restore stderr */
    close(saved_err);

    /* Each bad value warned exactly once across the two loads. */
    FILE *ef = fopen(errpath, "r");
    if (ef) {
        char line[256];
        int n_units = 0, n_interval = 0, n_days = 0, n_step = 0, n_timeout = 0;
        while (fgets(line, sizeof line, ef)) {
            if (strstr(line, "units=farenheit"))
                n_units++;
            else if (strstr(line, "interval=inf"))
                n_interval++;
            else if (strstr(line, "forecast-days=7"))
                n_days++;
            else if (strstr(line, "forecast-step=4"))
                n_step++;
            else if (strstr(line, "timeout=abc"))
                n_timeout++;
        }
        fclose(ef);
        CHECK(n_units == 1);
        CHECK(n_interval == 1);
        CHECK(n_days == 1);
        CHECK(n_step == 1);
        CHECK(n_timeout == 1);
    }
    remove(errpath);
    remove(path);
}

static void test_interval_validation(void)
{
    /* Malformed interval values are rejected; the default is kept. (Run after
     * test_bad_values: each bad value occupies a slot in the warn-once table. */
    const char *path = "/tmp/owmbar-test-config-interval";
    FILE *f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "FAIL: cannot create %s\n", path);
        return;
    }
    fputs("api_key=abc123\ninterval=12.5abc\n", f);
    fclose(f);

    struct config cfg = {0};
    CHECK(load_config(path, &cfg) == 0);
    CHECK(cfg.interval == 3600.0);

    /* Valid values are still accepted, including decimals. */
    f = fopen(path, "w");
    if (f) {
        fputs("api_key=abc123\ninterval=12.5\n", f);
        fclose(f);
        struct config cfg2 = {0};
        CHECK(load_config(path, &cfg2) == 0);
        CHECK(cfg2.interval == 12.5);
    }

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
    int saved_err = dup(2);
    if (saved_err < 0) {
        close(errfd);
        return;
    }
    if (dup2(errfd, 2) < 0) {
        close(saved_err);
        close(errfd);
        return;
    }

    struct config cfg = {0};
    CHECK(load_config(path, &cfg) == 0);
    struct config cfg2 = {0};
    CHECK(load_config(path, &cfg2) == 0);

    close(errfd);
    dup2(saved_err, 2); /* restore stderr */
    close(saved_err);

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

static void test_tooltip_aqi(void)
{
    struct config cfg = {0};
    cfg.no_forecast = 1;
    cfg.have_lang = 1;
    strcpy(cfg.lang, "en");
    cfg.tooltip_nfields = TOOLTIP_NFIELDS;
    for (int i = 0; i < TOOLTIP_NFIELDS; i++)
        cfg.tooltip_order[i] = i;

    struct weather w = {0};
    w.unit = "°C";
    snprintf(w.desc, sizeof w.desc, "%s", "clear sky");
    w.ok_aqi = 1;
    w.aqi = 2;
    w.ok_pm25 = 1;
    w.pm25 = 12.34;

    char tip[1024];
    build_tooltip(&cfg, 1, &w, NULL, 0, tip, sizeof tip);
    CHECK(strstr(tip, "Air quality: <b>12.3 µg/m³ (Fair)</b>") != NULL);

    /* Without a PM2.5 concentration only the level name is shown. */
    w.ok_pm25 = 0;
    build_tooltip(&cfg, 1, &w, NULL, 0, tip, sizeof tip);
    CHECK(strstr(tip, "Air quality: <b>Fair</b>") != NULL);

    /* Unavailable AQI hides the line like other missing fields. */
    w.ok_aqi = 0;
    build_tooltip(&cfg, 1, &w, NULL, 0, tip, sizeof tip);
    CHECK(strstr(tip, "Air quality:") == NULL);
}

static void test_iso_country_name(void)
{
    CHECK(strcmp(iso_country_name("PL"), "Poland") == 0);
    CHECK(strcmp(iso_country_name("US"), "United States") == 0);
    CHECK(strcmp(iso_country_name("TW"), "Taiwan") == 0);
    /* Unknown code falls back to the raw code. */
    CHECK(strcmp(iso_country_name("XX"), "XX") == 0);
    /* Empty or NULL input is returned unchanged. */
    CHECK(strcmp(iso_country_name(""), "") == 0);
    CHECK(iso_country_name(NULL) == NULL);
}

static void test_tooltip_markup_escape(void)
{
    struct config cfg = {0};
    cfg.no_forecast = 1;
    cfg.have_lang = 1;
    strcpy(cfg.lang, "en");
    cfg.tooltip_nfields = 0;

    struct weather w = {0};
    w.unit = "°C";
    snprintf(w.desc, sizeof w.desc, "%s", "rain & shine <b>");
    snprintf(w.name, sizeof w.name, "%s", "Tom & Jerry's");
    snprintf(w.country, sizeof w.country, "%s", "A&B");

    char tip[1024];
    build_tooltip(&cfg, 1, &w, NULL, 0, tip, sizeof tip);
    CHECK(strstr(tip, "rain &amp; shine &lt;b&gt;") != NULL);
    CHECK(strstr(tip, " in Tom &amp; Jerry's, A&amp;B") != NULL);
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
    CHECK(strcmp(tooltip_label("en", TOOLTIP_PRECIP_NOW), "Precipitation (1h):") == 0);
    CHECK(strcmp(tooltip_label("de", TOOLTIP_PRECIP_NOW), "Niederschlag (1h):") == 0);
    CHECK(strcmp(tooltip_label("en", TOOLTIP_FEELS_LIKE), "Feels like:") == 0);
    CHECK(strcmp(tooltip_label("de", TOOLTIP_FEELS_LIKE), "Gefühlt:") == 0);
    CHECK(strcmp(tooltip_label("pl", TOOLTIP_FEELS_LIKE), "Odczuwalna:") == 0);
    CHECK(strcmp(tooltip_label("pl", TOOLTIP_PRECIP_NOW), "Opad (1h):") == 0);
    /* Out-of-range fields return an empty string. */
    CHECK(strcmp(tooltip_label("en", TOOLTIP_NFIELDS), "") == 0);
    CHECK(strcmp(tooltip_label("en", -1), "") == 0);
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

static void test_fmt_wind(void)
{
    struct weather w = {0};
    w.wind_unit = "m/s";
    char buf[48];

    /* No wind -> empty. */
    w.ok_wind = 0;
    w.wind = 0;
    fmt_wind(&w, buf, sizeof buf, "en");
    CHECK(buf[0] == 0);

    /* Wind without direction or gusts. */
    w.ok_wind = 1;
    w.wind = 3.2;
    w.ok_deg = 0;
    w.ok_gust = 0;
    fmt_wind(&w, buf, sizeof buf, "en");
    CHECK(strcmp(buf, "3.2 m/s") == 0);

    /* Wind with direction (315 deg = NW). */
    w.ok_deg = 1;
    w.deg = 315.0;
    fmt_wind(&w, buf, sizeof buf, "en");
    CHECK(strcmp(buf, "3.2 m/s from NW") == 0);

    /* Gusts appended, in the same unit as the speed. */
    w.ok_gust = 1;
    w.gust = 5.0;
    fmt_wind(&w, buf, sizeof buf, "en");
    CHECK(strcmp(buf, "3.2 m/s from NW, gusts 5.0 m/s") == 0);

    /* Gusts without direction. */
    w.ok_deg = 0;
    fmt_wind(&w, buf, sizeof buf, "en");
    CHECK(strcmp(buf, "3.2 m/s, gusts 5.0 m/s") == 0);

    /* Zero gusts are not shown. */
    w.gust = 0;
    fmt_wind(&w, buf, sizeof buf, "en");
    CHECK(strcmp(buf, "3.2 m/s") == 0);

    /* Negative direction wraps into [0, 360): -90 -> 270 = W. */
    w.ok_deg = 1;
    w.deg = -90.0;
    w.ok_gust = 0;
    fmt_wind(&w, buf, sizeof buf, "en");
    CHECK(strcmp(buf, "3.2 m/s from W") == 0);

    /* Buffer that fits the base but not the gust suffix: gusts dropped, no
     * overflow. "3.2 m/s from NW" is 15 chars + NUL = 16, exactly small. */
    char small[16];
    w.ok_deg = 1;
    w.deg = 315.0;
    w.ok_gust = 1;
    w.gust = 5.0;
    fmt_wind(&w, small, sizeof small, "en");
    CHECK(strcmp(small, "3.2 m/s from NW") == 0);

    /* Buffer too small for the base: truncated, gust suffix skipped. */
    char tiny[8];
    fmt_wind(&w, tiny, sizeof tiny, "en");
    CHECK(strcmp(tiny, "3.2 m/s") == 0);

    /* Localized connectives and compass words; unknown languages fall back
     * to English. 45 deg = NE (German NO, French NE). */
    w.ok_deg = 1;
    w.deg = 45.0;
    w.ok_gust = 1;
    w.gust = 5.0;
    fmt_wind(&w, buf, sizeof buf, "de");
    CHECK(strcmp(buf, "3.2 m/s aus NO, Böen 5.0 m/s") == 0);
    fmt_wind(&w, buf, sizeof buf, "pl");
    CHECK(strcmp(buf, "3.2 m/s z NE, porywy 5.0 m/s") == 0);
    fmt_wind(&w, buf, sizeof buf, "fr");
    CHECK(strcmp(buf, "3.2 m/s de NE, rafales 5.0 m/s") == 0);
    fmt_wind(&w, buf, sizeof buf, "xx");
    CHECK(strcmp(buf, "3.2 m/s from NE, gusts 5.0 m/s") == 0);
}

static void test_parse_precip_now(void)
{
    struct weather w = {0};
    struct json_value *v = NULL;

    /* Rain only. */
    CHECK(json_parse("{\"rain\":{\"1h\":0.25}}", 20, &v) == 0);
    parse_precip_now(v, &w);
    CHECK(w.ok_precip_now == 1 && w.precip_now == 0.25);
    json_free(v);
    v = NULL;

    /* Snow only. */
    CHECK(json_parse("{\"snow\":{\"1h\":0.125}}", 21, &v) == 0);
    parse_precip_now(v, &w);
    CHECK(w.ok_precip_now == 1 && w.precip_now == 0.125);
    json_free(v);
    v = NULL;

    /* Both: summed (0.25 + 0.125 = 0.375, exact in binary). */
    CHECK(json_parse("{\"rain\":{\"1h\":0.25},\"snow\":{\"1h\":0.125}}", 40, &v) == 0);
    parse_precip_now(v, &w);
    CHECK(w.ok_precip_now == 1 && w.precip_now == 0.375);
    json_free(v);
    v = NULL;

    /* Dry: no rain/snow objects at all. */
    CHECK(json_parse("{}", 2, &v) == 0);
    parse_precip_now(v, &w);
    CHECK(w.ok_precip_now == 0 && w.precip_now == 0);
    json_free(v);
    v = NULL;

    /* A rain object without a 1h key (e.g. only 3h) does not count. */
    CHECK(json_parse("{\"rain\":{\"3h\":1.5}}", 19, &v) == 0);
    parse_precip_now(v, &w);
    CHECK(w.ok_precip_now == 0 && w.precip_now == 0);
    json_free(v);
    v = NULL;

    /* A non-object rain value is ignored. */
    CHECK(json_parse("{\"rain\":5}", 10, &v) == 0);
    parse_precip_now(v, &w);
    CHECK(w.ok_precip_now == 0 && w.precip_now == 0);
    json_free(v);
    v = NULL;

    /* A reported zero still marks the field present; renderers hide it. */
    CHECK(json_parse("{\"rain\":{\"1h\":0}}", 17, &v) == 0);
    parse_precip_now(v, &w);
    CHECK(w.ok_precip_now == 1 && w.precip_now == 0);
    json_free(v);
}

static void test_render_text(void)
{
    setenv("TZ", "UTC", 1);
    tzset();

    struct config cfg = {0};
    struct weather w = {0};
    w.unit = "°C";
    w.wind_unit = "m/s";
    snprintf(w.icon, sizeof w.icon, "%s", "01");
    snprintf(w.desc, sizeof w.desc, "%s", "clear sky");
    w.t = 18;
    w.f = 16;
    snprintf(w.feelbuf, sizeof w.feelbuf, "%s", "16°C");
    w.ok_hum = 1;
    w.humidity = 64;
    w.ok_wind = 1;
    w.wind = 3.2;
    snprintf(w.windbuf, sizeof w.windbuf, "%s", "3.2 m/s");
    snprintf(w.wb, sizeof w.wb, "%s", "3.2 m/s from NW");
    w.ok_pres = 1;
    w.pressure = 1013;
    snprintf(w.name, sizeof w.name, "%s", "Berlin");
    w.sunrise = 37235;
    w.sunset = 37235 + 3600;
    w.ok_vis = 1;
    w.visibility = 9500;
    snprintf(w.vbuf, sizeof w.vbuf, "%s", "9.5");
    w.ok_clouds = 1;
    w.clouds = 75;
    snprintf(w.cbuf, sizeof w.cbuf, "%s", "75");
    w.ok_tmax = 1;
    w.ok_tmin = 1;
    snprintf(w.tlbuf, sizeof w.tlbuf, "%s", "18°C / 14°C");

    char text[128];
    char expected[32];

    /* No custom format: "t". */
    cfg.format[0] = 0;
    render_text(&cfg, 1, &w, text, sizeof text);
    snprintf(expected, sizeof expected, "%d%s", w.t, w.unit);
    CHECK(strcmp(text, expected) == 0);

    /* Placeholders. */
    strcpy(cfg.format, "%c");
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(strcmp(text, owm_lookup(w.icon)->icon) == 0);

    strcpy(cfg.format, "%C");
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(strcmp(text, w.desc) == 0);

    strcpy(cfg.format, "%t");
    render_text(&cfg, 1, &w, text, sizeof text);
    snprintf(expected, sizeof expected, "%d%s", w.t, w.unit);
    CHECK(strcmp(text, expected) == 0);

    strcpy(cfg.format, "%f");
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(strcmp(text, w.feelbuf) == 0);

    strcpy(cfg.format, "%h");
    render_text(&cfg, 1, &w, text, sizeof text);
    snprintf(expected, sizeof expected, "%d%%", (int)w.humidity);
    CHECK(strcmp(text, expected) == 0);

    strcpy(cfg.format, "%w");
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(strcmp(text, w.wb) == 0);

    strcpy(cfg.format, "%P");
    render_text(&cfg, 1, &w, text, sizeof text);
    snprintf(expected, sizeof expected, "%d hPa", (int)w.pressure);
    CHECK(strcmp(text, expected) == 0);

    strcpy(cfg.format, "%l");
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(strcmp(text, w.name) == 0);

    strcpy(cfg.format, "%S");
    render_text(&cfg, 1, &w, text, sizeof text);
    char sunbuf[16] = "";
    fmt_unix((time_t)w.sunrise, 1, sunbuf, sizeof sunbuf);
    CHECK(strcmp(text, sunbuf) == 0);

    strcpy(cfg.format, "%v");
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(strcmp(text, "9.5 km") == 0);

    strcpy(cfg.format, "%k");
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(strcmp(text, "75%") == 0);

    strcpy(cfg.format, "%m");
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(strcmp(text, "18°C / 14°C") == 0);

    strcpy(cfg.format, "%a");
    w.ok_aqi = 1;
    w.aqi = 2;
    w.ok_pm25 = 1;
    w.pm25 = 12.34;
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(strcmp(text, "12.3 µg/m³ (Fair)") == 0);

    strcpy(cfg.format, "%A");
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(strcmp(text, "Fair") == 0);

    /* Without AQI data both placeholders render empty. */
    w.ok_aqi = 0;
    strcpy(cfg.format, "%a%A");
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(strcmp(text, "") == 0);
    w.ok_aqi = 1;

    strcpy(cfg.format, "%d");
    nearest_dew_have = 1;
    nearest_dew = -2.6;
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(strcmp(text, "-3°C") == 0);
    nearest_dew_have = 0;

    strcpy(cfg.format, "%u");
    render_text(&cfg, 1, &w, text, sizeof text);
    {
        struct tm now_tm = {0};
        time_t now_ts = time(NULL);
        char upddate[16], tbuf[16];
        localtime_r(&now_ts, &now_tm);
        strftime(upddate, sizeof upddate, "%d/%m", &now_tm);
        fmt_time(&now_tm, 1, tbuf, sizeof tbuf);
        snprintf(expected, sizeof expected, "%s %s", upddate, tbuf);
        if (strcmp(text, expected) != 0) {
            /* The minute may have rolled over between rendering and this check. */
            now_tm.tm_min++;
            if (now_tm.tm_min == 60) {
                now_tm.tm_min = 0;
                now_tm.tm_hour++;
            }
            fmt_time(&now_tm, 1, tbuf, sizeof tbuf);
            snprintf(expected, sizeof expected, "%s %s", upddate, tbuf);
        }
        CHECK(strcmp(text, expected) == 0);
    }

    /* A last-updated-format whose result does not fit renders nothing
     * instead of uninitialized buffer contents. */
    strcpy(cfg.last_updated_format, "%Y%m%d%H%M%S %Y%m%d%H%M%S %Y");
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(strcmp(text, "") == 0);
    cfg.last_updated_format[0] = 0;

    /* %p: today's total precipitation from the forecast cache. */
    struct day_forecast pdays[1];
    memset(pdays, 0, sizeof pdays);
    struct tm ptm = {0};
    time_t pnow_ts = time(NULL);
    char ptoday[11];
    localtime_r(&pnow_ts, &ptm);
    strftime(ptoday, sizeof ptoday, "%Y-%m-%d", &ptm);
    pdays[0].nblocks = 8;
    for (int b = 0; b < 8; b++)
        pdays[0].blocks[b].precip = 0.5; /* 4.0 mm total today */
    snprintf(pdays[0].date, sizeof pdays[0].date, "%s", ptoday);
    memcpy(cached_days, pdays, sizeof pdays);
    cached_ndays = 1;

    strcpy(cfg.format, "%p");
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(strcmp(text, "4 mm") == 0);

    /* No precipitation today -> empty. */
    for (int b = 0; b < 8; b++)
        pdays[0].blocks[b].precip = 0;
    memcpy(cached_days, pdays, sizeof pdays);
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(text[0] == 0);

    /* Reset the cache so other tests see a clean state. */
    cached_ndays = 0;
    cached_at = 0;
    cached_fahrenheit = -1;

    /* %r: rain chance for the next 3 hours, from the nearest forecast block. */
    nearest_pop = 0.4;
    nearest_pop_have = 1;
    strcpy(cfg.format, "%r");
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(strcmp(text, "40%") == 0);

    /* No forecast data -> N/A. */
    nearest_pop_have = 0;
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(strcmp(text, "N/A") == 0);

    /* Zero rain chance -> 0% (shown, not empty). */
    nearest_pop = 0.0;
    nearest_pop_have = 1;
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(strcmp(text, "0%") == 0);

    /* Reset so other tests see a clean state. */
    nearest_pop = 0.0;
    nearest_pop_have = 0;

    /* %q: precipitation in the last hour (current weather). */
    w.ok_precip_now = 1;
    w.precip_now = 0.34;
    strcpy(cfg.format, "%q");
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(strcmp(text, "0.3 mm") == 0);

    /* No precipitation in the last hour -> empty. */
    w.ok_precip_now = 0;
    w.precip_now = 0;
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(text[0] == 0);

    /* A reported zero renders empty too. */
    w.ok_precip_now = 1;
    w.precip_now = 0;
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(text[0] == 0);

    /* Missing values are skipped. */
    struct weather w2 = w;
    w2.ok_hum = 0;
    strcpy(cfg.format, "%h");
    render_text(&cfg, 1, &w2, text, sizeof text);
    CHECK(text[0] == 0);

    w2.ok_vis = 0;
    strcpy(cfg.format, "%v");
    render_text(&cfg, 1, &w2, text, sizeof text);
    CHECK(text[0] == 0);

    w2.ok_clouds = 0;
    strcpy(cfg.format, "%k");
    render_text(&cfg, 1, &w2, text, sizeof text);
    CHECK(text[0] == 0);

    w2.ok_tmax = 0;
    strcpy(cfg.format, "%m");
    render_text(&cfg, 1, &w2, text, sizeof text);
    CHECK(text[0] == 0);

    /* Unknown placeholder and a trailing '%' are printed literally. */
    strcpy(cfg.format, "%z");
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(strcmp(text, "%z") == 0);

    strcpy(cfg.format, "100%");
    render_text(&cfg, 1, &w, text, sizeof text);
    CHECK(strcmp(text, "100%") == 0);

    /* Truncation: a long format into a tiny buffer is clamped to the last
     * writable position and NUL-terminated, never overrunning the buffer. */
    strcpy(cfg.format, "%c %C %t %f %h %w %P %l %S %s");
    render_text(&cfg, 1, &w, text, 10);
    CHECK(text[9] == 0);
    CHECK(strlen(text) < 10);
}

static void test_json_escape(void)
{
    const char *path = "/tmp/owmbar-test-stdout";
    int outfd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (outfd < 0) {
        fprintf(stderr, "FAIL: cannot create %s\n", path);
        return;
    }
    int saved_out = dup(1);
    if (saved_out < 0) {
        close(outfd);
        return;
    }
    if (dup2(outfd, 1) < 0) {
        close(saved_out);
        close(outfd);
        return;
    }
    char s01[4] = {'a', 0x01, 'b', 0};
    char s7f[4] = {'a', 0x7f, 'b', 0};
    print_json_escaped("hello");
    print_json_escaped("a\"b");
    print_json_escaped("a\\b");
    print_json_escaped("a\nb");
    print_json_escaped("a\tb");
    print_json_escaped("a\rb");
    print_json_escaped(s01);
    print_json_escaped(s7f);
    fflush(stdout);
    close(outfd);
    dup2(saved_out, 1); /* restore stdout */
    close(saved_out);

    char buf[512] = "";
    FILE *f = fopen(path, "r");
    if (f) {
        size_t n = fread(buf, 1, sizeof buf - 1, f);
        (void)n;
        buf[sizeof buf - 1] = 0;
        fclose(f);
    }
    remove(path);

    const char *expected =
        "hello"
        "a\\\"b"
        "a\\\\b"
        "a\\nb"
        "a\\tb"
        "a\\rb"
        "a\\u0001b"
        "a\x7f" "b";
    CHECK(strcmp(buf, expected) == 0);
}

static void test_build_query(void)
{
    char out[256];

    CHECK(build_query("/data/2.5/weather", "52.5", "13.4", "key", 0, "", out, sizeof out) == 0);
    CHECK(strcmp(out, "/data/2.5/weather?lat=52.5&lon=13.4&appid=key&units=metric") == 0);

    CHECK(build_query("/data/2.5/weather", "52.5", "13.4", "key", 1, "", out, sizeof out) == 0);
    CHECK(strcmp(out, "/data/2.5/weather?lat=52.5&lon=13.4&appid=key&units=imperial") == 0);

    CHECK(build_query("/data/2.5/weather", "52.5", "13.4", "key", 0, "de", out, sizeof out) == 0);
    CHECK(strcmp(out, "/data/2.5/weather?lat=52.5&lon=13.4&appid=key&units=metric&lang=de") == 0);

    /* Buffer too small -> -1. */
    char small[8];
    CHECK(build_query("/data/2.5/weather", "52.5", "13.4", "key", 0, "", small, sizeof small) == -1);
}

static void test_resolve_lang(void)
{
    struct config cfg = {0};
    char out[16];
    const char *old_lc = getenv("LC_ALL");
    const char *old_lang = getenv("LANG");

    /* have_lang: use the config value. */
    cfg.have_lang = 1;
    strcpy(cfg.lang, "pl");
    resolve_lang(&cfg, out, sizeof out);
    CHECK(strcmp(out, "pl") == 0);

    /* No have_lang: LC_ALL wins, truncated at '_' and lowercased. */
    cfg.have_lang = 0;
    setenv("LC_ALL", "de_DE.UTF-8", 1);
    unsetenv("LANG");
    resolve_lang(&cfg, out, sizeof out);
    CHECK(strcmp(out, "de") == 0);

    /* LANG fallback. */
    unsetenv("LC_ALL");
    setenv("LANG", "pl_PL", 1);
    resolve_lang(&cfg, out, sizeof out);
    CHECK(strcmp(out, "pl") == 0);

    /* Neither set: empty (English). */
    unsetenv("LC_ALL");
    unsetenv("LANG");
    resolve_lang(&cfg, out, sizeof out);
    CHECK(out[0] == 0);

    if (old_lc)
        setenv("LC_ALL", old_lc, 1);
    else
        unsetenv("LC_ALL");
    if (old_lang)
        setenv("LANG", old_lang, 1);
    else
        unsetenv("LANG");
}

static void test_str_helpers(void)
{
    /* utf8_charlen counts characters, not bytes. */
    CHECK(utf8_charlen("") == 0);
    CHECK(utf8_charlen("hello") == 5);
    CHECK(utf8_charlen("é") == 1); /* 2 bytes */
    CHECK(utf8_charlen("aé") == 2);
    char emoji[5] = {0xF0, 0x9F, 0x98, 0x80, 0}; /* U+1F600 */
    CHECK(utf8_charlen(emoji) == 1);

    /* append. */
    char buf[16];
    buf[0] = 0;
    int pos = append(buf, sizeof buf, 0, "ab");
    CHECK(pos == 2 && strcmp(buf, "ab") == 0);
    pos = append(buf, sizeof buf, 2, "cd");
    CHECK(pos == 4 && strcmp(buf, "abcd") == 0);
    /* Truncation to the remaining space. */
    char buf2[5];
    pos = append(buf2, sizeof buf2, 0, "hello");
    CHECK(pos == 4 && strcmp(buf2, "hell") == 0);
    /* pos >= size: no write, returns pos. */
    char buf3[3];
    buf3[0] = 0;
    pos = append(buf3, sizeof buf3, 3, "xy");
    CHECK(pos == 3 && buf3[0] == 0);

    /* pad_left: width is in characters, not bytes. */
    char p[16];
    pad_left(p, sizeof p, "ab", 5);
    CHECK(strcmp(p, "ab   ") == 0);
    pad_left(p, sizeof p, "é", 3); /* 1 char, 2 bytes -> "é  " */
    CHECK(strcmp(p, "é  ") == 0);

    /* hexval. */
    CHECK(hexval('0') == 0);
    CHECK(hexval('9') == 9);
    CHECK(hexval('a') == 10);
    CHECK(hexval('f') == 15);
    CHECK(hexval('A') == 10);
    CHECK(hexval('F') == 15);
    CHECK(hexval('g') == -1);
    CHECK(hexval('G') == -1);
    CHECK(hexval(' ') == -1);

    /* fmt_mm: one decimal if less than 1 mm, otherwise a whole number. */
    char mm[16];
    fmt_mm(0.5, mm, sizeof mm);
    CHECK(strcmp(mm, "0.5") == 0);
    fmt_mm(0.9, mm, sizeof mm);
    CHECK(strcmp(mm, "0.9") == 0);
    fmt_mm(1.0, mm, sizeof mm);
    CHECK(strcmp(mm, "1") == 0);
    fmt_mm(4.6, mm, sizeof mm);
    CHECK(strcmp(mm, "5") == 0);
}

static void test_fmt_time_hour(void)
{
    setenv("TZ", "UTC", 1);
    tzset();
    const char *old_lc = setlocale(LC_TIME, NULL);
    setlocale(LC_TIME, "C");

    struct tm tm = {0};
    char out[32];

    /* fmt_time 24h. */
    tm.tm_hour = 14;
    tm.tm_min = 5;
    fmt_time(&tm, 1, out, sizeof out);
    CHECK(strcmp(out, "14:05") == 0);

    /* fmt_time 12h: 14 -> 2 PM. */
    fmt_time(&tm, 0, out, sizeof out);
    CHECK(strcmp(out, "2:05 PM") == 0);

    /* fmt_time 12h: midnight -> 12 AM, noon -> 12 PM. */
    tm.tm_hour = 0;
    fmt_time(&tm, 0, out, sizeof out);
    CHECK(strcmp(out, "12:05 AM") == 0);
    tm.tm_hour = 12;
    fmt_time(&tm, 0, out, sizeof out);
    CHECK(strcmp(out, "12:05 PM") == 0);

    /* fmt_hour 24h. */
    tm.tm_hour = 1;
    fmt_hour(&tm, 1, out, sizeof out);
    CHECK(strcmp(out, "01") == 0);

    /* fmt_hour 12h: 13 -> 1 PM, midnight -> 12 AM. */
    tm.tm_hour = 13;
    fmt_hour(&tm, 0, out, sizeof out);
    CHECK(strcmp(out, "1 PM") == 0);
    tm.tm_hour = 0;
    fmt_hour(&tm, 0, out, sizeof out);
    CHECK(strcmp(out, "12 AM") == 0);

    setlocale(LC_TIME, old_lc);
}

static void test_owm_lookup(void)
{
    /* Known codes. */
    CHECK(strcmp(owm_lookup("01")->word, "sunny") == 0);
    CHECK(strcmp(owm_lookup("02")->word, "partly_cloudy") == 0);
    CHECK(strcmp(owm_lookup("09")->word, "raining") == 0);
    CHECK(strcmp(owm_lookup("11")->word, "storm") == 0);
    CHECK(strcmp(owm_lookup("13")->word, "snow") == 0);
    CHECK(strcmp(owm_lookup("45")->word, "mist") == 0);

    /* Non-numeric input falls back to the cloudy entry. */
    CHECK(strcmp(owm_lookup("")->word, "cloudy") == 0);
    CHECK(strcmp(owm_lookup("1")->word, "cloudy") == 0);
    CHECK(strcmp(owm_lookup("ab")->word, "cloudy") == 0);
    CHECK(strcmp(owm_lookup(NULL)->word, "cloudy") == 0);

    /* Unknown numeric codes must also fall back, not return a NULL entry. */
    CHECK(strcmp(owm_lookup("05")->word, "cloudy") == 0);
    CHECK(strcmp(owm_lookup("98")->word, "cloudy") == 0);
}

static void test_parse_tooltip_order(void)
{
    int order[TOOLTIP_NFIELDS];
    int nfields;
    char bad[32];

    /* Simple list, order preserved. */
    CHECK(parse_tooltip_order("wind,humidity", order, &nfields, NULL, 0) == 0);
    CHECK(nfields == 2 && order[0] == TOOLTIP_WIND && order[1] == TOOLTIP_HUMIDITY);

    /* air-quality is a known field. */
    CHECK(parse_tooltip_order("air-quality", order, &nfields, NULL, 0) == 0);
    CHECK(nfields == 1 && order[0] == TOOLTIP_AQI);

    /* Unknown field -> error, and the offending field is reported. */
    CHECK(parse_tooltip_order("bogus", order, &nfields, bad, sizeof bad) == -1);
    CHECK(strcmp(bad, "bogus") == 0);

    /* The first unknown field is the one reported. */
    CHECK(parse_tooltip_order("wind,nope,nada", order, &nfields, bad, sizeof bad) == -1);
    CHECK(strcmp(bad, "nope") == 0);

    /* A too-long token is truncated into the report, not silently dropped. */
    CHECK(parse_tooltip_order(
              "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", order, &nfields,
              bad, sizeof bad) == -1);
    CHECK(strlen(bad) == 31);

    /* Duplicates are dropped. */
    CHECK(parse_tooltip_order("wind,wind", order, &nfields, NULL, 0) == 0);
    CHECK(nfields == 1 && order[0] == TOOLTIP_WIND);

    /* Empty string -> no fields, success. */
    CHECK(parse_tooltip_order("", order, &nfields, NULL, 0) == 0);
    CHECK(nfields == 0);

    /* Whitespace and stray commas are skipped. */
    CHECK(parse_tooltip_order("  wind , , humidity  ", order, &nfields, NULL, 0) == 0);
    CHECK(nfields == 2 && order[0] == TOOLTIP_WIND && order[1] == TOOLTIP_HUMIDITY);

    /* Order is preserved as listed. */
    CHECK(parse_tooltip_order("sunset,wind", order, &nfields, NULL, 0) == 0);
    CHECK(nfields == 2 && order[0] == TOOLTIP_SUNSET && order[1] == TOOLTIP_WIND);

    /* The precip-now field is parsed by name. */
    CHECK(parse_tooltip_order("precip-now", order, &nfields, NULL, 0) == 0);
    CHECK(nfields == 1 && order[0] == TOOLTIP_PRECIP_NOW);

    /* The feels-like field is parsed by name. */
    CHECK(parse_tooltip_order("feels-like", order, &nfields, NULL, 0) == 0);
    CHECK(nfields == 1 && order[0] == TOOLTIP_FEELS_LIKE);
}

static void test_parse_forecast_fields(void)
{
    int order[FORECAST_NFIELDS];
    int nfields;
    char bad[32];

    /* Simple list, order preserved. */
    CHECK(parse_forecast_fields("wind,gust", order, &nfields, NULL, 0) == 0);
    CHECK(nfields == 2 && order[0] == FORECAST_WIND && order[1] == FORECAST_GUST);

    /* All four fields parse to their enum indices. */
    CHECK(parse_forecast_fields("wind,gust,feels-like,humidity", order,
                                &nfields, NULL, 0) == 0);
    CHECK(nfields == 4 && order[0] == FORECAST_WIND && order[1] == FORECAST_GUST &&
          order[2] == FORECAST_FEELS_LIKE && order[3] == FORECAST_HUMIDITY);

    /* Unknown field -> error, and the offending field is reported. */
    CHECK(parse_forecast_fields("bogus", order, &nfields, bad, sizeof bad) == -1);
    CHECK(strcmp(bad, "bogus") == 0);

    /* Duplicates are dropped. */
    CHECK(parse_forecast_fields("wind,wind", order, &nfields, NULL, 0) == 0);
    CHECK(nfields == 1 && order[0] == FORECAST_WIND);

    /* Empty string -> no fields, success. */
    CHECK(parse_forecast_fields("", order, &nfields, NULL, 0) == 0);
    CHECK(nfields == 0);

    /* Order is preserved as listed. */
    CHECK(parse_forecast_fields("humidity,wind", order, &nfields, NULL, 0) == 0);
    CHECK(nfields == 2 && order[0] == FORECAST_HUMIDITY && order[1] == FORECAST_WIND);
}

static void test_ensure_config(void)
{
    const char *path = "/tmp/owmbar-test-cfgdir/config";
    remove(path);

    /* First call creates the directory and the template file. */
    CHECK(ensure_config(path) == 0);
    FILE *f = fopen(path, "r");
    CHECK(f != NULL);
    if (f) {
        char line[256];
        CHECK(fgets(line, sizeof line, f) != NULL);
        CHECK(strstr(line, "# owmbar configuration") != NULL);
        int saw_timeout = 0, saw_last_updated_format = 0;
        int inline_comment = 0;
        while (fgets(line, sizeof line, f) != NULL) {
            if (strstr(line, "# timeout=15") != NULL)
                saw_timeout = 1;
            if (strstr(line, "# last-updated-format=") != NULL)
                saw_last_updated_format = 1;
            /* The parser does not strip inline comments, so a trailing
             * comment on an option line would parse as part of the value
             * when the line is uncommented. */
            char *eq = strchr(line, '=');
            if (eq && strstr(eq, " #"))
                inline_comment = 1;
        }
        /* All options are listed as placeholders with their default values. */
        CHECK(saw_timeout);
        CHECK(saw_last_updated_format);
        CHECK(inline_comment == 0);
        fclose(f);
    }
    /* Second call: the file already exists -> 0, no failure. */
    CHECK(ensure_config(path) == 0);

    remove(path);
    rmdir("/tmp/owmbar-test-cfgdir");
}

static void test_mkdir_parents_truncation(void)
{
    /* A path longer than PATH_MAX must be rejected, not silently truncated:
     * truncation would create directories along the shortened path and then
     * operate on a config file at the wrong location. */
    char base[64];
    snprintf(base, sizeof base, "/tmp/owmbar_mktest_%ld", (long)getpid());
    rmdir(base);
    char longpath[5200];
    int n = snprintf(longpath, sizeof longpath, "%s/%05000d/config", base, 0);
    CHECK(n > 0 && (size_t)n < sizeof longpath);
    CHECK(strlen(longpath) > PATH_MAX);
    CHECK(mkdir_parents(longpath) == -1);
    CHECK(access(base, F_OK) != 0); /* nothing was created along the truncated path */
    rmdir(base);
}

int main(void)
{
    test_json_parse();
    test_is_number();
    test_load_config();
    test_location_providers();
    test_city_location();
    test_mkdir_parents_truncation();
    test_truncated_values();
    test_tooltip_order();
    test_pad_left();
    test_pad_right();
    test_fmt_unix();
    test_forecast_cache();
    test_forecast_parse();
    test_forecast_fixture();
    test_forecast_fixture_nonutc();
    test_forecast_table();
    test_forecast_table_fields();
    test_forecast_table_step();
    test_forecast_table_highlight();
    test_tooltip_precipitation();
    test_tooltip_alignment();
    test_tooltip_markup_escape();
    test_tooltip_aqi();
    test_iso_country_name();
    test_tooltip_label();
    test_sleep_seconds();
    test_dechunk();
    test_fmt_wind();
    test_parse_precip_now();
    test_render_text();
    test_json_escape();
    test_build_query();
    test_resolve_lang();
    test_str_helpers();
    test_fmt_time_hour();
    test_owm_lookup();
    test_parse_tooltip_order();
    test_parse_forecast_fields();
    test_ensure_config();
    test_bad_values();
    test_interval_validation();
    test_warn_once_overflow();
    printf("ran %d tests, %d failures\n", n_tests, n_failures);
    return n_failures == 0 ? 0 : 1;
}
