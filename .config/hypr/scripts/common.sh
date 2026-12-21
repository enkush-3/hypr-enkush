#!/usr/bin/env bash
# Shared environment helpers for hyprland-enkush scripts.
# Never hardcode /home/<username>; always use $HOME and XDG variables.

export PATH="$HOME/.local/bin:/usr/local/bin:$PATH"

HYPR_XDG_CONFIG="${XDG_CONFIG_HOME:-$HOME/.config}"
HYPR_XDG_CACHE="${XDG_CACHE_HOME:-$HOME/.cache}"
HYPR_XDG_DATA="${XDG_DATA_HOME:-$HOME/.local/share}"
HYPR_XDG_RUNTIME="${XDG_RUNTIME_DIR:-/tmp}"

# Hyprland-only icon override directory (never touches GNOME dconf/gsettings).
HYPR_ICON_DATA_DIR="$HYPR_XDG_DATA/hyprland-enkush"
if [ -d "$HYPR_ICON_DATA_DIR/applications" ]; then
    case ":${XDG_DATA_DIRS:-/usr/local/share:/usr/share}:" in
        *":$HYPR_ICON_DATA_DIR:"*) ;;
        *) export XDG_DATA_DIRS="$HYPR_ICON_DATA_DIR:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}" ;;
    esac
fi

HYPR_CACHE_DIR="$HYPR_XDG_CACHE/hyprland-enkush"
HYPR_RUNTIME_JSON="$HYPR_XDG_CONFIG/hypr/runtime-config.json"

# Fallback to repo-local runtime-config.json when running straight from the repo.
if [ ! -f "$HYPR_RUNTIME_JSON" ]; then
    _script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
    if [ -f "$_script_dir/../runtime-config.json" ]; then
        HYPR_RUNTIME_JSON="$_script_dir/../runtime-config.json"
    fi
fi

hypr_repo_root() {
    local real_dir
    real_dir="$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")" && pwd)"
    (cd "$real_dir/../../.." && pwd)
}

hypr_cfg_get() {
    local jq_expr="$1"
    local default_val="${2:-}"
    if [ -f "$HYPR_RUNTIME_JSON" ] && command -v jq >/dev/null 2>&1; then
        local out
        out="$(jq -r "$jq_expr // empty" "$HYPR_RUNTIME_JSON" 2>/dev/null || true)"
        if [ -n "$out" ]; then
            printf '%s\n' "$out"
            return 0
        fi
    fi
    printf '%s\n' "$default_val"
}

hypr_is_live() {
    [ -n "${HYPRLAND_INSTANCE_SIGNATURE:-}" ] && command -v hyprctl >/dev/null 2>&1
}

hypr_expand_home() {
    local raw="$1"
    raw="${raw//\$HOME/$HOME}"
    if [ "${raw#\~/}" != "$raw" ]; then
        raw="$HOME/${raw#\~/}"
    fi
    printf '%s\n' "$raw"
}
