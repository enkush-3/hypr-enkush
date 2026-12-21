#!/usr/bin/env bash
# Cycle or pick one of the 5 primary color presets via scripts/hypr-config.py.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=common.sh
source "$SCRIPT_DIR/common.sh"

REPO_ROOT="$(hypr_repo_root)"
CLI="$REPO_ROOT/scripts/hypr-config.py"
PRESETS=(electric_violet cobalt_blue cyber_teal ember_peach neon_rose)

mode="${1:-next}"

case "$mode" in
    next)
        current="$(hypr_cfg_get '.theme.primary_preset' 'electric_violet')"
        next_idx=0
        for i in "${!PRESETS[@]}"; do
            if [ "${PRESETS[$i]}" = "$current" ]; then
                next_idx=$(( (i + 1) % ${#PRESETS[@]} ))
                break
            fi
        done
        target="${PRESETS[$next_idx]}"
        python3 "$CLI" preset "$target"
        if command -v notify-send >/dev/null 2>&1; then
            notify-send -t 2000 "Primary Color" "Switched preset to $target"
        fi
        ;;
    menu)
        if ! command -v rofi >/dev/null 2>&1; then
            echo "Error: rofi not installed." >&2
            exit 1
        fi
        current="$(hypr_cfg_get '.theme.primary_preset' 'electric_violet')"
        choice="$(python3 - "$CLI" "$current" <<'PY' | rofi -dmenu -p "PRIMARY" -config "$HYPR_XDG_CONFIG/rofi/theme-picker.rasi"
import sys
from pathlib import Path
repo = Path(sys.argv[1]).resolve().parent.parent
sys.path.insert(0, str(repo))
from engine.schema import list_presets
current = sys.argv[2]
for item in list_presets():
    mark = "●" if item["name"] == current else "○"
    suffix = " (Default)" if item["is_default"] else ""
    print(f"{mark} {item['label']}{suffix}  —  {item['primary']}  [{item['name']}]")
PY
)"
        [ -z "$choice" ] && exit 0
        preset_key="$(printf '%s\n' "$choice" | sed -n 's/.*\[\([a-z0-9_]*\)\].*/\1/p')"
        if [ -n "$preset_key" ]; then
            python3 "$CLI" preset "$preset_key"
            if command -v notify-send >/dev/null 2>&1; then
                notify-send -t 2000 "Primary Color" "Applied preset $preset_key"
            fi
        fi
        ;;
    *)
        python3 "$CLI" preset "$mode"
        ;;
esac
