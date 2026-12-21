#!/usr/bin/env bash
# Freeze-frame screenshot helper with guaranteed Super+C cancel cleanup.
# Uses a fullscreen gtk4-layer-shell overlay of the frozen grim PNG (no SIGSTOP).
# Modes: region | full | edit
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=common.sh
source "$SCRIPT_DIR/common.sh"

mode="${1:-region}"
out_dir="${XDG_PICTURES_DIR:-$HOME/Pictures}/Screenshots"
state_file="$HYPR_XDG_RUNTIME/hypr-screenshot.state"
freeze_png="$HYPR_XDG_RUNTIME/hypr-freeze-$$.png"
out_file="$out_dir/$(date +'%Y-%m-%d_%H-%M-%S').png"
overlay_pid=""
canceled=0

cleanup() {
    if [ -n "$overlay_pid" ] && kill -0 "$overlay_pid" 2>/dev/null; then
        kill -TERM "$overlay_pid" 2>/dev/null || true
    fi
    rm -f "$freeze_png"
    if [ -f "$state_file" ]; then
        local spid
        spid="$(awk -F= '/^SESSION_PID=/{print $2}' "$state_file" 2>/dev/null || true)"
        if [ -z "$spid" ] || [ "$spid" = "$$" ]; then
            rm -f "$state_file"
        fi
    fi
}

on_cancel() {
    canceled=1
    rm -f "$out_file"
    cleanup
    exit 130
}

trap cleanup EXIT
trap on_cancel INT TERM

write_state() {
    cat > "$state_file" <<EOF
SESSION_PID=$$
OVERLAY_PID=${overlay_pid}
FREEZE_PNG=${freeze_png}
OUT_FILE=${out_file}
EOF
}

resolve_layer_shell() {
    local lib=""
    if command -v ldconfig >/dev/null 2>&1; then
        lib="$(ldconfig -p 2>/dev/null | awk '/libgtk4-layer-shell\.so\.0/{print $NF; exit}' || true)"
    fi
    if [ -z "$lib" ] && [ -f /usr/lib/x86_64-linux-gnu/libgtk4-layer-shell.so.0 ]; then
        lib="/usr/lib/x86_64-linux-gnu/libgtk4-layer-shell.so.0"
    fi
    printf '%s\n' "$lib"
}

run_freeze_select() {
    local repo_root overlay_script ls_lib
    repo_root="$(hypr_repo_root)"
    overlay_script="$repo_root/apps/screenshot/freeze_overlay.py"
    mkdir -p "$HYPR_XDG_RUNTIME"
    write_state

    # Capture single frozen frame immediately before showing overlay.
    grim "$freeze_png"
    [ "$canceled" -eq 1 ] && exit 130

    if [ -f "$overlay_script" ]; then
        ls_lib="$(resolve_layer_shell)"
        if [ -n "$ls_lib" ]; then
            LD_PRELOAD="${ls_lib}${LD_PRELOAD:+:$LD_PRELOAD}" \
                python3 "$overlay_script" --image "$freeze_png" --out "$out_file" >/tmp/hypr-screenshot.log 2>&1 &
        else
            python3 "$overlay_script" --image "$freeze_png" --out "$out_file" >/tmp/hypr-screenshot.log 2>&1 &
        fi
        overlay_pid=$!
        write_state
        local rc=0
        wait "$overlay_pid" || rc=$?
        overlay_pid=""
        if [ "$rc" -ne 0 ] || [ "$canceled" -eq 1 ] || [ ! -s "$out_file" ]; then
            rm -f "$out_file"
            exit 130
        fi
        return 0
    fi

    # Fallback if overlay script missing: slurp + magick crop from frozen PNG.
    local geom
    geom="$(slurp 2>/dev/null || true)"
    if [ -z "$geom" ] || [ "$canceled" -eq 1 ]; then
        exit 130
    fi
    if command -v magick >/dev/null 2>&1; then
        local xy wh x y w h
        xy="${geom%% *}"
        wh="${geom#* }"
        x="${xy%,*}"; y="${xy#*,}"
        w="${wh%x*}"; h="${wh#*x}"
        mkdir -p "$out_dir"
        magick "$freeze_png" -crop "${w}x${h}+${x}+${y}" +repage "$out_file"
    else
        mkdir -p "$out_dir"
        grim -g "$geom" "$out_file"
    fi
}

case "$mode" in
    region)
        run_freeze_select
        ;;
    full)
        mkdir -p "$out_dir"
        grim "$out_file"
        ;;
    edit)
        run_freeze_select
        if [ -s "$out_file" ] && command -v swappy >/dev/null 2>&1; then
            swappy -f "$out_file" &
        fi
        ;;
    *)
        echo "Usage: $0 {region|full|edit}" >&2
        exit 2
        ;;
esac

if [ "$canceled" -eq 0 ] && [ -s "$out_file" ]; then
    if command -v wl-copy >/dev/null 2>&1; then
        wl-copy < "$out_file" 2>/dev/null || true
    fi
    if command -v notify-send >/dev/null 2>&1; then
        notify-send -i "$out_file" "Screenshot saved" "Saved to $out_file and copied."
    fi
fi
