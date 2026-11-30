/* Lookup table for ISO 3166-1 alpha-2 country names. */
#ifndef OWMBAR_COUNTRY_H
#define OWMBAR_COUNTRY_H

struct iso_country {
    const char *code;
    const char *name;
};

const char *iso_country_name(const char *code);

#endif
