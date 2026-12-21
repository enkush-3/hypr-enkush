#!/usr/bin/env bash
# Universal Super+C smart close handler.
# Priority: Active Screenshot/Freeze -> Power Menu -> Rofi -> Local Popovers
#           -> SwayNC CC -> Hypr Settings -> Active window.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=common.sh
source "$SCRIPT_DIR/common.sh"

close_pidfile() {
    local pidfile="$1"
    if [ -f "$pidfile" ]; then
        local pid
        pid="$(cat "$pidfile" 2>/dev/null || true)"
        rm -f "$pidfile"
        if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
            kill -TERM "$pid" 2>/dev/null || true
            return 0
        fi
    fi
    return 1
}

# 0. Active screenshot / freeze-frame overlay (never saves file or touches clipboard).
ss_state="$HYPR_XDG_RUNTIME/hypr-screenshot.state"
if [ -f "$ss_state" ]; then
    ss_session="$(awk -F= '/^SESSION_PID=/{print $2}' "$ss_state" 2>/dev/null || true)"
    ss_overlay="$(awk -F= '/^OVERLAY_PID=/{print $2}' "$ss_state" 2>/dev/null || true)"
    ss_freeze="$(awk -F= '/^FREEZE_PNG=/{print $2}' "$ss_state" 2>/dev/null || true)"
    ss_out="$(awk -F= '/^OUT_FILE=/{print $2}' "$ss_state" 2>/dev/null || true)"
    rm -f "$ss_state"
    for pid in "$ss_overlay" "$ss_session"; do
        if [ -n "$pid" ] && [ "$pid" != "$$" ] && [ "$pid" != "$PPID" ] && kill -0 "$pid" 2>/dev/null; then
            kill -TERM "$pid" 2>/dev/null || true
        fi
    done
    pkill -TERM -x slurp 2>/dev/null || true
    [ -n "$ss_freeze" ] && rm -f "$ss_freeze"
    # Remove any partially written output from the canceled session.
    [ -n "$ss_out" ] && rm -f "$ss_out"
    exit 0
fi
if pgrep -f '^(/[^ ]*/)?python3 .*apps/screenshot/freeze_overlay\.py' >/dev/null 2>&1 || pgrep -x slurp >/dev/null 2>&1; then
    pkill -TERM -x slurp 2>/dev/null || true
    pkill -TERM -f '^(/[^ ]*/)?python3 .*apps/screenshot/freeze_overlay\.py' 2>/dev/null || true
    rm -f "$HYPR_XDG_RUNTIME"/hypr-freeze-*.png
    exit 0
fi

# 1. Power Menu modal (cancels countdown safely).
if close_pidfile "$HYPR_XDG_RUNTIME/hypr-powermenu.pid"; then
    exit 0
fi
if pgrep -f 'apps/powermenu/powermenu\.py' >/dev/null 2>&1; then
    pkill -TERM -f 'apps/powermenu/powermenu\.py' 2>/dev/null || true
    exit 0
fi

# 2. Rofi modal.
if pgrep -x rofi >/dev/null 2>&1; then
    pkill -x rofi 2>/dev/null || true
    exit 0
fi

# 3. Local top-right quick popovers (Wi-Fi / Bluetooth / Audio).
closed_pop=0
for pf in "$HYPR_XDG_RUNTIME"/hypr-popover-*.pid "$HYPR_XDG_RUNTIME/hypr-popover.pid"; do
    if close_pidfile "$pf"; then
        closed_pop=1
    fi
done
if [ "$closed_pop" -eq 1 ]; then
    exit 0
fi
if pgrep -f 'apps/popovers/quick_popover\.py' >/dev/null 2>&1; then
    pkill -TERM -f 'apps/popovers/quick_popover\.py' 2>/dev/null || true
    exit 0
fi

# 4. SwayNC control center (only if mapped).
if hypr_is_live && command -v jq >/dev/null 2>&1 && command -v swaync-client >/dev/null 2>&1; then
    if hyprctl layers -j 2>/dev/null | jq -e '
        .. | objects | select(.namespace? == "swaync-control-center")
    ' >/dev/null 2>&1; then
        swaync-client -cp >/dev/null 2>&1 || true
        exit 0
    fi
fi

# 5. Hypr Settings modal or 6. active window.
if hypr_is_live; then
    if command -v jq >/dev/null 2>&1; then
        active_class="$(hyprctl activewindow -j 2>/dev/null | jq -r '.class // empty' || true)"
        active_addr="$(hyprctl activewindow -j 2>/dev/null | jq -r '.address // empty' || true)"
        case "$active_class" in
            org.enkush.hyprsettings|hyprland-settings)
                if [ -n "$active_addr" ]; then
                    hyprctl dispatch closewindow "address:$active_addr" >/dev/null 2>&1 || hyprctl dispatch killactive >/dev/null 2>&1 || true
                    exit 0
                fi
                ;;
        esac
    fi
    hyprctl dispatch killactive >/dev/null 2>&1 || true
fi
