#define _POSIX_C_SOURCE 200809
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "forecast.h"
#include "forecast_table.h"
#include "icons.h"
#include "json.h"
#include "str.h"
#include "time.h"
#include "tooltip.h"

/* Tooltip field labels per language; English is the fallback. */
static const struct tooltip_lang {
    const char *lang;
    const char *labels[TOOLTIP_NFIELDS];
    const char *last_updated;
} tooltip_labels[] = {
    {"de", {"Wind:", "Gefühlt:", "Luftfeuchtigkeit:", "Luftdruck:", "Sichtweite:",
            "Bewölkung:", "Hoch/Tief:", "Sonnenaufgang:", "Sonnenuntergang:",
            "Niederschlag:", "Niederschlag (1h):", "Luftqualität:"},
     "Letzte Aktualisierung:"},
    {"pl", {"Wiatr:", "Odczuwalna:", "Wilgotność:", "Ciśnienie:", "Widoczność:",
            "Przykrycie chmurami:", "Maks./Min.", "Wschód", "Zachód",
            "Opad:", "Opad (1h):", "Jakość powietrza:"},
     "Ostatnia aktualizacja:"},
    {"fr", {"Vent:", "Ressenti:", "Humidité:", "Pression:", "Visibilité:",
            "Nuages:", "Max/Min.", "Lever du soleil:", "Coucher du soleil:",
            "Précipitations:", "Précipitations (1h):", "Qualité de l'air:"},
     "Dernière mise à jour:"},
    {"ru", {"Ветер:", "Ощущается:", "Влажность:", "Давление:", "Видимость:",
            "Облачность:", "Макс/Мин.", "Восход:", "Заход:",
            "Осадки:", "Осадки (1h):", "Качество воздуха:"},
     "Последнее обновление:"},
    {"uk", {"Вітер:", "Відчувається:", "Вологість:", "Тиск:", "Видимість:",
            "Хмари:", "Макс/Мін.", "Схід:", "Захід:",
            "Опади:", "Опади (1h):", "Якість повітря:"},
     "Останнє оновлення:"},
    {"cs", {"Vět:", "Pocitově:", "Vlhkost:", "Tlak:", "Viditelnost:",
            "Obloha:", "Max/Min.", "Východ:", "Západ:",
            "Úpluv:", "Úpluv (1h):", "Kvalita ovzduší:"},
     "Poslední aktualizace:"},
    {"sk", {"Vetr:", "Pocitovo:", "Vlhkosť:", "Tlak:", "Viditeľnosť:",
            "Obloha:", "Max/Min.", "Východ:", "Západ:",
            "Úpluv:", "Úpluv (1h):", "Kvalita ovzdušia:"},
     "Posledná aktualizácia:"},
    {"hu", {"Szél:", "Hőérzet:", "Páratartalom:", "Légnyomás:", "Láthatóság:",
            "Felhőzet:", "Max/Min.", "Napkelte", "Napnyugta",
            "Csapadék:", "Csapadék (1h):", "Levegőminőség:"},
     "Frissítve:"},
    {"it", {"Vento:", "Percepita:", "Umidità:", "Pressione:", "Visibilità:",
            "Nuvolosità:", "Max/Min.", "Alba:", "Tramonto:",
            "Precipitazioni:", "Precipitazioni (1h):", "Qualità dell'aria:"},
     "Ultimo aggiornamento:"},
    {"es", {"Viento:", "Sensación:", "Humedad:", "Presión:", "Visibilidad:",
            "Nubosidad:", "Máx/Mín.", "Amanecer:", "Atardecer:",
            "Precipitación:", "Precipitación (1h):", "Calidad del aire:"},
     "Última actualización:"},
    {"nl", {"Wind:", "Voelt als:", "Luchtvochtigheid:", "Luchtdruk:", "Zichtbaarheid:",
            "Bewolking:", "Hoog/Laag:", "Zonopgang:", "Zonsondergang:",
            "Neerslag:", "Neerslag (1h):", "Luchtkwaliteit:"},
     "Laatste update:"},
};

/* Find the label table for the given language, or NULL for unsupported
 * languages (English is the fallback). */
static const struct tooltip_lang *tooltip_lang_find(const char *lang)
{
    for (size_t i = 0; i < sizeof tooltip_labels / sizeof tooltip_labels[0]; i++) {
        if (strcmp(tooltip_labels[i].lang, lang) == 0)
            return &tooltip_labels[i];
    }
    return NULL;
}

/* Look up a tooltip field label for the given language; returns the English
 * label for unsupported languages. */
