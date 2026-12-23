#define _POSIX_C_SOURCE 200809
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "location.h"
#include "net.h"

/* --- location resolution ------------------------------------------------ */

/*
 * Supported IP geolocation providers (all free, no API key needed). Each
 * entry maps the name used in the location-providers config key to the host,
 * port and path of its JSON endpoint, and the parser for its response.
 */
struct ip_provider {
    const char *name;  /* name in the location-providers config key */
    const char *host;  /* hostname */
    const char *port;  /* port */
    const char *path;  /* request path */
    int (*parse)(const struct json_value *root, char *lat, size_t lat_sz,
                 char *lon, size_t lon_sz);
};

/* Both lat and lon are finite numbers within the valid coordinate ranges
 * (lat in [-90,90], lon in [-180,180])? Out-of-range values are rejected so
 * the API never receives them, matching parse_num_pair. */
int location_coords_valid(const char *lat, const char *lon)
{
    char *end;
    double lat_v = strtod(lat, &end);
    if (end == lat || *end != 0 || !isfinite(lat_v))
        return 0;
    double lon_v = strtod(lon, &end);
    if (end == lon || *end != 0 || !isfinite(lon_v))
        return 0;
    return lat_v >= -90.0 && lat_v <= 90.0 &&
           lon_v >= -180.0 && lon_v <= 180.0;
}

/* Parse "loc": "lat,lon" (ipinfo.io, ip-info.com). */
static int parse_loc(const struct json_value *root, char *lat, size_t lat_sz,
                     char *lon, size_t lon_sz)
{
    const char *loc = json_obj_str(root, "loc");
    if (!loc)
        return -1;
    const char *comma = strchr(loc, ',');
    if (!comma)
        return -1;
    size_t lat_len = (size_t)(comma - loc);
    size_t lon_len = strlen(comma + 1);
    if (lat_len >= lat_sz || lon_len >= lon_sz)
        return -1;
    memcpy(lat, loc, lat_len);
    lat[lat_len] = 0;
    memcpy(lon, comma + 1, lon_len);
    lon[lon_len] = 0;
    return location_coords_valid(lat, lon) ? 0 : -1;
}

/* Parse "latitude"/"longitude" as JSON numbers. */
static int parse_num_pair(const struct json_value *root, const char *lat_key,
                          const char *lon_key, char *lat, size_t lat_sz,
                          char *lon, size_t lon_sz)
{
    double lat_v, lon_v;
    if (json_obj_num(root, lat_key, &lat_v) != 0)
        return -1;
    if (json_obj_num(root, lon_key, &lon_v) != 0)
        return -1;
    /* Reject out-of-range coordinates so the API never receives them. */
    if (lat_v < -90.0 || lat_v > 90.0 || lon_v < -180.0 || lon_v > 180.0)
        return -1;
    if (snprintf(lat, lat_sz, "%.6f", lat_v) >= (int)lat_sz)
        return -1;
    if (snprintf(lon, lon_sz, "%.6f", lon_v) >= (int)lon_sz)
        return -1;
    return 0;
}

/* ip-info.com: "loc", falling back to numeric latitude/longitude. */
static int parse_ip_info(const struct json_value *root, char *lat, size_t lat_sz,
                         char *lon, size_t lon_sz)
{
    if (parse_loc(root, lat, lat_sz, lon, lon_sz) == 0)
        return 0;
    return parse_num_pair(root, "latitude", "longitude", lat, lat_sz, lon, lon_sz);
}

/* ipdata.free: numeric latitude/longitude. */
static int parse_ipdata(const struct json_value *root, char *lat, size_t lat_sz,
                        char *lon, size_t lon_sz)
{
    return parse_num_pair(root, "latitude", "longitude", lat, lat_sz, lon, lon_sz);
}

/* openipdata.org: numeric latitude/longitude. */
static int parse_openipdata(const struct json_value *root, char *lat, size_t lat_sz,
                            char *lon, size_t lon_sz)
{
    return parse_num_pair(root, "latitude", "longitude", lat, lat_sz, lon, lon_sz);
}

/* hackmyip.com: data.location.latitude/longitude (strings). */
static int parse_hackmyip(const struct json_value *root, char *lat, size_t lat_sz,
                          char *lon, size_t lon_sz)
{
    const struct json_value *data = json_obj_get(root, "data");
    if (!data)
        return -1;
    const struct json_value *location = json_obj_get(data, "location");
    if (!location)
        return -1;
    const char *lat_s = json_obj_str(location, "latitude");
    const char *lon_s = json_obj_str(location, "longitude");
    if (!lat_s || !lon_s || !location_coords_valid(lat_s, lon_s))
        return -1;
    if (snprintf(lat, lat_sz, "%s", lat_s) >= (int)lat_sz)
        return -1;
    if (snprintf(lon, lon_sz, "%s", lon_s) >= (int)lon_sz)
        return -1;
    return 0;
}

