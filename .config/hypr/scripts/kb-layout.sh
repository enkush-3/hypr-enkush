#!/usr/bin/env bash
# Keyboard layout + Caps Lock indicator & toggle script.
# Emits strictly: en, EN, mn, MN.
# Modes: --waybar | --plain | toggle | --test <layout> <0|1>
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=common.sh
source "$SCRIPT_DIR/common.sh"

format_code() {
    local layout_raw="$1"
    local caps="$2"
    local low
    low="$(printf '%s' "$layout_raw" | tr '[:upper:]' '[:lower:]')"
    local base="en"
    case "$low" in
        *mongol*|mn|mon*) base="mn" ;;
        *english*|*us*|en*) base="en" ;;
        *) base="en" ;;
    esac
    if [ "$caps" = "1" ] || [ "$caps" = "true" ] || [ "$caps" = "on" ]; then
        printf '%s' "$base" | tr '[:lower:]' '[:upper:]'
    else
        printf '%s' "$base"
    fi
}

detect_caps_sysfs() {
    local led
    for led in /sys/class/leds/*capslock*/brightness; do
        if [ -r "$led" ]; then
            local val
            val="$(cat "$led" 2>/dev/null || printf '0')"
            if [ "$val" = "1" ]; then
                printf '1'
                return 0
            fi
        fi
    done
    printf '0'
}

read_live_state() {
    local layout="English (US)"
    local caps="0"
    if hypr_is_live && command -v jq >/dev/null 2>&1; then
        local info
        info="$(hyprctl devices -j 2>/dev/null | jq -r '
            (.keyboards | map(select(.main == true)) | first) // (.keyboards | first) |
            "\(.active_keymap // "English (US)")\t\(.capsLock // false)"
        ' 2>/dev/null || true)"
        if [ -n "$info" ]; then
            layout="${info%%$'\t'*}"
            local caps_bool="${info#*$'\t'}"
            if [ "$caps_bool" = "true" ]; then
                caps="1"
            else
                caps="$(detect_caps_sysfs)"
            fi
        else
            caps="$(detect_caps_sysfs)"
        fi
    else
        caps="$(detect_caps_sysfs)"
    fi
    printf '%s\t%s\n' "$layout" "$caps"
}

mode="${1:---plain}"
case "$mode" in
    --test)
        if [ "$#" -lt 3 ]; then
            echo "Usage: $0 --test <layout> <0|1>" >&2
            exit 2
        fi
        code="$(format_code "$2" "$3")"
        printf '%s\n' "$code"
        ;;
    toggle)
        if hypr_is_live; then
            hyprctl switchxkblayout all next >/dev/null 2>&1 || true
            # Refresh Waybar custom/kblayout immediately.
            pkill -RTMIN+8 -x waybar 2>/dev/null || true
        fi
        ;;
    --waybar)
        state="$(read_live_state)"
        layout="${state%%$'\t'*}"
        caps="${state#*$'\t'}"
        code="$(format_code "$layout" "$caps")"
        cls="caps-off"
        caps_txt="OFF"
        if [ "$code" = "EN" ] || [ "$code" = "MN" ]; then
            cls="caps-on"
            caps_txt="ON"
        fi
        tooltip="Layout: ${layout} | Caps Lock: ${caps_txt} (Alt+Shift / Super+Space)"
        if command -v jq >/dev/null 2>&1; then
            jq -nc --arg text "$code" --arg cls "$cls" --arg tip "$tooltip" \
                '{text: $text, class: $cls, tooltip: $tip}'
        else
            printf '{"text":"%s","class":"%s","tooltip":"%s"}\n' "$code" "$cls" "$tooltip"
        fi
        ;;
    --plain|*)
        state="$(read_live_state)"
        layout="${state%%$'\t'*}"
        caps="${state#*$'\t'}"
        format_code "$layout" "$caps"
        printf '\n'
        ;;
esac
