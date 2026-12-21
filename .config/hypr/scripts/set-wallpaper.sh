#!/usr/bin/env bash
# Hyprpaper 0.8.3 dynamic wallpaper manager with hyprwire IPC safety guards.
# - Updates ~/.local/state/hyprland-enkush/current-wallpaper atomically.
# - Wraps all hyprctl hyprpaper commands with `timeout 2` and reaps hung IPC children.
# - Waits for compositor outputs and launches hyprpaper with explicit WAYLAND_DISPLAY
#   and XDG_RUNTIME_DIR, relying on hyprpaper.conf's wallpaper {} block at startup.
# - Detects hyprwire `object 2` / `fatal protocol error` mismatches without crash loops
#   and falls back cleanly to awww (0.12+) or swaybg if hyprpaper fails to render.
# - Never deletes files, never auto-extracts archives, never writes during 'check'.
# Modes: check | next | random | restore | set <path>
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=common.sh
source "$SCRIPT_DIR/common.sh"

HYPR_STATE_DIR="${XDG_STATE_HOME:-$HOME/.local/state}/hyprland-enkush"
STATE_LINK="$HYPR_STATE_DIR/current-wallpaper"
CACHE_PATH="$HYPR_CACHE_DIR/current_wallpaper"
HYPRPAPER_CONF="${XDG_CONFIG_HOME:-$HOME/.config}/hypr/hyprpaper.conf"
LOG_FILE="/tmp/hyprpaper.log"
MAX_LOG_BYTES=262144

RUNTIME_BASE="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
if [ -d "$RUNTIME_BASE" ] && [ -w "$RUNTIME_BASE" ]; then
    RUNTIME_STATE_DIR="$RUNTIME_BASE/hyprland-enkush"
else
    RUNTIME_STATE_DIR="$HYPR_STATE_DIR"
fi
LOCK_FILE="$RUNTIME_STATE_DIR/set-wallpaper.lock"
BACKOFF_FILE="${XDG_RUNTIME_DIR:-/tmp}/hyprpaper.backoff"
CRASH_STAMP="$RUNTIME_STATE_DIR/hyprpaper-crashed"

LAST_ERROR_LINE=""

log_msg() {
    local line
    printf -v line '[set-wallpaper %s] %s' "$(date '+%Y-%m-%d %H:%M:%S')" "$*"
    if ! printf '%s\n' "$line" >> "$LOG_FILE" 2>/dev/null; then
        printf '%s\n' "$line" >&2
    fi
}

log_err() {
    local line
    printf -v line '[set-wallpaper %s] ERROR: %s' "$(date '+%Y-%m-%d %H:%M:%S')" "$*"
    printf '%s\n' "$line" >&2
    printf '%s\n' "$line" >> "$LOG_FILE" 2>/dev/null || true
}

trim_log_if_needed() {
    [ -f "$LOG_FILE" ] || return 0
    local sz tmp_log
    sz="$(stat -c '%s' "$LOG_FILE" 2>/dev/null || printf '0')"
    if [ "${sz:-0}" -gt "$MAX_LOG_BYTES" ]; then
        tmp_log="$(mktemp /tmp/.hyprpaper-log.XXXXXX 2>/dev/null || true)"
        if [ -n "$tmp_log" ]; then
            tail -n 200 "$LOG_FILE" > "$tmp_log" 2>/dev/null || true
            mv -f "$tmp_log" "$LOG_FILE" 2>/dev/null || rm -f "$tmp_log"
        fi
    fi
}

log_size_bytes() {
    if [ -f "$LOG_FILE" ]; then
        stat -c '%s' "$LOG_FILE" 2>/dev/null || printf '0'
    else
        printf '0'
    fi
}

log_has_protocol_error() {
    local start_bytes="${1:-0}"
    LAST_ERROR_LINE=""
    [ -f "$LOG_FILE" ] || return 1
    local match
    match="$(tail -c +"$((start_bytes + 1))" "$LOG_FILE" 2>/dev/null \
        | grep -iE 'fatal protocol error|generic message references unknown object|\[hw\] err:.*unknown object' \
        | tail -n 1 || true)"
    if [ -n "$match" ]; then
        LAST_ERROR_LINE="$match"
        return 0
    fi
    return 1
}

