#!/usr/bin/env bash
# Resolves Zen Browser across native binary, /opt/zen/zen, and Flatpak.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=common.sh
source "$SCRIPT_DIR/common.sh"

configured="$(hypr_cfg_get '.apps.browser' 'zen-browser')"

if command -v "$configured" >/dev/null 2>&1; then
    exec "$configured" "$@"
fi

for candidate in zen-browser zen /opt/zen/zen; do
    if command -v "$candidate" >/dev/null 2>&1; then
        exec "$candidate" "$@"
    fi
    if [ -x "$candidate" ]; then
        exec "$candidate" "$@"
    fi
done

if command -v flatpak >/dev/null 2>&1; then
    if flatpak info app.zen_browser.zen >/dev/null 2>&1; then
        exec flatpak run app.zen_browser.zen "$@"
    fi
fi

if command -v notify-send >/dev/null 2>&1; then
    notify-send -u normal "Browser Not Found" \
        "Zen Browser was not found (checked zen-browser, zen, /opt/zen/zen, and Flatpak app.zen_browser.zen)."
fi
echo "Error: Zen Browser not found." >&2
exit 1
