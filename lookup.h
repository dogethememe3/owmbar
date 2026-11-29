/* Lookup tables for OpenWeatherMap icon codes and ISO country names. */
#ifndef OWMBAR_LOOKUP_H
#define OWMBAR_LOOKUP_H

struct owm {
    const char *code;
    const char *icon;
    const char *word;
};

struct iso_country {
    const char *code;
    const char *name;
};

const struct owm *owm_lookup(const char *code);
const char *iso_country_name(const char *code);

#endif