ensure_wayland_env() {
    if [ -z "${XDG_RUNTIME_DIR:-}" ] || [ ! -d "${XDG_RUNTIME_DIR:-}" ]; then
        export XDG_RUNTIME_DIR="/run/user/$(id -u)"
    fi
    if [ -z "${WAYLAND_DISPLAY:-}" ] || [ ! -S "$XDG_RUNTIME_DIR/${WAYLAND_DISPLAY:-}" ]; then
        local sock
        for sock in "$XDG_RUNTIME_DIR"/wayland-[0-9]*; do
            case "$sock" in
                *.lock) continue ;;
            esac
            if [ -S "$sock" ]; then
                export WAYLAND_DISPLAY="${sock##*/}"
                break
            fi
        done
    fi
    [ -n "${WAYLAND_DISPLAY:-}" ] && [ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ]
}

abi_fingerprint() {
    local hp hc hw
    hp="$(command -v hyprpaper 2>/dev/null || true)"
    hc="$(command -v hyprctl 2>/dev/null || true)"
    hw=""
    if [ -n "$hp" ] && command -v ldd >/dev/null 2>&1; then
        hw="$(ldd "$hp" 2>/dev/null | awk '/libhyprwire/ {print $3; exit}' || true)"
    fi
    local parts="" f
    for f in "$hp" "$hc" "$hw"; do
        if [ -n "$f" ] && [ -e "$f" ]; then
            parts+="$(stat -Lc '%Y:%s' "$f" 2>/dev/null || printf '0:0'):"
        else
            parts+="none:"
        fi
    done
    printf '%s\n' "$parts"
}

is_stamped() {
    local stamp_file="$1"
    [ -f "$stamp_file" ] || return 1
    local recorded current
    recorded="$(head -n 1 "$stamp_file" 2>/dev/null || true)"
    current="$(abi_fingerprint)"
    [ -n "$recorded" ] && [ "$recorded" = "$current" ]
}

write_stamp() {
    local stamp_file="$1"
    local reason="$2"
    mkdir -p "$RUNTIME_STATE_DIR" 2>/dev/null || return 0
    local tmp_stamp
    tmp_stamp="$(mktemp "$RUNTIME_STATE_DIR/.stamp.XXXXXX" 2>/dev/null || true)"
    [ -n "$tmp_stamp" ] || return 0
    {
        abi_fingerprint
        printf '%s\n' "$reason"
    } > "$tmp_stamp"
    mv -f "$tmp_stamp" "$stamp_file" 2>/dev/null || rm -f "$tmp_stamp"
}

kill_stale_hyprctl_hyprpaper() {
    local uid pid count=0
    local -a argv=()
    local -a victims=()
    uid="$(id -u)"
    for pid in $(pgrep -u "$uid" -x hyprctl 2>/dev/null || true); do
        [ -r "/proc/$pid/cmdline" ] || continue
        argv=()
        mapfile -d '' -t argv < "/proc/$pid/cmdline" 2>/dev/null || continue
        if [ "${#argv[@]}" -ge 2 ] && [ "${argv[0]##*/}" = "hyprctl" ] && [ "${argv[1]}" = "hyprpaper" ]; then
            kill -TERM "$pid" 2>/dev/null || true
            victims+=("$pid")
            count=$((count + 1))
        fi
    done
    if [ "$count" -gt 0 ]; then
        sleep 0.1
        for pid in "${victims[@]}"; do
            kill -KILL "$pid" 2>/dev/null || true
        done
        log_msg "Killed $count stale hyprctl hyprpaper process(es)"
    fi
}

stop_hyprpaper_processes() {
    local uid pid i
    uid="$(id -u)"
    pkill -TERM -u "$uid" -x hyprpaper 2>/dev/null || true
    for i in $(seq 1 10); do
        if ! pgrep -u "$uid" -x hyprpaper >/dev/null 2>&1; then
            break
        fi
        sleep 0.05
    done
    if pgrep -u "$uid" -x hyprpaper >/dev/null 2>&1; then
        pkill -KILL -u "$uid" -x hyprpaper 2>/dev/null || true
        sleep 0.05
    fi
    if [ -n "${HYPRLAND_INSTANCE_SIGNATURE:-}" ]; then
        rm -f "$XDG_RUNTIME_DIR/hypr/$HYPRLAND_INSTANCE_SIGNATURE/.hyprpaper.sock" 2>/dev/null || true
    fi
}

