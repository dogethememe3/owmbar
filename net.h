/* TLS networking for the OpenWeatherMap API. */
#ifndef OWMBAR_NET_H
#define OWMBAR_NET_H

#include <stddef.h>

#define HOST "api.openweathermap.org"
#define PORT "443"

int fetch_json(const char *host, const char *port, const char *path,
               char **body, int *status, int timeout_s);
size_t dechunk(char *buf, size_t len);
int headers_chunked(const char *resp, const char *sep);
void build_query(const char *path, const char *lat, const char *lon,
                 const char *api_key, int fahrenheit, const char *lang,
                 char *out, size_t outsz);

#endif