const char *tooltip_label(const char *lang, int field)
{
    static const char *const en[TOOLTIP_NFIELDS] = {
        "Wind:", "Feels like:", "Humidity:", "Pressure:", "Visibility:", "Cloud cover:",
        "High/Low:", "Sunrise:", "Sunset:", "Precipitation:", "Precipitation (1h):",
        "Air quality:"
    };
    if (field < 0 || field >= TOOLTIP_NFIELDS)
        return "";
    const struct tooltip_lang *l = tooltip_lang_find(lang);
    return l ? l->labels[field] : en[field];
}

/* "Last updated" label per language (not part of the tooltip field order);
 * English is the fallback. */
const char *tooltip_last_updated(const char *lang)
{
    const struct tooltip_lang *l = tooltip_lang_find(lang);
    return l ? l->last_updated : "Last updated:";
}
/* OWM air quality level names for index values 1-5. */
static const char *const aqi_levels[] = {"Good", "Fair", "Moderate", "Poor", "Very poor"};

/* Render the air quality value: the PM2.5 concentration in µg/m³ with the
 * level name in parentheses when available (e.g. "12.3 µg/m³ (Fair)"). */
static void fmt_aqi(const struct weather *w, char *out, size_t n)
{
    if (w->ok_pm25 && w->pm25 >= 0)
        snprintf(out, n, "%.1f µg/m³ (%s)", w->pm25, aqi_levels[w->aqi - 1]);
    else
        snprintf(out, n, "%s", aqi_levels[w->aqi - 1]);
}

/* AQI data present and a valid OWM 1-5 index? */
static int aqi_valid(const struct weather *w)
{
    return w->ok_aqi && w->aqi >= 1 && w->aqi <= 5;
}

/* Whether a tooltip field has data worth rendering; the width pre-pass and
 * the render loop both consult this so they agree on which lines appear. */
static int field_shown(int field, const struct weather *w,
                       int have_precip_today, double precip_today)
{
    switch (field) {
    case TOOLTIP_WIND:
        return w->ok_wind && w->wind > 0;
    case TOOLTIP_FEELS_LIKE:
        return w->ok_feel;
    case TOOLTIP_HUMIDITY:
        return w->ok_hum && w->humidity >= 0 && w->humidity <= 100;
    case TOOLTIP_PRESSURE:
        return w->ok_pres && w->pressure > 0;
    case TOOLTIP_VISIBILITY:
        return w->ok_vis && w->visibility > 0;
    case TOOLTIP_CLOUD_COVER:
        return w->ok_clouds && w->clouds >= 0 && w->clouds <= 100;
    case TOOLTIP_HIGH_LOW:
        return w->ok_tmax && w->ok_tmin;
    case TOOLTIP_SUNRISE:
        return w->sunrise > 0;
    case TOOLTIP_SUNSET:
        return w->sunset > 0;
    case TOOLTIP_PRECIP:
        return have_precip_today && precip_today > 0;
    case TOOLTIP_PRECIP_NOW:
        return w->ok_precip_now && w->precip_now > 0;
    case TOOLTIP_AQI:
        return aqi_valid(w);
    default:
        return 0;
    }
}

/* Append API-supplied text with Pango markup characters escaped, so names
 * and descriptions cannot corrupt the tooltip markup. */
static int append_pango(char *buf, size_t size, int pos, const char *s)
{
    for (; *s; s++) {
        const char *esc = NULL;
        switch (*s) {
        case '&': esc = "&amp;"; break;
        case '<': esc = "&lt;";  break;
        case '>': esc = "&gt;";  break;
        default:  break;
        }
        if (esc) {
            pos = append(buf, size, pos, esc);
        } else {
            char c[2] = { *s, 0 };
            pos = append(buf, size, pos, c);
        }
    }
    return pos;
}

/* Build the tooltip (description, measurements, last updated and forecast
 * table). No-op when the tooltip is disabled or in plain mode. */
