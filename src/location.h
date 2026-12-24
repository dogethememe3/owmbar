/* Location resolution (IP lookup, city name, or config lat/lon). */
#ifndef OWMBAR_LOCATION_H
#define OWMBAR_LOCATION_H

#include <stddef.h>
#include "config.h"

int resolve_location(const struct config *cfg, char *lat, size_t lat_sz,
                     char *lon, size_t lon_sz);
/* 1 if lat and lon are finite numbers within the valid coordinate ranges
 * (lat in [-90,90], lon in [-180,180]). */
int location_coords_valid(const char *lat, const char *lon);

/* 1 if name is a known IP geolocation provider (location-providers key). */
int location_provider_valid(const char *name);
/* 1 if list is a comma-separated list of known provider names. */
int location_provider_list_valid(const char *list);

#endif
