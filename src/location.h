/* Location resolution (IP lookup or config lat/lon). */
#ifndef OWMBAR_LOCATION_H
#define OWMBAR_LOCATION_H

#include <stddef.h>
#include "config.h"

int resolve_location(const struct config *cfg, char *lat, size_t lat_sz,
                     char *lon, size_t lon_sz);

#endif