void build_tooltip(const struct config *cfg, int use24, const struct weather *w,
                   const struct day_forecast *days, int ndays,
                   char *tip, size_t tip_sz)
{
    if (cfg->no_tooltip || cfg->plain)
        return;

    int tl = 0;
    char tbuf[32];
    char lang[8];
    resolve_lang(cfg, lang, sizeof lang);
    tl = append(tip, tip_sz, tl, "<b>");
    tl = append_pango(tip, tip_sz, tl, w->desc[0] ? w->desc : "Unknown");
    if (w->name[0]) {
        tl = append(tip, tip_sz, tl, " in ");
        tl = append_pango(tip, tip_sz, tl, w->name);
        if (w->country[0]) {
            tl = append(tip, tip_sz, tl, ", ");
            tl = append_pango(tip, tip_sz, tl, w->country);
        }
    }
    tl = append(tip, tip_sz, tl, "</b>\n");

    if (cfg->forecast_days > 0 && ndays > cfg->forecast_days)
        ndays = cfg->forecast_days;

    /* Total precipitation today: sum of the hourly amounts from the forecast. */
    int have_precip_today = 0;
    double precip_today = forecast_precip_today(days, ndays, &have_precip_today);

    /* Measurement fields render as an aligned two-column block: labels
     * right-aligned to the width of the widest rendered label, values bold,
     * all in a monospace span so the columns line up with the forecast
     * table below. */
    int width = 0;
    for (int i = 0; i < cfg->tooltip_nfields; i++) {
        int field = cfg->tooltip_order[i];
        if (!field_shown(field, w, have_precip_today, precip_today))
            continue;
        int l = (int)utf8_charlen(tooltip_label(lang, field));
        if (l > width)
            width = l;
    }
    if (width > 0) {
        char pad[32];
        tl = append(tip, tip_sz, tl, "\n");
        tl = append(tip, tip_sz, tl, "<span font_family='monospace'>");
        for (int i = 0; i < cfg->tooltip_nfields; i++) {
            int field = cfg->tooltip_order[i];
            if (!field_shown(field, w, have_precip_today, precip_today))
                continue;
            pad_right(pad, sizeof pad, tooltip_label(lang, field), width);
            tl = append(tip, tip_sz, tl, pad);
            tl = append(tip, tip_sz, tl, " <b>");
            switch (field) {
            case TOOLTIP_WIND:
                tl = append(tip, tip_sz, tl, w->wb);
                break;
            case TOOLTIP_FEELS_LIKE:
                tl = append(tip, tip_sz, tl, w->feelbuf);
                break;
            case TOOLTIP_HUMIDITY:
                tl = append(tip, tip_sz, tl, w->hbuf);
                tl = append(tip, tip_sz, tl, "%");
                break;
            case TOOLTIP_PRESSURE:
                tl = append(tip, tip_sz, tl, w->pbuf);
                tl = append(tip, tip_sz, tl, " hPa");
                break;
            case TOOLTIP_VISIBILITY:
                tl = append(tip, tip_sz, tl, w->vbuf);
                tl = append(tip, tip_sz, tl, " km");
                break;
            case TOOLTIP_CLOUD_COVER:
                tl = append(tip, tip_sz, tl, w->cbuf);
                tl = append(tip, tip_sz, tl, "%");
                break;
            case TOOLTIP_HIGH_LOW:
                tl = append(tip, tip_sz, tl, w->tlbuf);
                break;
            case TOOLTIP_SUNRISE:
                fmt_unix((time_t)w->sunrise, use24, tbuf, sizeof tbuf);
                tl = append(tip, tip_sz, tl, tbuf);
                break;
            case TOOLTIP_SUNSET:
                fmt_unix((time_t)w->sunset, use24, tbuf, sizeof tbuf);
                tl = append(tip, tip_sz, tl, tbuf);
                break;
            case TOOLTIP_PRECIP:
                fmt_mm(precip_today, tbuf, sizeof tbuf);
                tl = append(tip, tip_sz, tl, tbuf);
                tl = append(tip, tip_sz, tl, " mm");
                break;
            case TOOLTIP_PRECIP_NOW:
                fmt_mm(w->precip_now, tbuf, sizeof tbuf);
                tl = append(tip, tip_sz, tl, tbuf);
                tl = append(tip, tip_sz, tl, " mm");
                break;
            case TOOLTIP_AQI:
                fmt_aqi(w, tbuf, sizeof tbuf);
                tl = append(tip, tip_sz, tl, tbuf);
                break;
            default:
                break;
            }
            tl = append(tip, tip_sz, tl, "</b>\n");
        }
        tl = append(tip, tip_sz, tl, "</span>");
    }

    char nowbuf[32];
    if (fmt_now(use24, cfg->last_updated_format, nowbuf, sizeof nowbuf) >= 0) {
        if (width > 0)
            tl = append(tip, tip_sz, tl, "\n");
        tl = append(tip, tip_sz, tl, tooltip_last_updated(lang));
        tl = append(tip, tip_sz, tl, " ");
        tl = append(tip, tip_sz, tl, nowbuf);
    }

    if (ndays > 0)
        tl = append_forecast_table(tip, tip_sz, tl, days, ndays, use24, cfg, w);
}

