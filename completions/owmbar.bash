# Bash completions for owmbar.
# Install to: $(PREFIX)/share/bash-completion/completions/owmbar

# Print the words of a space-separated list that start with the given
# prefix. (compgen -W misparses words that start with "-".)
_owmbar_complete_list() {
    local w
    for w in $1; do
        [[ "$w" == "$2"* ]] && printf '%s\n' "$w"
    done
}

_owmbar() {
    local cur prev
    cur="${COMP_WORDS[COMP_CWORD]}"
    prev="${COMP_WORDS[COMP_CWORD - 1]}"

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

    # A word starting with "-" is a flag name; an empty word completes
    # flag names unless the previous option expects a value.
    if [[ "$cur" == -* || ( -z "$cur" && "$prev_is_value_opt" -eq 0 ) ]]; then
        _owmbar_complete_list "${all_flags[*]}" "$cur"
        return 0
    fi

    # Complete the value of the previous option.
    if [[ "$prev_is_value_opt" -eq 1 ]]; then
        case "$prev" in
            --units)
                _owmbar_complete_list "celsius fahrenheit" "$cur"
                ;;
            --time-format)
                _owmbar_complete_list "12 24" "$cur"
                ;;
            --rain-chance)
                _owmbar_complete_list "auto always" "$cur"
                ;;
            --forecast-step)
                _owmbar_complete_list "3 6" "$cur"
                ;;
            --config|-c)
                compgen -f "$cur"
                ;;
        esac
    fi
    return 0
}

complete -F _owmbar owmbar
