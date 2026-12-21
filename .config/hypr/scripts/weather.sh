#!/usr/bin/env bash
# Cached non-blocking weather indicator with monochrome Nerd Font glyphs (zero emojis).
# Queries wttr.in condition text + temp (%C|%t) instead of %c so no color emoji appears.
# Modes: --waybar | --lock | --plain
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=common.sh
source "$SCRIPT_DIR/common.sh"

city="$(hypr_cfg_get '.widgets.weather_city' 'Ulaanbaatar')"
cache_file="$HYPR_CACHE_DIR/weather.cache"
max_age=1800
mode="${1:---plain}"

mkdir -p "$HYPR_CACHE_DIR" 2>/dev/null || true

# Verified JetBrainsMono Nerd Font monochrome glyphs.
ICON_NIGHT="󰖔"
ICON_SUN="󰖙"
ICON_PARTLY="󰖕"
ICON_CLOUD="󰖐"
ICON_RAIN="󰖗"
ICON_SNOW="󰖘"
ICON_STORM="󰖓"
ICON_FOG="󰖑"
ICON_WIND="󰖝"

pick_icon() {
    local cond_low
    cond_low="$(printf '%s' "$1" | tr '[:upper:]' '[:lower:]')"
    local hour
    hour="$(date +%H)"
    hour=$((10#$hour))
    case "$cond_low" in
        *thunder*|*storm*) printf '%s' "$ICON_STORM" ;;
        *snow*|*sleet*|*blizzard*|*ice*|*freezing*|*flurr*) printf '%s' "$ICON_SNOW" ;;
        *rain*|*drizzle*|*shower*) printf '%s' "$ICON_RAIN" ;;
        *fog*|*mist*|*haze*|*smoke*) printf '%s' "$ICON_FOG" ;;
        *wind*|*gale*|*breez*) printf '%s' "$ICON_WIND" ;;
        *partly*|*scattered*) printf '%s' "$ICON_PARTLY" ;;
        *cloud*|*overcast*) printf '%s' "$ICON_CLOUD" ;;
        *clear*|*sunny*|*fair*)
            if [ "$hour" -ge 7 ] && [ "$hour" -lt 19 ]; then
                printf '%s' "$ICON_SUN"
            else
                printf '%s' "$ICON_NIGHT"
            fi
            ;;
        *)
            if [ "$hour" -ge 7 ] && [ "$hour" -lt 19 ]; then
                printf '%s' "$ICON_SUN"
            else
                printf '%s' "$ICON_NIGHT"
            fi
            ;;
    esac
}

is_clean_cache() {
    local val="$1"
    # Reject empty or legacy emoji-bearing cache entries so they self-heal.
    [ -n "$val" ] || return 1
    python3 -c 'import re, sys; s = sys.argv[1]; sys.exit(1 if re.search(r"[\U0001F300-\U0001FAFF\u2600-\u27BF]", s) else 0)' "$val" 2>/dev/null
}

cached=""
if [ -f "$cache_file" ]; then
    cached="$(head -n 1 "$cache_file" 2>/dev/null || true)"
    if ! is_clean_cache "$cached"; then
        cached=""
    fi
fi

now="$(date +%s)"
mtime=0
if [ -f "$cache_file" ]; then
    mtime="$(stat -c %Y "$cache_file" 2>/dev/null || printf '0')"
fi

if [ -z "$cached" ] || [ $((now - mtime)) -ge "$max_age" ]; then
    if command -v curl >/dev/null 2>&1; then
        city_enc="${city// /%20}"
        raw="$(curl -fsS --max-time 3 "https://wttr.in/${city_enc}?format=%C|%t" 2>/dev/null || true)"
        raw="$(printf '%s' "$raw" | tr -d '\r\n' | sed 's/  */ /g; s/^ //; s/ $//')"
        if [ -n "$raw" ] && [[ "$raw" == *"|"* ]] && [ "${#raw}" -le 48 ]; then
            cond="${raw%%|*}"
            temp="${raw#*|}"
            temp="${temp#+}"
            glyph="$(pick_icon "$cond")"
            cached="${glyph} ${temp}"
            printf '%s\n' "$cached" > "$cache_file" 2>/dev/null || true
        fi
    fi
fi

if [ -z "$cached" ]; then
    cached="${ICON_NIGHT} --°C"
fi

case "$mode" in
    --waybar)
        tip="Weather — ${city}"
        if command -v jq >/dev/null 2>&1; then
            jq -nc --arg text "$cached" --arg tip "$tip" '{text: $text, tooltip: $tip}'
        else
            printf '{"text":"%s","tooltip":"%s"}\n' "$cached" "$tip"
        fi
        ;;
    --lock|--plain|*)
        printf '%s\n' "$cached"
        ;;
esac