/* Render the one-line text (custom format or default temperature display). */
void render_text(const struct config *cfg, int use24, const struct weather *w,
                 char *text, size_t text_sz)
{
    if (cfg->format[0]) {
        char sunbuf[16] = "", setbuf[16] = "";
        if (w->sunrise > 0)
            fmt_unix((time_t)w->sunrise, use24, sunbuf, sizeof sunbuf);
        if (w->sunset > 0)
            fmt_unix((time_t)w->sunset, use24, setbuf, sizeof setbuf);
        int x = 0;
        /* Append to text at position x; on truncation clamp x to the last
         * writable position, which also ends the loop below. */
#define FMT_APPEND(fmt, ...) do { \
            int n = snprintf(text + x, text_sz - x, fmt, ##__VA_ARGS__); \
            if (n < 0 || (size_t)n >= text_sz - (size_t)x) { \
                x = (int)text_sz - 1; \
                break; \
            } \
            x += n; \
        } while (0)
        for (const char *p = cfg->format; *p && x < (int)text_sz - 1; p++) {
            if (*p == '%' && p[1]) {
                switch (p[1]) {
                case 'c':
                    FMT_APPEND("%s", owm_lookup(w->icon)->icon);
                    break;
                case 'C':
                    FMT_APPEND("%s", w->desc[0] ? w->desc : "");
                    break;
                case 't':
                    FMT_APPEND("%d%s", w->t, w->unit);
                    break;
                case 'f':
                    FMT_APPEND("%s", w->feelbuf);
                    break;
                case 'h':
                    if (w->ok_hum && w->humidity >= 0 && w->humidity <= 100)
                        FMT_APPEND("%d%%", (int)w->humidity);
                    break;
                case 'w':
                    if (w->ok_wind && w->wind > 0)
                        FMT_APPEND("%s", w->wb);
                    break;
                case 'P':
                    if (w->ok_pres && w->pressure > 0)
                        FMT_APPEND("%d hPa", round_double(w->pressure));
                    break;
                case 'l':
                    FMT_APPEND("%s", w->name[0] ? w->name : "");
                    break;
                case 'S':
                    FMT_APPEND("%s", sunbuf);
                    break;
                case 's':
                    FMT_APPEND("%s", setbuf);
                    break;
                case 'v':
                    if (w->ok_vis && w->visibility > 0)
                        FMT_APPEND("%s km", w->vbuf);
                    break;
                case 'k':
                    if (w->ok_clouds && w->clouds >= 0 && w->clouds <= 100)
                        FMT_APPEND("%s%%", w->cbuf);
                    break;
                case 'm':
                    if (w->ok_tmax && w->ok_tmin)
                        FMT_APPEND("%s", w->tlbuf);
                    break;
                case 'p': {
                    int have = 0;
                    double precip_today =
                        forecast_precip_today(cached_days, cached_ndays, &have);
                    if (have && precip_today > 0) {
                        char pbuf[16];
                        fmt_mm(precip_today, pbuf, sizeof pbuf);
                        FMT_APPEND("%s mm", pbuf);
                    }
                    break;
                }
                case 'q':
                    if (w->ok_precip_now && w->precip_now > 0) {
                        char qbuf[16];
                        fmt_mm(w->precip_now, qbuf, sizeof qbuf);
                        FMT_APPEND("%s mm", qbuf);
                    }
                    break;
                case 'a':
                    if (aqi_valid(w)) {
                        char abuf[32];
                        fmt_aqi(w, abuf, sizeof abuf);
                        FMT_APPEND("%s", abuf);
                    }
                    break;
                case 'A':
                    if (aqi_valid(w))
                        FMT_APPEND("%s", aqi_levels[w->aqi - 1]);
                    break;
                case 'd':
                    if (nearest_dew_have)
                        FMT_APPEND("%d%s", round_double(nearest_dew), w->unit);
                    break;
                case 'r':
                    /* Show the chance when forecast data is present (a dry
                     * forecast renders 0%); otherwise render N/A. */
                    if (nearest_pop_have)
                        FMT_APPEND("%d%%", round_double(nearest_pop * 100.0));
                    else
                        FMT_APPEND("N/A");
                    break;
                case 'u': {
                    char nowbuf[32];
                    if (fmt_now(use24, cfg->last_updated_format, nowbuf, sizeof nowbuf) >= 0)
                        FMT_APPEND("%s", nowbuf);
                    break;
                }
                default:
                    FMT_APPEND("%%%c", p[1]);
                    break;
                }
                p++;
            } else {
                text[x++] = *p;
            }
        }
        #undef FMT_APPEND
        if (text_sz > 0)
            text[x] = 0;
    } else {
        snprintf(text, text_sz, "%d%s", w->t, w->unit);
    }
}
