# owmbar

Weather display for [Waybar](https://github.com/Alexays/Waybar), backed by
[OpenWeatherMap](https://openweathermap.org/).

## Purpose

owmbar shows the current weather in a Waybar custom-script module: icon and
temperature in the bar, with a tooltip carrying the details (feels-like, wind,
humidity, city, observation time) plus a 3-day forecast. It loops on its own,
refreshing the data every hour (configurable via `--interval`).

Bar text (minimal):

    ❄️ -1°C

Tooltip:

    <b>snow</b>
    Feels like: -3°C
    Wind: 1.3 m/s
    Humidity: 84%
    Observed: 00:15
    Forecast:
    Fri:
      00: -1°C ❄️
      03: -1°C ❄️
      06: -2°C ❄️
      09: -3°C ❄️
      12: -2°C ❄️
      15: -2°C ❄️
      18: -2°C ❄️
      21: -2°C ❄️
    Sat:
      00: -2°C ☁️
      03: -3°C ☁️
      06: -4°C ☁️
      09: -4°C ☁️
      12: -3°C ☀️
      15: -6°C ☀️
      18: -7°C ☀️
      21: -7°C ☀️
    Sun:
      00: -9°C ☁️
      03: -8°C ☁️
      06: -8°C ☁️
      09: -6°C 🌤️
      12: -5°C 🌤️
      15: -7°C ☁️
      18: -8°C ☁️
      21: -9°C ☁️

The forecast covers the next 3 days; each day lists all 3-hour blocks with
the temperature and icon. Each day starts from the first block after
midnight (the API grid is aligned to UTC, so the first block is not always
00:00 in your local timezone). Times follow the `--time-format` option
(24-hour or 12-hour).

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
| `time-format`| `24`      | `24` or `12` hour time in the tooltip |
| `interval`   | `3600`    | Refresh interval in seconds |

With `location=ip`, the resolved location is cached in
`~/.config/owmbar/last_location` and used as a fallback when the IP lookup
is unavailable.

Example:

    # ~/.config/owmbar/config
    api_key=abcdef1234567890
    location=ip
    # lat=40.7128   # used only when location=manual
    # lon=-74.0060

## Usage

    owmbar [--units celsius|fahrenheit] [--time-format 24|12] [--interval SECONDS] [--config PATH] [-F] [-A] [-h]

Intended use is as a Waybar custom module:

    "custom/weather": {
        "format": "{}",
        "tooltip": true,
        "restart-interval": 60,
        "exec": "owmbar --units celsius --time-format 24 --interval 3600",
        "exec-if": "which owmbar",
        "return-type": "json"
    }

See `owmbar(1)` for the full option reference and defaults.

## Compilation

Requires only `libc` and the OpenSSL development headers
(`libssl-dev` / `libcrypto-dev` on Debian/Ubuntu).

    make            # builds ./owmbar
    make install    # installs to ~/.local/bin/owmbar and the man page

Or by hand:

    cc -O2 -Wall -Wextra -o owmbar owmbar.c -lssl -lcrypto