/* ipaddress.you: geo_city.location.latitude/longitude (numbers). */
static int parse_ipaddress_you(const struct json_value *root, char *lat, size_t lat_sz,
                               char *lon, size_t lon_sz)
{
    const struct json_value *city = json_obj_get(root, "geo_city");
    if (!city)
        return -1;
    return parse_num_pair(json_obj_get(city, "location"), "latitude", "longitude",
                          lat, lat_sz, lon, lon_sz);
}

/* ipadresimne.net: location.latitude/longitude (numbers). */
static int parse_ipadresimne(const struct json_value *root, char *lat, size_t lat_sz,
                             char *lon, size_t lon_sz)
{
    return parse_num_pair(json_obj_get(root, "location"), "latitude", "longitude",
                          lat, lat_sz, lon, lon_sz);
}

static const struct ip_provider location_providers[] = {
    { "ipinfo", "ipinfo.io", "443", "/", parse_loc },
    { "ip-info", "ip-info.com", "443", "/json", parse_ip_info },
    { "ipdata", "ipdata.free", "443", "/", parse_ipdata },
    { "openipdata", "openipdata.org", "443", "/json", parse_openipdata },
    { "hackmyip", "hackmyip.com", "443", "/api/ip", parse_hackmyip },
    { "ipaddress-you", "ipaddress.you", "443", "/api/ip", parse_ipaddress_you },
    { "ipadresimne", "ipadresimne.net", "443", "/en/json", parse_ipadresimne },
};

/*
 * Resolve lat/lon from the client IP. Tries each provider in the configured
 * list (comma-separated, first success wins); 0 on success, -1 if none did.
 */
static int resolve_ip_location(const char *providers, char *lat, size_t lat_sz,
                               char *lon, size_t lon_sz, int timeout_s)
{
    char buf[256];
    if (snprintf(buf, sizeof buf, "%s", providers) >= (int)sizeof buf)
        return -1;
    for (char *tok = strtok(buf, ","); tok; tok = strtok(NULL, ",")) {
        for (size_t i = 0; i < sizeof location_providers / sizeof location_providers[0]; i++) {
            if (strcmp(tok, location_providers[i].name) != 0)
                continue;
            char *body;
            if (fetch_json(location_providers[i].host, location_providers[i].port,
                           location_providers[i].path, &body, NULL, timeout_s) != 0)
                continue;
            struct json_value *root = NULL;
            int rc = -1;
            if (json_parse(body, strlen(body), &root) == 0 &&
                location_providers[i].parse(root, lat, lat_sz, lon, lon_sz) == 0)
                rc = 0;
            json_free(root);
            free(body);
            if (rc == 0)
                return 0;
        }
    }
    return -1;
}

/* 1 if name is a known provider name. */
int location_provider_valid(const char *name)
{
    for (size_t i = 0; i < sizeof location_providers / sizeof location_providers[0]; i++)
        if (strcmp(name, location_providers[i].name) == 0)
            return 1;
    return 0;
}

/* 1 if list is a comma-separated list of known provider names. */
int location_provider_list_valid(const char *list)
{
    if (!list[0])
        return 0;
    char buf[256];
    if (strlen(list) >= sizeof buf)
        return 0;
    snprintf(buf, sizeof buf, "%s", list);
    int have = 0;
    for (char *tok = strtok(buf, ","); tok; tok = strtok(NULL, ",")) {
        if (!location_provider_valid(tok))
            return 0;
        have = 1;
    }
    return have;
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
    if (fprintf(f, "%s,%s\n", lat, lon) < 0) {
        fclose(f);
        return;
    }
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
/* Resolve the location (from IP or config) into lat/lon buffers.
 * Returns 0 on success, -1 if it could not be resolved. */
int resolve_location(const struct config *cfg, char *lat, size_t lat_sz,
                     char *lon, size_t lon_sz)
{
    if (cfg->location_ip) {
        if (resolve_ip_location(cfg->location_providers, lat, lat_sz, lon, lon_sz,
                                cfg->timeout_s) != 0) {
            if (load_location_cache(lat, lat_sz, lon, lon_sz) != 0)
                return -1;
        } else {
            save_location_cache(lat, lon);
        }
    } else {
        snprintf(lat, lat_sz, "%s", cfg->lat);
        snprintf(lon, lon_sz, "%s", cfg->lon);
        if (!location_coords_valid(lat, lon))
            return -1;
    }
    return 0;
}
