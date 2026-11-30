#define _POSIX_C_SOURCE 200809

#include "icons.h"

/* Fallback entry for unknown icon codes. */
static const struct owm owm_fallback = {"", "☁️", "cloudy"};

/* OpenWeatherMap icon code (first two digits) -> icon, word. Indexed by the
 * numeric value of the two-digit code so lookups are O(1). */
static const struct owm owm_table[100] = {
    [0] = owm_fallback,
    [1] = {"01", "☀️",  "sunny"},
    [2] = {"02", "🌤️", "partly_cloudy"},
    [3] = {"03", "☁️",  "cloudy"},
    [4] = {"04", "☁️",  "cloudy"},
    [9] = {"09", "🌧️", "raining"},
    [10] = {"10", "🌦️", "light_rain"},
    [11] = {"11", "⛈️", "storm"},
    [13] = {"13", "❄️",  "snow"},
    [45] = {"45", "🌫️", "mist"},
    [48] = {"48", "🌫️", "mist"},
    [50] = {"50", "🌫️", "mist"},
    [51] = {"51", "🌫️", "mist"},
    [52] = {"52", "🌫️", "mist"},
    [53] = {"53", "🌫️", "mist"},
    [70] = {"70", "🌦️", "light_rain"},
    [71] = {"71", "🌦️", "light_rain"},
    [72] = {"72", "🌧️", "raining"},
    [73] = {"73", "🌧️", "raining"},
    [74] = {"74", "🌧️", "raining"},
    [75] = {"75", "🌧️", "raining"},
    [76] = {"76", "🌧️", "raining"},
    [77] = {"77", "🌧️", "raining"},
    [80] = {"80", "🌧️", "raining"},
    [81] = {"81", "🌧️", "raining"},
    [82] = {"82", "🌧️", "raining"},
    [95] = {"95", "⛈️", "storm"},
    [96] = {"96", "⛈️", "storm"},
    [99] = {"99", "⛈️", "storm"},
};

/* Look up an OpenWeatherMap icon code (first two digits); returns the
 * matching table entry, or the fallback entry for unknown codes. */
const struct owm *owm_lookup(const char *code)
{
    if (code && code[0] && code[1] &&
        code[0] >= '0' && code[0] <= '9' && code[1] >= '0' && code[1] <= '9') {
        const struct owm *e = &owm_table[(code[0] - '0') * 10 + (code[1] - '0')];
        if (e->word)
            return e;
    }
    return &owm_fallback;
}
