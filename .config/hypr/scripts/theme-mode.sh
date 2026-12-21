#!/usr/bin/env bash
# Waybar custom/theme-mode indicator using monochrome Nerd Font glyphs (no emojis).
# Dark mode active: nf-md-weather_night (U+F0594)
# Light mode active: nf-md-weather_sunny (U+F0599)
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=common.sh
source "$SCRIPT_DIR/common.sh"

mode="$(hypr_cfg_get '.theme.mode' 'dark')"
if [ "$mode" = "light" ]; then
    glyph="󰖙"
    cls="mode-light"
    tip="Mode: Light — click to switch to Dark"
else
    glyph="󰖔"
    cls="mode-dark"
    tip="Mode: Dark — click to switch to Light"
fi

case "${1:---waybar}" in
    --waybar)
        if command -v jq >/dev/null 2>&1; then
            jq -nc --arg text "$glyph" --arg cls "$cls" --arg tip "$tip" \
                '{text: $text, class: $cls, tooltip: $tip}'
        else
            printf '{"text":"%s","class":"%s","tooltip":"%s"}\n' "$glyph" "$cls" "$tip"
        fi
        ;;
    --plain|*)
        printf '%s\n' "$mode"
        ;;
esac
