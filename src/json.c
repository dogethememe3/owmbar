#define _POSIX_C_SOURCE 200809
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "str.h"

/* Free a parsed JSON value tree recursively. */
void json_free(struct json_value *v)
{
    if (!v)
        return;
    switch (v->type) {
    case JSON_STRING:
        free(v->string);
        break;
    case JSON_ARRAY:
        for (size_t i = 0; i < v->nitems; i++)
            json_free(v->items[i]);
        free(v->items);
        break;
    case JSON_OBJECT:
        for (size_t i = 0; i < v->nmembers; i++) {
            free(v->members[i].key);
            json_free(v->members[i].value);
        }
        free(v->members);
        break;
    default:
        break;
    }
    free(v);
}

/* Skip whitespace. */
static void json_skip_ws(const char **p, const char *end)
{
    while (*p < end && (**p == ' ' || **p == '\t' || **p == '\n' || **p == '\r'))
        (*p)++;
}

/* Encode codepoint cp as UTF-8 into out; returns the number of bytes written. */
static int json_encode_utf8(unsigned int cp, char *out)
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    } else if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    } else if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    } else {
        out[0] = (char)(0xF0 | (cp >> 18));
        out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[3] = (char)(0x80 | (cp & 0x3F));
        return 4;
    }
}

/*
 * Parse a JSON string value. *p points at the opening quote; on success it is
 * advanced past the closing quote and *out receives a malloc'd, unescaped,
 * NUL-terminated string. Returns 0 on success, -1 on malformed input.
 */
static int json_parse_string(const char **p, const char *end, char **out)
{
    const char *s = *p;
    if (s >= end || *s != '"')
        return -1;
    s++;
    size_t cap = 32, len = 0;
    char *buf = malloc(cap);
    if (!buf)
        return -1;
    int closed = 0;
    while (s < end) {
        char c = *s;
        if (c == '"') {
            s++;
            closed = 1;
            break;
        }
        if (c != '\\') {
            /* raw byte (incl. multi-byte UTF-8); grow and copy */
            if (len + 1 >= cap) {
                cap *= 2;
                char *nb = realloc(buf, cap);
                if (!nb) { free(buf); return -1; }
                buf = nb;
            }
            buf[len++] = c;
            s++;
            continue;
        }
        /* escape sequence */
        s++;
        if (s >= end)
            goto fail;
        char e = *s;
        unsigned int cp;
        switch (e) {
        case '"':  cp = '"'; s++; break;
        case '\\': cp = '\\'; s++; break;
        case '/':  cp = '/'; s++; break;
        case 'b':  cp = '\b'; s++; break;
        case 'f':  cp = '\f'; s++; break;
        case 'n':  cp = '\n'; s++; break;
        case 'r':  cp = '\r'; s++; break;
        case 't':  cp = '\t'; s++; break;
        case 'u':
            if (s + 4 >= end)
                goto fail;
            cp = 0;
            for (int i = 0; i < 4; i++) {
                int h = hexval(s[1 + i]);
                if (h < 0)
                    goto fail;
                cp = (cp << 4) | (unsigned int)h;
            }
            s += 5;
            /* surrogate pair? */
            if (cp >= 0xD800 && cp <= 0xDBFF) {
                if (s + 5 >= end || *s != '\\' || s[1] != 'u')
                    goto fail;
                unsigned int lo = 0;
                for (int i = 0; i < 4; i++) {
                    int h = hexval(s[2 + i]);
                    if (h < 0)
                        goto fail;
                    lo = (lo << 4) | (unsigned int)h;
                }
                if (lo < 0xDC00 || lo > 0xDFFF)
                    goto fail;
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                s += 6;
            } else if (cp >= 0xD800 && cp <= 0xDFFF) {
                /* Unpaired surrogate: not valid UTF-8. */
                goto fail;
            }
            break;
        default:
            goto fail;
        }
        char enc[4];
        int n = json_encode_utf8(cp, enc);
        if (len + (size_t)n + 1 >= cap) {
            cap *= 2;
            char *nb = realloc(buf, cap);
            if (!nb) { free(buf); return -1; }
            buf = nb;
        }
        memcpy(buf + len, enc, n);
        len += (size_t)n;
    }
    if (!closed)
        goto fail;
    buf[len] = 0;
    *out = buf;
    *p = s;
    return 0;
fail:
    free(buf);
    return -1;
}

