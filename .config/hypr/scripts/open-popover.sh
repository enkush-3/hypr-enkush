#!/usr/bin/env bash
# Toggles persistent local top-right GTK4 layer-shell popovers (Wi-Fi / BT / Audio).
# Detaches cleanly via setsid so Waybar on-click never kills or blocks the popover.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=common.sh
source "$SCRIPT_DIR/common.sh"

mode="${1:-wifi}"
case "$mode" in
    wifi|bluetooth|audio) ;;
    *)
        echo "Usage: $0 {wifi|bluetooth|audio}" >&2
        exit 2
        ;;
esac

pidfile="$HYPR_XDG_RUNTIME/hypr-popover-${mode}.pid"
was_same_open=0

close_pidfile() {
    local pf="$1"
    if [ -f "$pf" ]; then
        local pid
        pid="$(cat "$pf" 2>/dev/null || true)"
        rm -f "$pf"
        if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
            kill -TERM "$pid" 2>/dev/null || true
            return 0
        fi
    fi
    return 1
}

# Close matching popover (toggle behavior).
if close_pidfile "$pidfile"; then
    was_same_open=1
fi

# Close any other open popover (mutual exclusion).
for other in wifi bluetooth audio; do
    if [ "$other" != "$mode" ]; then
        close_pidfile "$HYPR_XDG_RUNTIME/hypr-popover-${other}.pid" || true
    fi
done
close_pidfile "$HYPR_XDG_RUNTIME/hypr-popover.pid" || true

# Close SwayNC control center so top-right modals never stack.
if command -v swaync-client >/dev/null 2>&1; then
    swaync-client -cp >/dev/null 2>&1 || true
fi

# Clicking the same icon again toggles it closed cleanly.
if [ "$was_same_open" -eq 1 ]; then
    exit 0
fi

repo_root="$(hypr_repo_root)"
pop_bin="$repo_root/apps/popovers/hypr-popover"
if [ ! -x "$pop_bin" ]; then
    echo "Error: hypr-popover not found or not executable at $pop_bin (run apps/popovers/build.sh)" >&2
    exit 1
fi

# Detach completely from Waybar's click process (libgtk4-layer-shell is linked natively).
if command -v setsid >/dev/null 2>&1; then
    setsid -f "$pop_bin" --mode "$mode" >/tmp/hypr-popover.log 2>&1
else
    nohup "$pop_bin" --mode "$mode" >/tmp/hypr-popover.log 2>&1 </dev/null &
fi
exit 0
