/* Minimal recursive-descent JSON parser for OpenWeatherMap API responses. */
#ifndef OWMBAR_JSON_H
#define OWMBAR_JSON_H

#include <stddef.h>

enum json_type { JSON_NULL, JSON_BOOL, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT };

struct json_member {
    char *key;                 /* malloc'd, unescaped */
    struct json_value *value;
};

struct json_value {
    enum json_type type;
    union {
        double number;
        int boolean;
        char *string;          /* malloc'd, NUL-terminated, unescaped */
        struct json_value **items;   /* array: nitems elements */
        struct json_member *members; /* object: nmembers members */
    };
    size_t nitems;    /* arrays */
    size_t nmembers;  /* objects */
};

int json_parse(const char *s, size_t len, struct json_value **out);
void json_free(struct json_value *v);
const struct json_value *json_obj_get(const struct json_value *v, const char *key);
const char *json_obj_str(const struct json_value *v, const char *key);
int json_obj_num(const struct json_value *v, const char *key, double *out);
int round_double(double v);

#endif