/* Validate the shape of a JSON number: optional sign, digits, optional
 * fraction (at least one digit), optional exponent (at least one digit). */
static int json_number_valid(const char *s)
{
    if (*s == '-')
        s++;
    int digits = 0;
    while (*s >= '0' && *s <= '9') {
        s++;
        digits++;
    }
    if (digits == 0)
        return 0;
    if (*s == '.') {
        s++;
        int fdigits = 0;
        while (*s >= '0' && *s <= '9') {
            s++;
            fdigits++;
        }
        if (fdigits == 0)
            return 0;
    }
    if (*s == 'e' || *s == 'E') {
        s++;
        if (*s == '+' || *s == '-')
            s++;
        int edigits = 0;
        while (*s >= '0' && *s <= '9') {
            s++;
            edigits++;
        }
        if (edigits == 0)
            return 0;
    }
    return *s == 0;
}

/* Parse a JSON number starting at *p (a digit or '-'); advances *p past it. */
static int json_parse_number(const char **p, const char *end, double *out)
{
    const char *s = *p;
    if (s >= end || (*s != '-' && (*s < '0' || *s > '9')))
        return -1;
    const char *start = s;
    while (s < end && (*s == '-' || *s == '+' || *s == '.' || *s == 'e' || *s == 'E' ||
                       (*s >= '0' && *s <= '9')))
        s++;
    size_t len = (size_t)(s - start);
    char tmp[64];
    if (len >= sizeof tmp)
        return -1;
    memcpy(tmp, start, len);
    tmp[len] = 0;
    if (!json_number_valid(tmp))
        return -1;
    char *endp;
    double v = strtod(tmp, &endp);
    if (endp != tmp + len)
        return -1;
    if (!isfinite(v))
        return -1; /* reject overflow to infinity */
    *out = v;
    *p = s;
    return 0;
}

/* Maximum nesting depth accepted by the JSON parser. */
#define JSON_MAX_DEPTH 64

/*
 * Parse a JSON value starting at *p (after skipping whitespace); advances *p
 * past it and sets *out to the malloc'd value. Returns 0 on success, -1 on
 * malformed input (and frees any partial allocation).
 */
