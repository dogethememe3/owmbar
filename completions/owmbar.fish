# Fish completions for owmbar.
# Install to: $(PREFIX)/share/fish/vendor_completions.d/owmbar.fish

# owmbar does not take files except for --config; disable file completion
# globally and re-enable it only for --config.
complete -c owmbar -f

# Boolean flags (no argument).
complete -c owmbar -l no-forecast -d "Do not show the forecast table"
complete -c owmbar -l refresh -d "Signal the running instance to refresh and exit"
complete -c owmbar -l plain -d "Print plain text instead of JSON"
complete -c owmbar -l no-tooltip -d "Do not show the tooltip"
complete -c owmbar -l once -d "Fetch once and exit"
complete -c owmbar -l no-errors -d "Do not print any error output"
complete -c owmbar -s h -l help -d "Show this help"

# Options with fixed-choice values.
complete -c owmbar -l units -x -a "celsius fahrenheit" -d "Temperature units"
complete -c owmbar -l time-format -x -a "12 24" -d "24-hour (default) or 12-hour time"
complete -c owmbar -l rain-chance -x -a "auto always" -d "Show rain chance in forecast cells"
complete -c owmbar -l forecast-step -x -a "3 6" -d "Hours between forecast table rows"

# Options with free-text values.
complete -c owmbar -l lang -x -d "Language for API descriptions and tooltip labels"
complete -c owmbar -l interval -x -d "Refresh interval in seconds"
complete -c owmbar -l timeout -x -d "Network timeout in seconds"
complete -c owmbar -l forecast-date-format -x -d "strftime format of the forecast day header"
complete -c owmbar -l last-updated-format -x -d "strftime format of the last updated timestamp"
complete -c owmbar -l format -x -d "Custom one-line format (wttr.in-style)"
complete -c owmbar -l lat -x -d "Latitude"
complete -c owmbar -l lon -x -d "Longitude"
complete -c owmbar -l tooltip-order -x -d "Comma-separated list of tooltip fields"
complete -c owmbar -l forecast-fields -x -d "Comma-separated per-block metrics in the table"

# Option with a file path.
complete -c owmbar -s c -l config -r -F -d "Config file"
