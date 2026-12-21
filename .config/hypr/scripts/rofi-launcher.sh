#!/usr/bin/env bash
# Launches Rofi drun modal with Hyprland-only icon overrides and toggle behavior.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=common.sh
source "$SCRIPT_DIR/common.sh"

if pgrep -x rofi >/dev/null 2>&1; then
    pkill -x rofi 2>/dev/null || true
    exit 0
fi

for pf in "$HYPR_XDG_RUNTIME/hypr-powermenu.pid" "$HYPR_XDG_RUNTIME"/hypr-popover-*.pid "$HYPR_XDG_RUNTIME/hypr-popover.pid"; do
    if [ -f "$pf" ]; then
        pid="$(cat "$pf" 2>/dev/null || true)"
        rm -f "$pf"
        if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
            kill -TERM "$pid" 2>/dev/null || true
        fi
    fi
done

exec rofi -show drun -config "$HYPR_XDG_CONFIG/rofi/config.rasi"
