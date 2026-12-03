#define _POSIX_C_SOURCE 200809
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "forecast.h"
#include "forecast_table.h"
#include "icons.h"
#include "json.h"
#include "net.h"
#include "str.h"
#include "time.h"
#include "tooltip.h"

/* Tooltip field labels per language; English is the fallback. */
static const struct tooltip_lang {
    const char *lang;
    const char *labels[TOOLTIP_NFIELDS];
    const char *last_updated;
} tooltip_labels[] = {
    {"de", {"Wind:", "Luftfeuchtigkeit:", "Luftdruck:", "Sichtweite:",
            "Bewölkung:", "Hoch/Tief:", "Sonnenaufgang:", "Sonnenuntergang:",
            "Niederschlag:"},
     "Letzte Aktualisierung:"},
    {"pl", {"Wiatr:", "Wilgotność:", "Ciśnienie:", "Widoczność:",
            "Przykrycie chmurami:", "Maks./Min.", "Wschód", "Zachód",
            "Opad:"},
     "Ostatnia aktualizacja:"},
    {"fr", {"Vent:", "Humidité:", "Pression:", "Visibilité:",
            "Nuages:", "Max/Min:", "Lever du soleil:", "Coucher du soleil:",
            "Précipitations:"},
     "Dernière mise à jour:"},
    {"ru", {"Ветер:", "Влажность:", "Давление:", "Видимость:",
            "Облачность:", "Макс/Мин.", "Восход:", "Заход:",
            "Осадки:"},
     "Последнее обновление:"},
    {"uk", {"Вітер:", "Вологість:", "Тиск:", "Видимість:",
            "Хмари:", "Макс/Мін.", "Схід:", "Захід:",
            "Опади:"},
     "Останнє оновлення:"},
    {"cs", {"Vět:", "Vlhkost:", "Tlak:", "Viditelnost:",
            "Obloha:", "Max/Min.", "Východ:", "Západ:",
            "Úpluv:"},
     "Poslední aktualizace:"},
    {"sk", {"Vetr:", "Vlhkosť:", "Tlak:", "Viditeľnosť:",
            "Obloha:", "Max/Min.", "Východ:", "Západ:",
            "Úpluv:"},
     "Posledná aktualizácia:"},
    {"hu", {"Szél:", "Páratartalom:", "Légnyomás:", "Láthatóság:",
            "Felhőzet:", "Max/Min.", "Napkelte", "Napnyugta",
            "Csapadék:"},
     "Frissítve:"},
    {"it", {"Vento:", "Umidità:", "Pressione:", "Visibilità:",
            "Nuvolosità:", "Max/Min.", "Alba:", "Tramonto:",
            "Precipitazioni:"},
     "Ultimo aggiornamento:"},
    {"es", {"Viento:", "Humedad:", "Presión:", "Visibilidad:",
            "Nubosidad:", "Máx/Mín.", "Amanecer:", "Atardecer:",
            "Precipitación:"},
     "Última actualización:"},
    {"nl", {"Wind:", "Luchtvochtigheid:", "Luchtdruk:", "Zichtbaarheid:",
            "Bewolking:", "Hoog/Laag:", "Zonopgang:", "Zonsondergang:",
            "Neerslag:"},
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
        "Wind:", "Humidity:", "Pressure:", "Visibility:", "Cloud cover:",
        "High/Low:", "Sunrise:", "Sunset:", "Precipitation:"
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
/* Build the tooltip (description, measurements, last updated and forecast
 * table). No-op when the tooltip is disabled or in plain mode. */
void build_tooltip(const struct config *cfg, int fahrenheit, int use24,
                   const char *lat, const char *lon, const struct weather *w,
                   char *tip, size_t tip_sz)
{
    if (cfg->no_tooltip || cfg->plain)
        return;

    int tl = 0;
    char tbuf[32];
    char lang[8];
    resolve_lang(cfg, lang, sizeof lang);
    tl = append(tip, tip_sz, tl, "<b>");
    tl = append(tip, tip_sz, tl, w->desc[0] ? w->desc : "Unknown");
    if (w->name[0]) {
        tl = append(tip, tip_sz, tl, " in ");
        tl = append(tip, tip_sz, tl, w->name);
        if (w->country[0]) {
            tl = append(tip, tip_sz, tl, ", ");
            tl = append(tip, tip_sz, tl, w->country);
        }
    }
    tl = append(tip, tip_sz, tl, "</b>\n");

    /* Fetch the forecast (cached) before rendering the measurement fields so
     * today's precipitation total can be one of them; the table itself is
     * appended after the fields. */
    struct day_forecast days[5];
    int ndays;
    if (cfg->no_forecast) {
        ndays = 0;
    } else if (!cfg->refresh_forecast && forecast_cache_valid(lat, lon, fahrenheit)) {
        memcpy(days, cached_days, sizeof days);
        ndays = cached_ndays;
    } else {
        char fquery[512];
        if (build_query("/data/2.5/forecast", lat, lon, cfg->api_key, fahrenheit, lang,
                        fquery, sizeof fquery) != 0)
            ndays = 0;
        else
            ndays = fetch_forecast(HOST, PORT, fquery, days, cfg->timeout_s);
        if (ndays > 0) {
            memcpy(cached_days, days, sizeof days);
            cached_ndays = ndays;
            cached_at = time(NULL);
            cached_fahrenheit = fahrenheit;
            snprintf(cached_lat, sizeof cached_lat, "%s", lat);
            snprintf(cached_lon, sizeof cached_lon, "%s", lon);
        }
    }
    if (cfg->forecast_days > 0 && ndays > cfg->forecast_days)
        ndays = cfg->forecast_days;

    /* Current local time, used for both today's precipitation total and the
     * "last updated" line. */
    struct tm now_tm = {0};
    time_t now_ts = time(NULL);
    if (!localtime_r(&now_ts, &now_tm))
        now_tm = (struct tm){0};

    /* Total precipitation today: sum of the hourly amounts from the forecast. */
    int have_precip_today = 0;
    double precip_today = forecast_precip_today(days, ndays, &have_precip_today);

    for (int i = 0; i < cfg->tooltip_nfields; i++) {
        switch (cfg->tooltip_order[i]) {
        case TOOLTIP_WIND:
            if (w->ok_wind && w->wind > 0) {
                tl = append(tip, tip_sz, tl, tooltip_label(lang, TOOLTIP_WIND));
                tl = append(tip, tip_sz, tl, " ");
                tl = append(tip, tip_sz, tl, w->wb);
                tl = append(tip, tip_sz, tl, "\n");
            }
            break;
        case TOOLTIP_HUMIDITY:
            if (w->ok_hum && w->humidity >= 0 && w->humidity <= 100) {
                tl = append(tip, tip_sz, tl, tooltip_label(lang, TOOLTIP_HUMIDITY));
                tl = append(tip, tip_sz, tl, " ");
                tl = append(tip, tip_sz, tl, w->hbuf);
                tl = append(tip, tip_sz, tl, "%\n");
            }
            break;
        case TOOLTIP_PRESSURE:
            if (w->ok_pres && w->pressure > 0) {
                tl = append(tip, tip_sz, tl, tooltip_label(lang, TOOLTIP_PRESSURE));
                tl = append(tip, tip_sz, tl, " ");
                tl = append(tip, tip_sz, tl, w->pbuf);
                tl = append(tip, tip_sz, tl, " hPa\n");
            }
            break;
        case TOOLTIP_VISIBILITY:
            if (w->ok_vis && w->visibility > 0) {
                tl = append(tip, tip_sz, tl, tooltip_label(lang, TOOLTIP_VISIBILITY));
                tl = append(tip, tip_sz, tl, " ");
                tl = append(tip, tip_sz, tl, w->vbuf);
                tl = append(tip, tip_sz, tl, " km\n");
            }
            break;
        case TOOLTIP_CLOUD_COVER:
            if (w->ok_clouds && w->clouds >= 0 && w->clouds <= 100) {
                tl = append(tip, tip_sz, tl, tooltip_label(lang, TOOLTIP_CLOUD_COVER));
                tl = append(tip, tip_sz, tl, " ");
                tl = append(tip, tip_sz, tl, w->cbuf);
                tl = append(tip, tip_sz, tl, "%\n");
            }
            break;
        case TOOLTIP_HIGH_LOW:
            if (w->ok_tmax && w->ok_tmin) {
                tl = append(tip, tip_sz, tl, tooltip_label(lang, TOOLTIP_HIGH_LOW));
                tl = append(tip, tip_sz, tl, " ");
                tl = append(tip, tip_sz, tl, w->tlbuf);
                tl = append(tip, tip_sz, tl, "\n");
            }
            break;
        case TOOLTIP_SUNRISE:
            if (w->sunrise > 0) {
                fmt_unix((time_t)w->sunrise, use24, tbuf, sizeof tbuf);
                tl = append(tip, tip_sz, tl, tooltip_label(lang, TOOLTIP_SUNRISE));
                tl = append(tip, tip_sz, tl, " ");
                tl = append(tip, tip_sz, tl, tbuf);
                tl = append(tip, tip_sz, tl, "\n");
            }
            break;
        case TOOLTIP_SUNSET:
            if (w->sunset > 0) {
                fmt_unix((time_t)w->sunset, use24, tbuf, sizeof tbuf);
                tl = append(tip, tip_sz, tl, tooltip_label(lang, TOOLTIP_SUNSET));
                tl = append(tip, tip_sz, tl, " ");
                tl = append(tip, tip_sz, tl, tbuf);
                tl = append(tip, tip_sz, tl, "\n");
            }
            break;
        case TOOLTIP_PRECIP:
            if (have_precip_today && precip_today > 0) {
                tl = append(tip, tip_sz, tl, tooltip_label(lang, TOOLTIP_PRECIP));
                tl = append(tip, tip_sz, tl, " ");
                if (precip_today < 1.0)
                    snprintf(tbuf, sizeof tbuf, "%.1f", precip_today);
                else
                    snprintf(tbuf, sizeof tbuf, "%d", round_double(precip_today));
                tl = append(tip, tip_sz, tl, tbuf);
                tl = append(tip, tip_sz, tl, " mm\n");
            }
            break;
        default:
            break;
        }
    }

    char upddate[16];
    strftime(upddate, sizeof upddate, "%d/%m", &now_tm);
    fmt_time(&now_tm, use24, tbuf, sizeof tbuf);
    tl = append(tip, tip_sz, tl, tooltip_last_updated(lang));
    tl = append(tip, tip_sz, tl, " ");
    tl = append(tip, tip_sz, tl, upddate);
    tl = append(tip, tip_sz, tl, " ");
    tl = append(tip, tip_sz, tl, tbuf);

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
         * writable position and break out of the switch below. */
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
                        if (precip_today < 1.0)
                            snprintf(pbuf, sizeof pbuf, "%.1f", precip_today);
                        else
                            snprintf(pbuf, sizeof pbuf, "%d", round_double(precip_today));
                        FMT_APPEND("%s mm", pbuf);
                    }
                    break;
                }
                case 'r':
                    /* Show the chance when forecast data is present (a dry
                     * forecast renders 0%); otherwise render N/A. */
                    if (nearest_pop_have)
                        FMT_APPEND("%d%%", round_double(nearest_pop * 100.0));
                    else
                        FMT_APPEND("N/A");
                    break;
                case 'u': {
                    struct tm now_tm = {0};
                    time_t now_ts = time(NULL);
                    char upddate[16] = "", tbuf[16] = "";
                    if (localtime_r(&now_ts, &now_tm)) {
                        strftime(upddate, sizeof upddate, "%d/%m", &now_tm);
                        fmt_time(&now_tm, use24, tbuf, sizeof tbuf);
                        FMT_APPEND("%s %s", upddate, tbuf);
                    }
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
        text[x] = 0;
    } else {
        snprintf(text, text_sz, "%d%s", w->t, w->unit);
    }
}