static int json_parse_value(const char **p, const char *end, struct json_value **out,
                            int depth)
{
    if (depth > JSON_MAX_DEPTH)
        return -1;
    json_skip_ws(p, end);
    const char *s = *p;
    if (s >= end)
        return -1;
    char c = *s;

    struct json_value *v = malloc(sizeof *v);
    if (!v)
        return -1;
    /* Initialize type so json_free() can dispatch safely if parsing fails
     * before any branch assigns it. */
    v->type = JSON_NULL;

    int rc = -1;
    switch (c) {
    case '{':
        v->type = JSON_OBJECT;
        v->nmembers = 0;
        v->members = NULL;
        s++;
        json_skip_ws(&s, end);
        if (s < end && *s == '}') {
            s++;
            rc = 0;
        } else {
            for (;;) {
                json_skip_ws(&s, end);
                if (s >= end || *s != '"')
                    break;
                char *key = NULL;
                if (json_parse_string(&s, end, &key) != 0)
                    break;
                json_skip_ws(&s, end);
                if (s >= end || *s != ':') {
                    free(key);
                    break;
                }
                s++;
                struct json_value *val = NULL;
                if (json_parse_value(&s, end, &val, depth + 1) != 0) {
                    free(key);
                    break;
                }
                struct json_member *nm = realloc(v->members, (v->nmembers + 1) * sizeof *v->members);
                if (!nm) {
                    free(key);
                    json_free(val);
                    break;
                }
                v->members = nm;
                v->members[v->nmembers].key = key;
                v->members[v->nmembers].value = val;
                v->nmembers++;
                json_skip_ws(&s, end);
                if (s < end && *s == ',') {
                    s++;
                    continue;
                }
                if (s < end && *s == '}') {
                    s++;
                    rc = 0;
                    break;
                }
                break; /* unexpected character */
            }
        }
        if (rc == 0) {
            *p = s;
            *out = v;
        }
        break;
    case '[':
        v->type = JSON_ARRAY;
        v->nitems = 0;
        v->items = NULL;
        s++;
        json_skip_ws(&s, end);
        if (s < end && *s == ']') {
            s++;
            rc = 0;
        } else {
            for (;;) {
                json_skip_ws(&s, end);
                struct json_value *item = NULL;
                if (json_parse_value(&s, end, &item, depth + 1) != 0)
                    break;
                struct json_value **ni = realloc(v->items, (v->nitems + 1) * sizeof *v->items);
                if (!ni) {
                    json_free(item);
                    break;
                }
                v->items = ni;
                v->items[v->nitems++] = item;
                json_skip_ws(&s, end);
                if (s < end && *s == ',') {
                    s++;
                    continue;
                }
                if (s < end && *s == ']') {
                    s++;
                    rc = 0;
                    break;
                }
                break; /* unexpected character */
            }
        }
        if (rc == 0) {
            *p = s;
            *out = v;
        }
        break;
    case '"':
        if (json_parse_string(&s, end, &v->string) == 0) {
            v->type = JSON_STRING;
            *p = s;
            *out = v;
            rc = 0;
        }
        break;
    case 't':
        if (s + 4 <= end && strncmp(s, "true", 4) == 0) {
            v->type = JSON_BOOL;
            v->boolean = 1;
            s += 4;
            *p = s;
            *out = v;
            rc = 0;
        }
        break;
    case 'f':
        if (s + 5 <= end && strncmp(s, "false", 5) == 0) {
            v->type = JSON_BOOL;
            v->boolean = 0;
            s += 5;
            *p = s;
            *out = v;
            rc = 0;
        }
        break;
    case 'n':
        if (s + 4 <= end && strncmp(s, "null", 4) == 0) {
            v->type = JSON_NULL;
            s += 4;
            *p = s;
            *out = v;
            rc = 0;
        }
        break;
    default:
        v->type = JSON_NUMBER;
        if (json_parse_number(&s, end, &v->number) == 0) {
            *p = s;
            *out = v;
            rc = 0;
        }
        break;
    }

    if (rc != 0)
        json_free(v);
    return rc;
}

/* Parse a complete JSON document [s, s+len) into a tree. Returns 0 on success. */
int json_parse(const char *s, size_t len, struct json_value **out)
{
    const char *end = s + len;
    struct json_value *v = NULL;
    if (json_parse_value(&s, end, &v, 0) != 0)
        return -1;
    json_skip_ws(&s, end);
    if (s != end) {
        json_free(v);
        return -1;
    }
    *out = v;
    return 0;
}

/* Return the value of member `key` in object v, or NULL if absent. */
const struct json_value *json_obj_get(const struct json_value *v, const char *key)
{
    if (!v || v->type != JSON_OBJECT)
        return NULL;
    for (size_t i = 0; i < v->nmembers; i++)
        if (strcmp(v->members[i].key, key) == 0)
            return v->members[i].value;
    return NULL;
}

/* Return the string value of member `key` in object v, or NULL. */
const char *json_obj_str(const struct json_value *v, const char *key)
{
    const struct json_value *m = json_obj_get(v, key);
    if (!m || m->type != JSON_STRING)
        return NULL;
    return m->string;
}

/* Return 0 on success (sets *out), -1 if the member is absent or not a number. */
int json_obj_num(const struct json_value *v, const char *key, double *out)
{
    const struct json_value *m = json_obj_get(v, key);
    if (!m || m->type != JSON_NUMBER)
        return -1;
    *out = m->number;
    return 0;
}

/* round to nearest int (half away from zero); clamp out-of-range values so
 * a corrupted API response cannot cause undefined behavior */
int round_double(double v)
{
    if (v > (double)INT_MAX)
        return INT_MAX;
    if (v < (double)INT_MIN)
        return INT_MIN;
    return (int)(v + (v >= 0 ? 0.5 : -0.5));
}
