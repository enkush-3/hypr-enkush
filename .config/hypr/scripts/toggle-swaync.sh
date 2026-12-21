#!/usr/bin/env bash
# Toggle SwayNC control center while closing any open Wi-Fi/Bluetooth popovers.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=common.sh
source "$SCRIPT_DIR/common.sh"

for pf in "$HYPR_XDG_RUNTIME"/hypr-popover-*.pid "$HYPR_XDG_RUNTIME"/hypr-popover.pid; do
    if [ -f "$pf" ]; then
        pid="$(cat "$pf" 2>/dev/null || true)"
        if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
            kill -TERM "$pid" 2>/dev/null || true
        fi
        rm -f "$pf"
    fi
done

if command -v swaync-client >/dev/null 2>&1; then
    exec swaync-client -t -sw
fi
