#compdef owmbar
# Zsh completions for owmbar.
# Install to: $(PREFIX)/share/zsh/site-functions/_owmbar
# Zsh loads it automatically when the file is in $fpath (compdef directory).

_owmbar() {
    local cur prev
    cur="${words[CURWORD]}"
    prev="${words[PREVTWORD]}"

    local flags=(
        --units --time-format --lang --interval --timeout
        --config --lat --lon --forecast-date-format --last-updated-format --format
        --rain-chance --tooltip-order --forecast-fields --forecast-step
        --no-forecast --refresh --plain --no-tooltip --once --no-errors --help
    )
    local all_flags=("${flags[@]}" -c -h)
    local value_opts=(--units --time-format --lang --interval --timeout \
        --config --lat --lon --forecast-date-format --last-updated-format --format \
        --rain-chance --tooltip-order --forecast-fields --forecast-step -c)

    # Is the previous word an option that expects a value?
    local prev_is_value_opt=0
    local opt
    for opt in "${value_opts[@]}"; do
        if [[ "$prev" == "$opt" ]]; then
            prev_is_value_opt=1
            break
        fi
    done

    # A word starting with "-" is always a flag name.
    if [[ "$cur" == -* ]]; then
        compadd -a all_flags
        return
    fi

    # An empty word: complete flag names unless we expect a value for the
    # previous option.
    if [[ -z "$cur" && "$prev_is_value_opt" -eq 0 ]]; then
        compadd -a all_flags
        return
    fi

    # Complete the value of the previous option.
    if [[ "$prev_is_value_opt" -eq 1 ]]; then
        case "$prev" in
            --units)
                compadd celsius fahrenheit
                ;;
            --time-format)
                compadd 12 24
                ;;
            --rain-chance)
                compadd auto always
                ;;
            --forecast-step)
                compadd 3 6
                ;;
            --config|-c)
                # A bare compadd adds no matches; use the standard file
                # completion function to complete paths for --config.
                _files
                ;;
        esac
    fi
}
