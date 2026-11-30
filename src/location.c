#define _POSIX_C_SOURCE 200809
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "location.h"
#include "net.h"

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