wait_for_outputs() {
    local i mon_json
    for i in $(seq 1 20); do
        mon_json="$(timeout -k 1 2 hyprctl monitors -j 2>/dev/null || true)"
        if [ -n "$mon_json" ]; then
            if command -v jq >/dev/null 2>&1; then
                if jq -e 'type == "array" and any(.[]; (.disabled // false) == false)' <<< "$mon_json" >/dev/null 2>&1; then
                    return 0
                fi
            elif grep -q '"name"' <<< "$mon_json"; then
                return 0
            fi
        fi
        sleep 0.2
    done
    log_err "Timed out waiting for Hyprland outputs to become ready"
    return 1
}

has_wallpaper_layer() {
    local filter="${1:-any}"
    local layers_json
    layers_json="$(timeout -k 1 2 hyprctl layers -j 2>/dev/null || true)"
    [ -n "$layers_json" ] || return 1
    if command -v jq >/dev/null 2>&1; then
        if [ "$filter" = "hyprpaper" ]; then
            jq -e '
                type == "object" and length > 0 and
                all(.[]; any((.levels["0"] // [])[]; (.namespace // "") == "hyprpaper"))
            ' <<< "$layers_json" >/dev/null 2>&1
        else
            jq -e '
                type == "object" and length > 0 and
                all(.[]; any((.levels["0"] // [])[];
                    (.namespace // "") as $ns |
                    $ns == "hyprpaper" or $ns == "swaybg" or $ns == "swww-daemon" or ($ns | startswith("awww-daemon"))
                ))
            ' <<< "$layers_json" >/dev/null 2>&1
        fi
    else
        if [ "$filter" = "hyprpaper" ]; then
            grep -q '"namespace": "hyprpaper"' <<< "$layers_json"
        else
            grep -qE '"namespace": "(hyprpaper|swaybg|swww-daemon|awww-daemon)' <<< "$layers_json"
        fi
    fi
}

resolve_wallpaper_dir() {
    local configured
    configured="$(hypr_expand_home "$(hypr_cfg_get '.widgets.wallpaper_dir' '$HOME/Pictures/wallpapers')")"
    if [ -d "$configured" ]; then
        local first_img
        first_img="$(find "$configured" -maxdepth 2 -type f \( -iname '*.png' -o -iname '*.jpg' -o -iname '*.jpeg' -o -iname '*.webp' \) -print -quit 2>/dev/null || true)"
        if [ -n "$first_img" ]; then
            printf '%s\n' "$configured"
            return 0
        fi
    fi
    local fallback="$HOME/Pictures/wallpaper"
    if [ -d "$fallback" ]; then
        printf '%s\n' "$fallback"
        return 0
    fi
    printf '%s\n' "$configured"
}

list_wallpapers() {
    local dir="$1"
    [ -d "$dir" ] || return 0
    find "$dir" -maxdepth 2 -type f \( -iname '*.png' -o -iname '*.jpg' -o -iname '*.jpeg' -o -iname '*.webp' \) | LC_ALL=C sort
}

atomic_update_state() {
    local img="$1"
    local real_img tmp_link tmp_cache
    real_img="$(readlink -f "$img" 2>/dev/null || printf '%s' "$img")"
    [ -f "$real_img" ] || {
        log_err "Wallpaper target does not exist: $img"
        return 1
    }
    mkdir -p "$HYPR_STATE_DIR" "$HYPR_CACHE_DIR"

    tmp_link="$HYPR_STATE_DIR/.current-wallpaper.$$.${RANDOM}"
    if ! ln -sfn "$real_img" "$tmp_link" || ! mv -Tf "$tmp_link" "$STATE_LINK"; then
        rm -f "$tmp_link"
        log_err "Failed to atomically update symlink $STATE_LINK -> $real_img"
        return 1
    fi

    tmp_cache="$(mktemp "$HYPR_CACHE_DIR/.current_wallpaper.XXXXXX")"
    if printf '%s\n' "$real_img" > "$tmp_cache" && mv -f "$tmp_cache" "$CACHE_PATH"; then
        return 0
    fi
    rm -f "$tmp_cache"
    log_err "Failed to atomically update cache $CACHE_PATH"
    return 1
}

try_hyprpaper_ipc() {
    local img="$1"
    if is_stamped "$BACKOFF_FILE"; then
        return 1
    fi
    if [ -n "${HYPRLAND_INSTANCE_SIGNATURE:-}" ]; then
        local sock="$XDG_RUNTIME_DIR/hypr/$HYPRLAND_INSTANCE_SIGNATURE/.hyprpaper.sock"
        local i
        for i in $(seq 1 10); do
            [ -S "$sock" ] && break
            sleep 0.1
        done
        if [ ! -S "$sock" ]; then
            log_msg "hyprpaper IPC socket missing ($sock); falling back to config reload"
            return 1
        fi
    fi

    local start_bytes rc mon
    start_bytes="$(log_size_bytes)"
    # Hyprpaper 0.8.3 IPC: [mon],[path],[fit_mode] with NO extra spaces.
    # Always guard with timeout -k 1 2 because libhyprwire3 ABI mismatches hang hyprctl at 100% CPU.
    if timeout -k 1 2 hyprctl hyprpaper wallpaper ",${img},cover" >>"$LOG_FILE" 2>&1; then
        rc=0
    else
        rc=$?
    fi
    if [ "$rc" -eq 124 ] || [ "$rc" -eq 137 ]; then
        kill_stale_hyprctl_hyprpaper
    fi
    log_has_protocol_error "$start_bytes" || true
    if [ "$rc" -eq 0 ] && [ -z "$LAST_ERROR_LINE" ]; then
        return 0
    fi
    if [ "$rc" -eq 124 ] || [ "$rc" -eq 137 ] || [ -n "$LAST_ERROR_LINE" ]; then
        local reason="rc=$rc${LAST_ERROR_LINE:+ | $LAST_ERROR_LINE}"
        write_stamp "$BACKOFF_FILE" "$reason"
        log_err "hyprctl hyprpaper IPC failed ($reason); backoff written to $BACKOFF_FILE; reloading via hyprpaper.conf wallpaper block"
        return 1
    fi

    if command -v jq >/dev/null 2>&1; then
        local any_ok=1
        while IFS= read -r mon; do
            [ -n "$mon" ] || continue
            start_bytes="$(log_size_bytes)"
            if timeout -k 1 2 hyprctl hyprpaper wallpaper "${mon},${img},cover" >>"$LOG_FILE" 2>&1; then
                rc=0
            else
                rc=$?
            fi
            log_has_protocol_error "$start_bytes" || true
            if [ "$rc" -eq 0 ] && [ -z "$LAST_ERROR_LINE" ]; then
                any_ok=0
                continue
            fi
            if [ "$rc" -eq 124 ] || [ "$rc" -eq 137 ]; then
                kill_stale_hyprctl_hyprpaper
                write_stamp "$BACKOFF_FILE" "rc=$rc on monitor $mon${LAST_ERROR_LINE:+ | $LAST_ERROR_LINE}"
                log_err "hyprctl hyprpaper IPC timed out on $mon (rc=$rc); backoff written to $BACKOFF_FILE"
                return 1
            fi
            if [ -n "$LAST_ERROR_LINE" ]; then
                write_stamp "$BACKOFF_FILE" "$LAST_ERROR_LINE"
                log_err "hyprctl hyprpaper IPC protocol error on $mon ($LAST_ERROR_LINE)"
                return 1
            fi
        done < <(timeout -k 1 2 hyprctl monitors -j 2>/dev/null | jq -r '.[] | select((.disabled // false) == false) | .name // empty' || true)
        [ "$any_ok" -eq 0 ] && return 0
    fi
    return 1
}

start_hyprpaper_once() {
    command -v hyprpaper >/dev/null 2>&1 || return 1
    if is_stamped "$CRASH_STAMP"; then
        log_msg "Skipping hyprpaper launch due to recorded startup crash stamp ($CRASH_STAMP)"
        return 1
    fi

    stop_hyprpaper_processes
    trim_log_if_needed
    local start_bytes hp_pid i
    start_bytes="$(log_size_bytes)"

    local -a launch_cmd=(hyprpaper)
    if [ -f "$HYPRPAPER_CONF" ]; then
        launch_cmd+=(-c "$HYPRPAPER_CONF")
    fi
    if command -v stdbuf >/dev/null 2>&1; then
        launch_cmd=(stdbuf -oL -eL "${launch_cmd[@]}")
    fi

    log_msg "Starting hyprpaper (WAYLAND_DISPLAY=$WAYLAND_DISPLAY XDG_RUNTIME_DIR=$XDG_RUNTIME_DIR)"
    env WAYLAND_DISPLAY="$WAYLAND_DISPLAY" XDG_RUNTIME_DIR="$XDG_RUNTIME_DIR" \
        setsid "${launch_cmd[@]}" >>"$LOG_FILE" 2>&1 </dev/null 9>&- &
    hp_pid=$!

    for i in $(seq 1 20); do
        if ! kill -0 "$hp_pid" 2>/dev/null; then
            if log_has_protocol_error "$start_bytes"; then
                write_stamp "$CRASH_STAMP" "$LAST_ERROR_LINE"
                log_err "hyprpaper crashed with protocol error: $LAST_ERROR_LINE (crash loop suppressed)"
            else
                write_stamp "$CRASH_STAMP" "exited during startup"
                log_err "hyprpaper exited unexpectedly during startup (see $LOG_FILE; crash loop suppressed)"
            fi
            return 1
        fi
        if has_wallpaper_layer "hyprpaper"; then
            log_msg "hyprpaper background layer active (pid=$hp_pid)"
            return 0
        fi
        sleep 0.2
    done

    if log_has_protocol_error "$start_bytes"; then
        write_stamp "$CRASH_STAMP" "$LAST_ERROR_LINE"
        log_err "hyprpaper logged protocol error without rendering: $LAST_ERROR_LINE"
        stop_hyprpaper_processes
        return 1
    fi

    log_err "hyprpaper (pid=$hp_pid) stayed alive but did not mount a background layer within 4s (see $LOG_FILE)"
    return 1
}

apply_fallback_daemon() {
    local img="$1"
    if command -v awww-daemon >/dev/null 2>&1 && command -v awww >/dev/null 2>&1; then
        if ! timeout 2 awww query >/dev/null 2>&1; then
            log_msg "Starting fallback awww-daemon (WAYLAND_DISPLAY=$WAYLAND_DISPLAY XDG_RUNTIME_DIR=$XDG_RUNTIME_DIR)"
            env WAYLAND_DISPLAY="$WAYLAND_DISPLAY" XDG_RUNTIME_DIR="$XDG_RUNTIME_DIR" \
                setsid awww-daemon >>"$LOG_FILE" 2>&1 </dev/null 9>&- &
            local i
            for i in $(seq 1 15); do
                timeout 2 awww query >/dev/null 2>&1 && break
                sleep 0.15
            done
        fi
        if timeout 2 awww img "$img" --transition-type none >>"$LOG_FILE" 2>&1; then
            log_msg "Applied wallpaper via fallback awww: $img"
            return 0
        fi
        log_err "Fallback awww img failed for $img (see $LOG_FILE)"
    fi

    if command -v swaybg >/dev/null 2>&1; then
        pkill -TERM -u "$(id -u)" -x swaybg 2>/dev/null || true
        sleep 0.1
        env WAYLAND_DISPLAY="$WAYLAND_DISPLAY" XDG_RUNTIME_DIR="$XDG_RUNTIME_DIR" \
            setsid swaybg -i "$img" -m fill >>"$LOG_FILE" 2>&1 </dev/null 9>&- &
        sleep 0.5
        if has_wallpaper_layer "any"; then
            log_msg "Applied wallpaper via fallback swaybg: $img"
            return 0
        fi
        log_err "Fallback swaybg failed to mount a background layer (see $LOG_FILE)"
    fi

    log_err "No working wallpaper backend available (hyprpaper failed; install matching libhyprwire3 0.3.0, swaybg, or awww)"
    return 1
}

apply_wallpaper() {
    local img="$1"
    local action="${2:-set}"
    local real_img
    real_img="$(readlink -f "$img" 2>/dev/null || printf '%s' "$img")"

    atomic_update_state "$real_img" || return 1
    hypr_is_live || return 0

    mkdir -p "$RUNTIME_STATE_DIR" 2>/dev/null || true
    if command -v flock >/dev/null 2>&1; then
        exec 9>"$LOCK_FILE"
        if ! flock -w 8 9; then
            log_err "Timed out waiting for wallpaper lock ($LOCK_FILE)"
            return 1
        fi
    fi

    if ! ensure_wayland_env; then
        log_err "No valid WAYLAND_DISPLAY socket found in ${XDG_RUNTIME_DIR:-<unset>}"
        return 1
    fi

    kill_stale_hyprctl_hyprpaper
    wait_for_outputs || return 1

    if [ "$action" = "restore" ]; then
        if pgrep -u "$(id -u)" -x hyprpaper >/dev/null 2>&1 && has_wallpaper_layer "hyprpaper"; then
            return 0
        fi
        if has_wallpaper_layer "any"; then
            return 0
        fi
        if start_hyprpaper_once; then
            return 0
        fi
        apply_fallback_daemon "$real_img"
        return $?
    fi

    # Dynamic change (next | random | set): try timeout-guarded IPC first unless stamped broken,
    # then reload hyprpaper once via hyprpaper.conf wallpaper block, else fallback daemon.
    if pgrep -u "$(id -u)" -x hyprpaper >/dev/null 2>&1 && ! is_stamped "$CRASH_STAMP"; then
        if try_hyprpaper_ipc "$real_img"; then
            return 0
        fi
        if start_hyprpaper_once; then
            return 0
        fi
    elif command -v hyprpaper >/dev/null 2>&1 && ! is_stamped "$CRASH_STAMP"; then
        if start_hyprpaper_once; then
            return 0
        fi
    fi

    apply_fallback_daemon "$real_img"
}

read_saved_wallpaper() {
    local saved=""
    if [ -L "$STATE_LINK" ] || [ -f "$STATE_LINK" ]; then
        saved="$(readlink -f "$STATE_LINK" 2>/dev/null || true)"
    fi
    if [ -z "$saved" ] && [ -f "$CACHE_PATH" ]; then
        saved="$(head -n 1 "$CACHE_PATH" 2>/dev/null || true)"
    fi
    printf '%s\n' "$saved"
}

mode="${1:-check}"
wall_dir="$(resolve_wallpaper_dir)"

case "$mode" in
    check|status)
        if [ -d "$wall_dir" ]; then
            count="$(list_wallpapers "$wall_dir" | wc -l | tr -d ' ')"
            printf 'OK dir=%s count=%s\n' "$wall_dir" "$count"
        else
            printf 'MISSING dir=%s count=0\n' "$wall_dir"
        fi
        ;;
    next)
        mapfile -t files < <(list_wallpapers "$wall_dir")
        total="${#files[@]}"
        if [ "$total" -eq 0 ]; then
            log_err "No wallpapers found in $wall_dir"
            exit 0
        fi
        current="$(read_saved_wallpaper)"
        next_idx=0
        for i in "${!files[@]}"; do
            if [ "${files[$i]}" = "$current" ]; then
                next_idx=$(( (i + 1) % total ))
                break
            fi
        done
        apply_wallpaper "${files[$next_idx]}" "next"
        ;;
    random)
        mapfile -t files < <(list_wallpapers "$wall_dir")
        total="${#files[@]}"
        if [ "$total" -eq 0 ]; then
            log_err "No wallpapers found in $wall_dir"
            exit 0
        fi
        idx=$(( RANDOM % total ))
        apply_wallpaper "${files[$idx]}" "random"
        ;;
    restore)
        saved="$(read_saved_wallpaper)"
        if [ -n "$saved" ] && [ -f "$saved" ]; then
            apply_wallpaper "$saved" "restore"
            exit $?
        fi
        mapfile -t files < <(list_wallpapers "$wall_dir")
        if [ "${#files[@]}" -gt 0 ]; then
            apply_wallpaper "${files[0]}" "restore"
            exit $?
        fi
        log_msg "INFO: No saved wallpaper or image files found in $wall_dir (add images to set a wallpaper)"
        exit 0
        ;;
    set)
        target="${2:-}"
        if [ -z "$target" ] || [ ! -f "$target" ]; then
            echo "Usage: $0 set <existing-image-path>" >&2
            exit 1
        fi
        apply_wallpaper "$target" "set"
        ;;
    *)
        echo "Usage: $0 {check|next|random|restore|set <path>}" >&2
        exit 2
        ;;
esac
