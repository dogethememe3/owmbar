# owmbar

Weather display for [Waybar](https://github.com/Alexays/Waybar), backed by
[OpenWeatherMap](https://openweathermap.org/).

owmbar shows the current weather in a Waybar custom-script module: icon and
temperature (and feels-like) in the bar, with a tooltip carrying the details (wind,
humidity, pressure, visibility, cloud cover, today's high/low, sunrise, sunset,
last update time) plus a
5-day forecast. It loops on its own, refreshing the data every hour
(configurable via `--interval`).

The forecast covers up to 5 days (default: 3); each day lists all 3-hour blocks with
the temperature and icon (and rain chance when non-zero, precipitation amount
in mm when non-zero). Each day starts from the first block after
midnight (the API grid is aligned to UTC, so the first block is not always
00:00 in your local timezone). Times follow the `--time-format` option
(24-hour or 12-hour).

![owmbar in Waybar with tooltip](img/owmbar.png)

## Configuration

Read from `~/.config/owmbar/config` (KEY=VALUE lines). The file contains an
API key — keep its mode 0600. On first run the directory and a template
config file (empty `api_key`, `location=ip`) are created automatically.

| Key          | Default   | Description |
|--------------|-----------|-------------|
| `api_key`    | —         | OpenWeatherMap API key (required) |
| `location`   | `ip`      | `ip` resolves the location from the client IP via [ipinfo.io](https://ipinfo.io); `manual` uses `lat`/`lon` below |
| `lat`        | —         | Latitude, required for `location=manual` |
| `lon`        | —         | Longitude, required for `location=manual` |
| `units`      | `celsius` | `celsius` or `fahrenheit` temperature units |
| `time-format`| `24`      | `24` or `12` hour time in the tooltip (AM/PM markers follow the system locale) |
| `lang`       | system locale | Language for API descriptions and tooltip labels (e.g. `de`, `pl`); defaults to the system locale (`LC_ALL`/`LANG`) |
| `interval`   | `3600`    | Refresh interval in seconds (max 86400) |
| `timeout`    | `15`      | Network timeout in seconds for DNS resolution, connect and read/write (max 86400) |
| `forecast-date-format` | `%a %d/%m` | Format of the forecast day header (strftime) |
| `forecast-days`  | `3`       | Number of days shown in the tooltip forecast table (`0` hides it, 1–5) |
| `rain-chance`    | `auto`    | `auto` (default) or `always`; show rain chance in all forecast cells |
| `format`       | (empty)   | Custom one-line format using wttr.in-style placeholders (e.g. `%c %t`); empty = default temp/feels-like display |
| `tooltip-order`  | all (in order) | Comma-separated list of tooltip fields in display order (e.g. `wind,humidity,pressure,precipitation`); unlisted fields are hidden; empty hides all measurement lines |

The config file defaults to `~/.config/owmbar/config`; set `XDG_CONFIG_HOME`
to use a different directory. With `location=ip`, the resolved location is
cached in `~/.cache/owmbar/last_location` (the XDG cache directory, overridable
via `XDG_CACHE_HOME`) and used as a fallback when the IP lookup is unavailable.

Example:

    # ~/.config/owmbar/config
    api_key=abcdef1234567890
    location=ip
    # lat=40.7128   # used only when location=manual
    # lon=-74.0060

## Usage

    owmbar [--units celsius|fahrenheit] [--time-format 24|12] [--lang CODE] [--rain-chance auto|always] [--no-forecast] [--refresh] [--no-tooltip] [--forecast-date-format FORMAT] [--format FORMAT] [--plain] [--interval SECONDS] [--timeout SECONDS] [--lat LAT] [--lon LON] [-c, --config PATH] [--once] [--no-errors] [-h, --help]

The current weather is refetched every cycle, but the forecast table is cached
for 3 hours (matching the API's grid update interval) to avoid redundant API
calls. To force a fresh forecast in a running instance, run `owmbar --refresh`
(it signals the instance to refetch immediately and then exits); with
`--once` the flag has no effect.

Intended use is as a Waybar custom module:

    "custom/weather": {
        "format": "{} {icon}",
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

## Format placeholders

### `--format` / `format` (custom one-line format)

Uses wttr.in-style placeholders; unknown placeholders are kept as-is and
missing data renders empty. Empty value = default temperature/feels-like display.

| Placeholder | Meaning |
|-------------|---------|
| `%c`        | Weather icon (emoji) |
| `%C`        | Condition text (e.g. `sunny`) |
| `%t`        | Temperature with unit (e.g. `-5°C`) |
| `%f`        | Feels-like temperature with unit |
| `%h`        | Humidity percentage (e.g. `79%`) |
| `%w`        | Wind speed and direction (e.g. `0.9 m/s from WSW`) |
| `%P`        | Pressure in hPa (e.g. `1039 hPa`) |
| `%l`        | Location (city name) |
| `%S`        | Sunrise time |
| `%s`        | Sunset time |

### `--forecast-date-format` / `forecast-date-format` (forecast day header)

Any standard [strftime](https://man7.org/linux/man-pages/man3/strftime.3.html)
directive may be used. Default: `%a %d/%m`.

| Directive | Meaning |
|-----------|---------|
| `%a`      | Abbreviated weekday name |
| `%A`      | Full weekday name |
| `%b`/`%B` | Abbreviated/full month name |
| `%c`      | Date and time in locale format |
| `%d`      | Day of month (zero-padded) |
| `%H`      | Hour 24h (zero-padded) |
| `%I`      | Hour 12h (zero-padded) |
| `%j`      | Day of year |
| `%m`      | Month (zero-padded) |
| `%M`      | Minute |
| `%p`      | AM/PM |
| `%S`      | Second |
| `%U`      | Week number (Sunday first) |
| `%u`      | Day of week (1=Mon) |
| `%w`      | Day of week (0=Sun) |
| `%W`      | Week number (Monday first) |
| `%x`      | Date in locale format |
| `%X`      | Time in locale format |
| `%y`      | Year without century |
| `%Y`      | Year with century |
| `%%`      | Literal percent |

## Output

One line of JSON per refresh (use `"return-type": "json"` in waybar):

    {"text":"-1°C/-3°C","alt":"snow","feels_like":"-3°C","wind":"2.1 m/s","class":"weather-snow","tooltip":"..."}

| Key          | Description |
|--------------|-------------|
| `text`       | Current temperature and feels-like, e.g. `-1°C/-3°C` |
| `alt`        | Weather word (e.g. `snow`) resolved to an icon via waybar's `format-icons` |
| `feels_like` | Feels-like temperature with unit, e.g. `-3°C` or `-25°F` |
| `wind`       | Wind speed with unit, e.g. `2.1 m/s` or `1.3 mph`; empty string when unavailable or 0 |
| `class`      | CSS class, e.g. `weather-snow` |
| `tooltip`    | HTML tooltip: description, wind, humidity, pressure, visibility, cloud cover, high/low, sunrise, sunset, today's precipitation total, last update time, and the forecast table (with a daily high/low row) |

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

## Compilation

Requires `libc`, the OpenSSL development headers, and libm (on Arch Linux:
`pacman -S gcc make openssl`).

    make            # builds ./owmbar
    make install    # installs to /usr/local/bin/owmbar and the man page
                    # (needs root; override with PREFIX=$HOME/.local)

Or by hand:

    cc -O2 -Wall -Wextra -o owmbar src/*.c -lssl -lcrypto -pthread -lm
