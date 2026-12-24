# owmbar

Weather display for [Waybar](https://github.com/Alexays/Waybar), backed by
[OpenWeatherMap](https://openweathermap.org/).

Owmbar shows the current weather in a Waybar custom-script module - 
temperature in the bar, with a tooltip carrying the details (wind,
humidity, pressure, visibility, cloud cover, today's high/low, sunrise, sunset,
last update time) plus a
5-day forecast. It loops on its own, refreshing the data every hour, configurable via `--interval`.

The forecast covers up to 5 days, each day listing 3-hour blocks with
the temperature and icon; the nearest upcoming block is shown in bold.
Blocks are OpenWeatherMap's fixed 3-hour grid points (00:00, 03:00, ...
21:00 UTC), shown in local time, so a day's first row is not necessarily
midnight (01:00 in CET, for example). Only complete 8-block days are
listed: the current day drops out as soon as its first block has passed,
and the API's 120-hour window typically yields 4 complete days.

![owmbar in Waybar with tooltip](img/owmbar.png)

## Usage

    owmbar [--units celsius|fahrenheit] [--time-format 24|12] [--lang CODE] [--rain-chance auto|always] [--no-forecast] [--refresh] [--no-tooltip] [--forecast-date-format FORMAT] [--last-updated-format FORMAT] [--format FORMAT] [--plain] [--interval SECONDS] [--timeout SECONDS] [--lat LAT] [--lon LON] [--city NAME] [--tooltip-order LIST] [--forecast-fields LIST] [--forecast-step 3|6] [-c, --config PATH] [--once] [--no-errors] [-h, --help]

The current weather is refetched every cycle, but the forecast table is cached
for 3 hours, matching the API's grid update interval. To force a fresh
forecast in a running instance, run `owmbar --refresh` to immediately refresh.

Intended use is as a Waybar custom module:

    "custom/weather": {
        "format": "{text} {icon}",
        "tooltip": true,
        "restart-interval": 60,
        "exec": "owmbar --units celsius --time-format 24 --interval 3600",
        "exec-if": "which owmbar",
        "return-type": "json",
        "format-icons": {
            "sunny": "☀️",
            "partly_cloudy": "🌤️",
            "cloudy": "☁️",
            "raining": "🌧️",
            "light_rain": "🌦️",
            "storm": "⛈️",
            "snow": "❄️",
            "mist": "🌫️"
        }
    }

See `owmbar(1)` for the full option reference and defaults.

## Configuration

Read from `~/.config/owmbar/config`, created on first run. The file contains an
API key. If `location=ip` is used, the resolved location is cached in `~/.cache/owmbar/last_location` 
and used as a fallback when the IP lookup is unavailable.

| Key          | Default   | Description |
|--------------|-----------|-------------|
| `api_key`    | —         | OpenWeatherMap API key (required) |
| `location`   | `ip`      | `ip` resolves the location from the client IP via the providers in `location-providers` (default: [ipinfo.io](https://ipinfo.io)); `manual` uses `lat`/`lon` below; `city` resolves the `city` key via the geocoding API |
| `location-providers` | `ipinfo` | Comma-separated list of IP geolocation providers tried in order (e.g. `ipinfo,ip-info`); available: `ipinfo`, `ip-info`, `ipdata`, `openipdata`, `hackmyip`, `ipaddress-you`, `ipadresimne` |
| `lat`        | —         | Latitude, required for `location=manual` |
| `lon`        | —         | Longitude, required for `location=manual` |
| `city`       | —         | City name (e.g. `New York`), required for `location=city`; same names resolve to the most populous match — disambiguate with a country code (`Warsaw,US`); state codes are unreliable |
| `units`      | `celsius` | `celsius` or `fahrenheit` temperature units |
| `time-format`| `24`      | `24` or `12` hour time in the tooltip |
| `lang`       | system locale | Language for API descriptions; defaults to the system locale |
| `interval`   | `3600`    | Refresh interval in seconds (max 86400) |
| `timeout`    | `15`      | Network timeout in seconds for DNS resolution, connect and read/write (max 86400) |
| `forecast-date-format` | `%a %d/%m` | Format of the forecast day header (strftime) |
| `last-updated-format`  | —         | Format of the "last updated" timestamp (strftime); empty = default (`dd/mm hh:mm` in 24h mode, `dd/mm h:mm AM/PM` in 12h mode) |
| `forecast-days`  | `3`       | Number of days shown in the tooltip forecast table (`0` hides it, 1–5; the API window typically yields 4 complete days) |
| `forecast-step`  | `3`       | Hours between forecast table rows (`3` or `6`); `6` shows every other 3-hour block |
| `rain-chance`    | `auto`    | `auto` (show if chance is above 0%) or `always`; show rain chance in all forecast cells |
| `forecast-fields` | (none)   | Comma-separated per-block metrics appended to each forecast cell (e.g. `wind,gust,feels-like,humidity`), in the listed order; widens the table |
| `format`       | `%f`   | Custom one-line format using wttr.in-style placeholders (e.g. `%c %t`); empty = default temperature display |
| `tooltip-order`  | all (in order) | Comma-separated list of tooltip fields in display order (e.g. `wind,humidity,pressure,precipitation`); unlisted fields are hidden; empty hides all measurement lines |

Example:

    # ~/.config/owmbar/config
    api_key=abcdef1234567890
    location=ip
    # used only when location=manual
    # lat=40.7128
    # lon=-74.0060
    # used only when location=city
    # city=New York

## Format placeholders

### `--format` / `format` (custom one-line format)

Uses wttr.in-style placeholders; unknown placeholders are kept as-is and
missing data renders empty. Empty value = default temperature display.

| Placeholder | Meaning |
|-------------|---------|
| `%c`        | Weather icon (emoji) |
| `%C`        | Condition text (e.g. `sunny`) |
| `%t`        | Temperature with unit (e.g. `-5°C`) |
| `%f`        | Feels-like temperature with unit |
| `%h`        | Humidity percentage (e.g. `79%`) |
| `%w`        | Wind speed and direction, plus gusts when reported (e.g. `0.9 m/s from WSW, gusts 1.8 m/s`) |
| `%P`        | Pressure in hPa (e.g. `1039 hPa`) |
| `%l`        | Location (city name) |
| `%S`        | Sunrise time |
| `%s`        | Sunset time |
| `%v`        | Visibility in km (e.g. `9.5 km`) |
| `%k`        | Cloud cover percentage (e.g. `75%`) |
| `%m`        | Today's high/low temperature (e.g. `18°C / 14°C`) |
| `%d`        | Dew point for the next 3 hours (e.g. `3°C`) |
| `%p`        | Today's total precipitation in mm (e.g. `4 mm`) |
| `%q`        | Precipitation in the last hour in mm (e.g. `0.3 mm`) |
| `%a`        | Air quality: PM2.5 concentration in µg/m³ and level name, e.g. `12.3 µg/m³ (Fair)` |
| `%A`        | Air quality level name only (e.g. `Fair`) |
| `%r`        | Rain chance for the next 3 hours (e.g. `40%`; `N/A` when there is no forecast data) |
| `%u`        | Last update date and time (e.g. `14/11 14:35`) |

### `--forecast-date-format` / `forecast-date-format` (forecast day header)

Any standard [strftime](https://man7.org/linux/man-pages/man3/strftime.3.html)
directive may be used. Default: `%a %d/%m`.

### `--last-updated-format` / `last-updated-format` (last updated timestamp)

Any standard [strftime](https://man7.org/linux/man-pages/man3/strftime.3.html)
directive may be used (also rendered by the `%u` format placeholder). Default
is `dd/mm hh:mm` in 24h mode and `dd/mm h:mm AM/PM` in 12h mode; note that the
12h default can't be reproduced with strftime since `%I` is zero-padded
(`02:35 PM` instead of `2:35 PM`). If the formatted timestamp does not fit
where it is displayed, it is omitted.

## CSS classes

The `class` key carries a `weather-*` class derived from the weather icon code
(so it stays stable when the description is translated via `lang`). The value
of `alt` is the same word without the `weather-` prefix. Style them directly in
your waybar theme, e.g.:

    .weather-sunny { color: #ffd700; }

| Class                   | Meaning                          | OWM icon codes |
|-------------------------|----------------------------------|----------------|
| `weather-sunny`         | Clear sky                        | 01             |
| `weather-partly_cloudy` | Few clouds                       | 02             |
| `weather-cloudy`        | Clouds (also the fallback for unknown codes) | 03, 04 |
| `weather-raining`       | Rain                             | 09, 72–77, 80–82 |
| `weather-light_rain`    | Light rain                       | 10, 70, 71     |
| `weather-storm`         | Thunderstorm                     | 11, 95, 96, 99 |
| `weather-snow`          | Snow                             | 13             |
| `weather-mist`          | Mist / fog / drizzle             | 45, 48, 50–53  |
| `weather-error`         | API failure (no data)            | —              |

## Compiling (Arch Linux)

Requirements: a C compiler, the OpenSSL development headers, and libm:

```
sudo pacman -S gcc make openssl
```

Build with make:

```
make
make check               # runs the test suite
sudo make install        # installs to /usr/local/bin/owmbar, the man page, and shell completions
```

or directly:

```
cc -O2 -Wall -Wextra -o owmbar src/*.c -lssl -lcrypto -pthread -lm
```

No other dependencies — it uses only libc, libm, and OpenSSL. Use
`PREFIX=$HOME/.local make install` to install under your home directory.
After installing, read the manual with `man owmbar`.
