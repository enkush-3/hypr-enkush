#!/usr/bin/env bash
# Compact offline-safe status labels for Hyprlock bottom bar.
# Modes: wifi | battery | audio
set -euo pipefail

mode="${1:-wifi}"

case "$mode" in
    wifi)
        if command -v nmcli >/dev/null 2>&1; then
            sig="$(nmcli -t -f IN-USE,SIGNAL dev wifi list --rescan no 2>/dev/null | awk -F: '$1=="*"{print $2; exit}' || true)"
            if [ -n "$sig" ]; then
                printf '󰤨 %s%%\n' "$sig"
                exit 0
            fi
        fi
        printf '󰤭 --%%\n'
        ;;
    battery)
        for bat in /sys/class/power_supply/BAT*; do
            if [ -r "$bat/capacity" ]; then
                cap="$(cat "$bat/capacity" 2>/dev/null || printf '0')"
                stat="$(cat "$bat/status" 2>/dev/null || printf 'Discharging')"
                if [ "$stat" = "Charging" ]; then
                    printf '󰂄 %s%%\n' "$cap"
                else
                    printf '󰁹 %s%%\n' "$cap"
                fi
                exit 0
            fi
        done
        printf '󰚥 AC\n'
        ;;
    audio)
        if command -v wpctl >/dev/null 2>&1; then
            out="$(wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null || true)"
            if printf '%s' "$out" | grep -q 'MUTED'; then
                printf '󰖁\n'
                exit 0
            fi
        fi
        printf '󰕾\n'
        ;;
    *)
        printf '\n'
        ;;
esac
