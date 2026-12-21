#!/usr/bin/env bash
# Launches configured system monitor with clean fallback to htop or top.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=common.sh
source "$SCRIPT_DIR/common.sh"

cmd="${1:-$(hypr_cfg_get '.apps.system_monitor' 'kitty -e btop')}"
term="$(hypr_cfg_get '.apps.terminal' 'kitty')"

# Check if configured command references btop/htop and fall back cleanly.
case "$cmd" in
    *btop*)
        if ! command -v btop >/dev/null 2>&1; then
            if command -v htop >/dev/null 2>&1; then
                exec "$term" -e htop
            fi
            exec "$term" -e top
        fi
        ;;
    *htop*)
        if ! command -v htop >/dev/null 2>&1; then
            exec "$term" -e top
        fi
        ;;
esac

# shellcheck disable=SC2086
exec $cmd
