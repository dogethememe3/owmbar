/* Lookup table for OpenWeatherMap icon codes. */
#ifndef OWMBAR_ICONS_H
#define OWMBAR_ICONS_H

struct owm {
    const char *code;
    const char *icon;
    const char *word;
};

const struct owm *owm_lookup(const char *code);

#endif
