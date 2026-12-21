#!/usr/bin/env bash
# Safe, idempotent installer & dependency auditor for hyprland-enkush.
# Target: Ubuntu/Debian with Hyprland 0.53.3, Hyprlock 0.9.2, Waybar 0.16.0,
#         Kitty 0.45.0, GNOME base apps (never KDE equivalents), and hybrid
#         Intel Iris Xe / NVIDIA GeForce MX450 (2GB VRAM) compatibility.
#
# Defaults to --dry-run (zero filesystem or system package changes).
# Never runs sudo/apt/systemctl/rfkill without explicit opt-in flag + confirmation.
# Never overwrites config/user.toml, user wallpapers, or GNOME dconf/gsettings.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
XDG_CFG="${XDG_CONFIG_HOME:-$HOME/.config}"
XDG_DATA="${XDG_DATA_HOME:-$HOME/.local/share}"
XDG_CACHE="${XDG_CACHE_HOME:-$HOME/.cache}"
LOCAL_BIN="$HOME/.local/bin"
SAFE_PATH="$HOME/.local/bin:/usr/local/bin:$PATH"

MODE="dry-run"
INCLUDE_KITTY=0

for arg in "$@"; do
    case "$arg" in
        --dry-run) MODE="dry-run" ;;
        --check|--check-deps) MODE="check" ;;
        --install-deps) MODE="install-deps" ;;
        --enable-services) MODE="enable-services" ;;
        --apply) MODE="apply" ;;
        --install-greeter) MODE="install-greeter" ;;
        --extract-wallpapers) MODE="extract-wallpapers" ;;
        --include-kitty) INCLUDE_KITTY=1 ;;
        -h|--help)
            cat <<'EOF'
Usage: bash install.sh [OPTION]

Options:
  --dry-run             Print dependency table + install plan with zero changes (default when no flag is given)
  --check, --check-deps Read-only categorized audit of base plumbing, packages, plugins, services, fonts, cursors
  --install-deps        Interactively install missing apt packages (GNOME ecosystem; protects source Waybar)
  --enable-services     Interactively enable/start Bluetooth, NetworkManager, PipeWire & check rfkill
  --apply               Build outdated CFFI plugins & native GTK4 apps, render configs (keeps user.toml), back up & symlink
  --include-kitty       Also symlink .config/kitty/colors.conf (never touches kitty.conf)
  --install-greeter     Opt-in interactive SDDM theme copy to /usr/share/sddm/themes/ (checks QML6 deps)
  --extract-wallpapers  Non-destructive unzip -n if a .zip archive exists in wallpaper dir
EOF
            exit 0
            ;;
        *)
            echo "Unknown option: $arg" >&2
            exit 2
            ;;
    esac
done

# ---------------------------------------------------------------------------
# Helpers
# ---------------------------------------------------------------------------
MISSING_APT_PKGS=()
MISSING_REQ_COUNT=0
MISSING_OPT_COUNT=0

add_missing_apt() {
    local pkg="$1"
    local existing
    for existing in "${MISSING_APT_PKGS[@]+"${MISSING_APT_PKGS[@]}"}"; do
        if [ "$existing" = "$pkg" ]; then
            return 0
        fi
    done
    MISSING_APT_PKGS+=("$pkg")
}

has_bin() {
    PATH="$SAFE_PATH" command -v "$1" >/dev/null 2>&1
}

bin_path() {
    PATH="$SAFE_PATH" command -v "$1" 2>/dev/null || true
}

pkg_installed() {
    local pkg="$1"
    command -v dpkg-query >/dev/null 2>&1 || return 1
    dpkg-query -W -f='${Status}\n' "$pkg" 2>/dev/null | grep -qx 'install ok installed'
}

pkg_version() {
    local pkg="$1"
    command -v dpkg-query >/dev/null 2>&1 || return 0
    dpkg-query -W -f='${Version}\n' "$pkg" 2>/dev/null | head -n 1 || true
}

check_bin_row() {
    local label="$1"
    local bin="$2"
    local apt_pkg="$3"
    local req="${4:-req}" # req | opt
    if has_bin "$bin"; then
        printf "  [OK]      %-34s %s\n" "$label" "$(bin_path "$bin")"
    elif [ "$req" = "opt" ]; then
        MISSING_OPT_COUNT=$((MISSING_OPT_COUNT + 1))
        printf "  [OPT]     %-34s apt: %s (optional)\n" "$label" "$apt_pkg"
    else
        MISSING_REQ_COUNT=$((MISSING_REQ_COUNT + 1))
        printf "  [MISSING] %-34s apt: %s\n" "$label" "$apt_pkg"
        [ -n "$apt_pkg" ] && [ "$apt_pkg" != "-" ] && add_missing_apt "$apt_pkg"
    fi
}

check_bin_alt_row() {
    local label="$1"
    local primary_bin="$2"
    local fallback_bin="$3"
    local primary_pkg="$4"
    local fallback_pkg="$5"
    if has_bin "$primary_bin"; then
        printf "  [OK]      %-34s %s\n" "$label" "$(bin_path "$primary_bin")"
    elif has_bin "$fallback_bin"; then
        printf "  [OK]      %-34s %s (fallback)\n" "$label" "$(bin_path "$fallback_bin")"
    else
        MISSING_REQ_COUNT=$((MISSING_REQ_COUNT + 1))
        printf "  [MISSING] %-34s apt: %s (or %s)\n" "$label" "$primary_pkg" "$fallback_pkg"
        add_missing_apt "$primary_pkg"
    fi
}

check_pkg_row() {
    local label="$1"
    local pkg="$2"
    local req="${3:-req}" # req | opt
    if pkg_installed "$pkg"; then
        printf "  [OK]      %-34s %s (%s)\n" "$label" "$pkg" "$(pkg_version "$pkg")"
    elif [ "$req" = "opt" ]; then
        MISSING_OPT_COUNT=$((MISSING_OPT_COUNT + 1))
        printf "  [OPT]     %-34s apt: %s (optional)\n" "$label" "$pkg"
    else
        MISSING_REQ_COUNT=$((MISSING_REQ_COUNT + 1))
        printf "  [MISSING] %-34s apt: %s\n" "$label" "$pkg"
        add_missing_apt "$pkg"
    fi
}

check_pc_row() {
    local label="$1"
    local pc_mod="$2"
    local apt_pkg="$3"
    local req="${4:-req}"
    if has_bin pkg-config && pkg-config --exists "$pc_mod" 2>/dev/null; then
        printf "  [OK]      %-34s %s (%s)\n" "$label" "$pc_mod" "$(pkg-config --modversion "$pc_mod" 2>/dev/null || echo ok)"
    elif pkg_installed "$apt_pkg"; then
        printf "  [OK]      %-34s %s (%s)\n" "$label" "$apt_pkg" "$(pkg_version "$apt_pkg")"
    elif [ "$req" = "opt" ]; then
        MISSING_OPT_COUNT=$((MISSING_OPT_COUNT + 1))
        printf "  [OPT]     %-34s apt: %s (Waybar build header)\n" "$label" "$apt_pkg"
    else
        MISSING_REQ_COUNT=$((MISSING_REQ_COUNT + 1))
        printf "  [MISSING] %-34s apt: %s (needed by build.sh)\n" "$label" "$apt_pkg"
        add_missing_apt "$apt_pkg"
    fi
}

check_service_row() {
    local scope="$1" # sys | user
    local unit="$2"
    if ! has_bin systemctl; then
        printf "  [WARN]    %-34s systemctl unavailable\n" "$unit"
        return 0
    fi
    local en act
    if [ "$scope" = "user" ]; then
        en="$(systemctl --user is-enabled "$unit" 2>/dev/null | head -n 1 || true)"
        act="$(systemctl --user is-active "$unit" 2>/dev/null | head -n 1 || true)"
    else
        en="$(systemctl is-enabled "$unit" 2>/dev/null | head -n 1 || true)"
        act="$(systemctl is-active "$unit" 2>/dev/null | head -n 1 || true)"
    fi
    en="${en:-unknown}"
    act="${act:-inactive}"
    if [ "$act" = "active" ]; then
        printf "  [OK]      %-34s %s/%s (%s)\n" "$unit" "$en" "$act" "$scope"
    elif [ "$en" = "static" ]; then
        printf "  [INFO]    %-34s %s/%s (%s; D-Bus activated)\n" "$unit" "$en" "$act" "$scope"
    else
        printf "  [WARN]    %-34s %s/%s (%s)\n" "$unit" "$en" "$act" "$scope"
    fi
}

plugin_needs_build() {
    local so_file="$1"
    shift
    [ -f "$so_file" ] || return 0
    local src
    for src in "$@"; do
        if [ -f "$src" ] && [ "$src" -nt "$so_file" ]; then
            return 0
        fi
    done
    return 1
}

check_cursor_themes() {
    local found_dirs=()
    local d
    for d in "$HOME/.local/share/icons" "$HOME/.icons" "/usr/share/icons"; do
        [ -d "$d" ] || continue
        local cdir
        while IFS= read -r cdir; do
            [ -n "$cdir" ] && found_dirs+=("${cdir%/cursors}")
        done < <(find "$d" -maxdepth 2 -type d -name cursors 2>/dev/null | sort || true)
    done

    local user_cursor_found=0
    local p
    for p in "${found_dirs[@]+"${found_dirs[@]}"}"; do
        case "$p" in
            "$HOME/.local/share/icons/"*|"$HOME/.icons/"*) user_cursor_found=1 ;;
        esac
    done

    if [ "${#found_dirs[@]}" -gt 0 ]; then
        printf "  [OK]      %-34s %s theme(s) found\n" "Cursor themes" "${#found_dirs[@]}"
        for p in "${found_dirs[@]}"; do
            printf "            - %s\n" "$p"
        done
    else
        printf "  [MISSING] %-34s no cursor dirs in ~/.local/share/icons, ~/.icons, /usr/share/icons\n" "Cursor themes"
    fi

    if [ -f "$HOME/.icons/default/index.theme" ]; then
        local inherits
        inherits="$(awk -F= '/^Inherits=/{print $2; exit}' "$HOME/.icons/default/index.theme" 2>/dev/null || true)"
        if [ -n "$inherits" ]; then
            if [ -d "$HOME/.icons/$inherits/cursors" ] || [ -d "$HOME/.local/share/icons/$inherits/cursors" ] || [ -d "/usr/share/icons/$inherits/cursors" ]; then
                printf "  [OK]      %-34s Inherits=%s\n" "Default cursor theme" "$inherits"
            else
                printf "  [WARN]    %-34s Inherits=%s (cursors/ directory missing)\n" "Default cursor theme" "$inherits"
            fi
        fi
    elif [ "$user_cursor_found" -eq 0 ]; then
        echo "  [INFO]    Fresh/minimal install note: no custom cursor theme in ~/.local/share/icons or ~/.icons."
        echo "            Extract your preferred cursor archive (e.g. Bibata-Modern-Ice) into ~/.icons/ or ~/.local/share/icons/."
    fi
}

check_deps() {
    MISSING_APT_PKGS=()
    MISSING_REQ_COUNT=0
    MISSING_OPT_COUNT=0

    echo "=== [0] Ubuntu Server Base Plumbing ==="
    check_pkg_row "dbus-user-session" "dbus-user-session"
    check_pkg_row "libpam-systemd" "libpam-systemd"
    check_pkg_row "procps (pgrep/pkill)" "procps"
    check_pkg_row "libglib2.0-bin (gsettings)" "libglib2.0-bin"
    check_pkg_row "fontconfig (fc-list/fc-cache)" "fontconfig"
    check_pkg_row "mesa-vulkan-drivers" "mesa-vulkan-drivers"
    check_pkg_row "libegl1" "libegl1"
    check_pkg_row "wpasupplicant (Wi-Fi)" "wpasupplicant"
    check_pkg_row "wireless-regdb (Wi-Fi)" "wireless-regdb"
    check_pkg_row "xdg-user-dirs" "xdg-user-dirs"
    check_pkg_row "xdg-utils (xdg-open)" "xdg-utils"
    check_pkg_row "pciutils (lspci)" "pciutils"
    if [ -d /etc/netplan ]; then
        shopt -s nullglob
        local np_files=(/etc/netplan/*.yaml /etc/netplan/*.yml)
        shopt -u nullglob
        if [ "${#np_files[@]}" -gt 0 ]; then
            local np_readable=0 np_has_nm=0 npf
            for npf in "${np_files[@]}"; do
                if [ -r "$npf" ]; then
                    np_readable=1
                    if grep -Eq 'renderer:[[:space:]]*NetworkManager' "$npf" 2>/dev/null; then
                        np_has_nm=1
                        break
                    fi
                fi
            done
            if [ "$np_readable" -eq 0 ]; then
                printf "  [INFO]    %-34s /etc/netplan/*.yaml unreadable without sudo (verify renderer: NetworkManager)\n" "netplan renderer"
            elif [ "$np_has_nm" -eq 1 ]; then
                printf "  [OK]      %-34s renderer: NetworkManager\n" "netplan renderer"
            else
                printf "  [WARN]    %-34s missing 'renderer: NetworkManager' (nmcli/Wi-Fi popover will not manage interfaces)\n" "netplan renderer"
            fi
        fi
    fi

    echo ""
    echo "=== [1] Core Hyprland & Wayland Session ==="
    check_bin_row "Hyprland" "Hyprland" "hyprland"
    check_bin_row "hyprlock" "hyprlock" "hyprlock"
    check_bin_row "hypridle" "hypridle" "hypridle"
    check_bin_row "hyprpaper" "hyprpaper" "hyprpaper"
    check_pkg_row "xdg-desktop-portal-hyprland" "xdg-desktop-portal-hyprland"
    check_pkg_row "xdg-desktop-portal-gtk" "xdg-desktop-portal-gtk"
    check_bin_row "rofi" "rofi" "rofi"
    check_bin_row "swaync" "swaync" "sway-notification-center"
    check_bin_row "swaync-client" "swaync-client" "sway-notification-center"
    check_bin_row "wl-copy (wl-clipboard)" "wl-copy" "wl-clipboard"
    check_bin_row "wl-paste (wl-clipboard)" "wl-paste" "wl-clipboard"
    check_bin_row "cliphist" "cliphist" "cliphist"
    check_bin_row "grim" "grim" "grim"
    check_bin_row "slurp" "slurp" "slurp"
    check_bin_row "swappy" "swappy" "swappy"
    check_bin_row "notify-send (libnotify-bin)" "notify-send" "libnotify-bin"
    check_bin_row "playerctl" "playerctl" "playerctl"
    check_bin_row "magick (ImageMagick)" "magick" "imagemagick" opt
    check_bin_row "swaybg (wallpaper fallback)" "swaybg" "swaybg" opt
    if has_bin awww && has_bin awww-daemon; then
        printf "  [OK]      %-34s %s (0.12+ fallback ready)\n" "awww + awww-daemon" "$(bin_path awww)"
    else
        printf "  [INFO]    %-34s not installed (optional fallback for hyprpaper)\n" "awww + awww-daemon"
    fi
    if pkg_installed hyprpaper && pkg_installed libhyprwire3; then
        local hp_ver hw_ver
        hp_ver="$(pkg_version hyprpaper)"
        hw_ver="$(pkg_version libhyprwire3)"
        case "$hp_ver:$hw_ver" in
            0.8.3*:0.3.1*)
                printf "  [WARN]    %-34s hyprpaper %s vs libhyprwire3 %s (IPC mismatch; config-block + timeout guards active)\n" "Hyprwire ABI" "$hp_ver" "$hw_ver"
                ;;
            *)
                printf "  [OK]      %-34s hyprpaper %s / libhyprwire3 %s\n" "Hyprwire ABI" "$hp_ver" "$hw_ver"
                ;;
        esac
    fi

    echo ""
    echo "=== [2] Waybar, CFFI Plugins & Native GTK4 App Build Deps ==="
    if has_bin waybar; then
        local wb_path wb_ver
        wb_path="$(bin_path waybar)"
        wb_ver="$(PATH="$SAFE_PATH" waybar --version 2>/dev/null | grep -oE 'v?[0-9]+\.[0-9]+\.[0-9]+' | head -n 1 || echo "unknown")"
        if [ "$wb_path" = "/usr/local/bin/waybar" ] && ! pkg_installed waybar; then
            printf "  [OK]      %-34s %s (%s, source build — apt install skipped)\n" "waybar" "$wb_path" "$wb_ver"
        else
            printf "  [OK]      %-34s %s (%s)\n" "waybar" "$wb_path" "$wb_ver"
        fi
    else
        MISSING_REQ_COUNT=$((MISSING_REQ_COUNT + 1))
        printf "  [MISSING] %-34s apt: waybar (note: 0.16.0 requires source build if apt < 0.16)\n" "waybar"
        add_missing_apt "waybar"
    fi
    check_bin_row "g++" "g++" "g++"
    check_bin_row "pkg-config" "pkg-config" "pkg-config"
    check_pc_row "GTK3 dev (Waybar CFFI)" "gtk+-3.0" "libgtk-3-dev"
    check_pc_row "GTK4 dev (native apps)" "gtk4" "libgtk-4-dev"
    check_pc_row "gtk4-layer-shell dev (native)" "gtk4-layer-shell-0" "libgtk4-layer-shell-dev"
    check_pc_row "GIO/GLib dev (build.sh)" "gio-unix-2.0" "libglib2.0-dev"
    check_pc_row "jsoncpp dev (build.sh)" "jsoncpp" "libjsoncpp-dev"
    check_pc_row "gdk-pixbuf dev (screenshot)" "gdk-pixbuf-2.0" "libgdk-pixbuf-2.0-dev"
    check_pc_row "libpng dev (screenshot)" "libpng" "libpng-dev"
    check_pc_row "gtkmm-3.0 dev (Waybar build)" "gtkmm-3.0" "libgtkmm-3.0-dev" opt
    check_pc_row "libcurl dev (Waybar build)" "libcurl" "libcurl4-openssl-dev" opt

    if plugin_needs_build "$REPO_ROOT/apps/taskbar/libgrouped_taskbar.so" \
        "$REPO_ROOT/apps/taskbar/grouped_taskbar.cpp" \
        "$REPO_ROOT/apps/common/waybar_cffi_module.h" \
        "$REPO_ROOT/apps/taskbar/build.sh"; then
        printf "  [WARN]    %-34s missing or outdated (rebuild via apps/taskbar/build.sh)\n" "libgrouped_taskbar.so"
    else
        printf "  [OK]      %-34s up to date\n" "libgrouped_taskbar.so"
    fi
    if plugin_needs_build "$REPO_ROOT/apps/workspaces/libsliding_workspaces.so" \
        "$REPO_ROOT/apps/workspaces/sliding_workspaces.cpp" \
        "$REPO_ROOT/apps/common/waybar_cffi_module.h" \
        "$REPO_ROOT/apps/workspaces/build.sh"; then
        printf "  [WARN]    %-34s missing or outdated (rebuild via apps/workspaces/build.sh)\n" "libsliding_workspaces.so"
    else
        printf "  [OK]      %-34s up to date\n" "libsliding_workspaces.so"
    fi

    if plugin_needs_build "$REPO_ROOT/apps/powermenu/hypr-powermenu" \
        "$REPO_ROOT/apps/powermenu/powermenu.cpp" \
        "$REPO_ROOT/apps/powermenu/build.sh"; then
        printf "  [WARN]    %-34s missing or outdated (rebuild via apps/powermenu/build.sh)\n" "hypr-powermenu"
    else
        printf "  [OK]      %-34s up to date\n" "hypr-powermenu"
    fi
    if plugin_needs_build "$REPO_ROOT/apps/popovers/hypr-popover" \
        "$REPO_ROOT/apps/popovers/quick_popover.cpp" \
        "$REPO_ROOT/apps/popovers/build.sh"; then
        printf "  [WARN]    %-34s missing or outdated (rebuild via apps/popovers/build.sh)\n" "hypr-popover"
    else
        printf "  [OK]      %-34s up to date\n" "hypr-popover"
    fi
    if plugin_needs_build "$REPO_ROOT/apps/screenshot/hypr-freeze-overlay" \
        "$REPO_ROOT/apps/screenshot/freeze_overlay.cpp" \
        "$REPO_ROOT/apps/screenshot/build.sh"; then
        printf "  [WARN]    %-34s missing or outdated (rebuild via apps/screenshot/build.sh)\n" "hypr-freeze-overlay"
    else
        printf "  [OK]      %-34s up to date\n" "hypr-freeze-overlay"
    fi
    if plugin_needs_build "$REPO_ROOT/apps/settings/hypr-settings" \
        "$REPO_ROOT/apps/settings/hypr_settings.cpp" \
        "$REPO_ROOT/apps/settings/build.sh"; then
        printf "  [WARN]    %-34s missing or outdated (rebuild via apps/settings/build.sh)\n" "hypr-settings"
    else
        printf "  [OK]      %-34s up to date\n" "hypr-settings"
    fi

    check_pkg_row "libgtk-4-1 runtime (native apps)" "libgtk-4-1"
    check_pkg_row "libgtk4-layer-shell0 runtime" "libgtk4-layer-shell0"
    check_pkg_row "libadwaita GI (SwayNC/GTK4)" "gir1.2-adw-1" opt

    echo ""
    echo "=== [3] System Services & Hardware ==="
    check_bin_row "NetworkManager (nmcli)" "nmcli" "network-manager"
    check_bin_row "nm-applet" "nm-applet" "network-manager-applet"
    check_bin_row "bluez (bluetoothctl)" "bluetoothctl" "bluez"
    check_bin_row "blueman-applet" "blueman-applet" "blueman"
    check_bin_row "blueman-manager" "blueman-manager" "blueman"
    check_pkg_row "pipewire" "pipewire"
    check_pkg_row "pipewire-pulse" "pipewire-pulse"
    check_pkg_row "wireplumber" "wireplumber"
    check_bin_row "wpctl (wireplumber)" "wpctl" "wireplumber"
    check_bin_row "pavucontrol" "pavucontrol" "pavucontrol"
    check_bin_row "brightnessctl" "brightnessctl" "brightnessctl"
    check_bin_row "rfkill" "rfkill" "rfkill"
    check_bin_row "jq" "jq" "jq"
    check_bin_row "curl" "curl" "curl"
    check_bin_row "unzip" "unzip" "unzip" opt
    if has_bin python3 && python3 -c "import tomllib" >/dev/null 2>&1; then
        printf "  [OK]      %-34s %s (tomllib available)\n" "python3 (>= 3.11)" "$(python3 -c 'import platform; print(platform.python_version())')"
    else
        MISSING_REQ_COUNT=$((MISSING_REQ_COUNT + 1))
        printf "  [MISSING] %-34s apt: python3 (>= 3.11 with tomllib)\n" "python3 (>= 3.11)"
        add_missing_apt "python3"
    fi
    for helper in flock stdbuf timeout setsid; do
        if has_bin "$helper"; then
            printf "  [OK]      %-34s %s\n" "$helper" "$(bin_path "$helper")"
        else
            MISSING_REQ_COUNT=$((MISSING_REQ_COUNT + 1))
            printf "  [MISSING] %-34s coreutils / util-linux\n" "$helper"
        fi
    done

    check_service_row sys "NetworkManager.service"
    check_service_row sys "bluetooth.service"
    check_service_row user "pipewire.service"
    check_service_row user "pipewire-pulse.service"
    check_service_row user "wireplumber.service"
    check_service_row user "xdg-desktop-portal-hyprland.service"
    check_service_row user "xdg-desktop-portal-gtk.service"

    if has_bin rfkill; then
        local rf_bt
        rf_bt="$(rfkill list bluetooth 2>/dev/null || true)"
        if grep -qi 'Soft blocked: yes' <<< "$rf_bt"; then
            printf "  [WARN]    %-34s Bluetooth is soft-blocked (run: rfkill unblock bluetooth)\n" "rfkill bluetooth"
        elif grep -qi 'Hard blocked: yes' <<< "$rf_bt"; then
            printf "  [WARN]    %-34s Bluetooth is hard-blocked (check laptop radio switch)\n" "rfkill bluetooth"
        elif [ -n "$rf_bt" ]; then
            printf "  [OK]      %-34s Bluetooth unblocked\n" "rfkill bluetooth"
        else
            printf "  [INFO]    %-34s no Bluetooth rfkill device detected\n" "rfkill bluetooth"
        fi
    fi

    echo ""
    echo "=== [4] Fonts, Icons & Cursor ==="
    if has_bin fc-list; then
        local fc_families
        fc_families="$(fc-list : family 2>/dev/null || true)"
        if grep -qi "JetBrainsMono Nerd Font" <<< "$fc_families"; then
            printf "  [OK]      %-34s installed\n" "JetBrainsMono Nerd Font"
        else
            MISSING_REQ_COUNT=$((MISSING_REQ_COUNT + 1))
            printf "  [MISSING] %-34s manual install required (apt fonts-jetbrains-mono lacks Nerd glyphs)\n" "JetBrainsMono Nerd Font"
            echo "            Download JetBrainsMono.tar.xz from https://github.com/ryanoasis/nerd-fonts/releases/latest"
            echo "            Extract into ~/.local/share/fonts/JetBrainsMono/ and run: fc-cache -fv"
        fi
        if grep -qi "Noto Sans" <<< "$fc_families"; then
            printf "  [OK]      %-34s installed (Cyrillic/Mongolian fallback)\n" "Noto Sans"
        else
            MISSING_REQ_COUNT=$((MISSING_REQ_COUNT + 1))
            printf "  [MISSING] %-34s apt: fonts-noto-core\n" "Noto Sans"
            add_missing_apt "fonts-noto-core"
        fi
    else
        MISSING_REQ_COUNT=$((MISSING_REQ_COUNT + 1))
        printf "  [MISSING] %-34s fc-list missing (apt: fontconfig)\n" "fontconfig"
        add_missing_apt "fontconfig"
    fi

    if [ -f /usr/share/icons/Papirus-Dark/index.theme ] || [ -f "$XDG_DATA/icons/Papirus-Dark/index.theme" ]; then
        printf "  [OK]      %-34s installed\n" "Papirus-Dark icon theme"
    else
        MISSING_REQ_COUNT=$((MISSING_REQ_COUNT + 1))
        printf "  [MISSING] %-34s apt: papirus-icon-theme\n" "Papirus-Dark icon theme"
        add_missing_apt "papirus-icon-theme"
    fi
    if [ -f /usr/share/icons/Papirus-Light/index.theme ] || [ -f "$XDG_DATA/icons/Papirus-Light/index.theme" ]; then
        printf "  [OK]      %-34s installed\n" "Papirus-Light icon theme"
    else
        MISSING_REQ_COUNT=$((MISSING_REQ_COUNT + 1))
        printf "  [MISSING] %-34s apt: papirus-icon-theme\n" "Papirus-Light icon theme"
        add_missing_apt "papirus-icon-theme"
    fi
    check_cursor_themes
    local wall_dir="$HOME/Pictures/wallpapers"
    if [ -d "$wall_dir" ]; then
        local w_first
        w_first="$(find "$wall_dir" -maxdepth 2 -type f \( -iname '*.png' -o -iname '*.jpg' -o -iname '*.jpeg' -o -iname '*.webp' \) -print -quit 2>/dev/null || true)"
        if [ -n "$w_first" ]; then
            printf "  [OK]      %-34s image(s) present in %s\n" "Wallpapers" "$wall_dir"
        else
            printf "  [INFO]    %-34s %s is empty — add images for wallpaper rendering\n" "Wallpapers" "$wall_dir"
        fi
    else
        printf "  [INFO]    %-34s %s not found — create and add images for wallpaper rendering\n" "Wallpapers" "$wall_dir"
    fi

    echo ""
    echo "=== [5] Base & User Apps (GNOME Ecosystem Only) ==="
    check_bin_row "nautilus (file manager)" "nautilus" "nautilus"
    check_bin_alt_row "gnome-text-editor (editor)" "gnome-text-editor" "gedit" "gnome-text-editor" "gedit"
    check_bin_alt_row "loupe (image viewer)" "loupe" "eog" "loupe" "eog"
    check_bin_row "file-roller (archive manager)" "file-roller" "file-roller"
    check_bin_row "gnome-system-monitor" "gnome-system-monitor" "gnome-system-monitor"
    if [ -x /usr/lib/policykit-1-gnome/polkit-gnome-authentication-agent-1 ] || [ -x /usr/libexec/polkit-gnome-authentication-agent-1 ]; then
        printf "  [OK]      %-34s policykit-1-gnome\n" "Polkit GNOME agent"
    else
        MISSING_REQ_COUNT=$((MISSING_REQ_COUNT + 1))
        if [ -x /usr/lib/x86_64-linux-gnu/libexec/polkit-kde-authentication-agent-1 ]; then
            printf "  [MISSING] %-34s apt: policykit-1-gnome (only KDE polkit agent found)\n" "Polkit GNOME agent"
        else
            printf "  [MISSING] %-34s apt: policykit-1-gnome\n" "Polkit GNOME agent"
        fi
        add_missing_apt "policykit-1-gnome"
    fi
    check_bin_row "gnome-control-center (settings)" "gnome-control-center" "gnome-control-center" opt
    check_bin_row "kitty (terminal)" "kitty" "kitty"
    if has_bin zen-browser || has_bin zen || [ -x /opt/zen/zen ]; then
        printf "  [OK]      %-34s native binary\n" "Zen Browser"
    elif has_bin flatpak && flatpak info app.zen_browser.zen >/dev/null 2>&1; then
        printf "  [OK]      %-34s Flatpak app.zen_browser.zen\n" "Zen Browser"
    else
        printf "  [OPT]     %-34s install native or Flatpak app.zen_browser.zen\n" "Zen Browser"
    fi
    check_bin_row "btop (CLI sysmon)" "btop" "btop" opt
    check_bin_row "satty (screenshot editor)" "satty" "satty" opt
    check_bin_row "sddm (greeter)" "sddm" "sddm" opt

    echo ""
    echo "=== [6] GPU / Compatibility Notes ==="
    if has_bin lspci; then
        local gpu_lines
        gpu_lines="$(lspci 2>/dev/null | grep -iE 'vga|3d|display' || true)"
        if [ -n "$gpu_lines" ]; then
            while IFS= read -r gl; do
                printf "  [INFO]    %s\n" "$gl"
            done <<< "$gpu_lines"
            if printf '%s\n' "$gpu_lines" | grep -qi 'nvidia' && printf '%s\n' "$gpu_lines" | grep -qi 'intel'; then
                printf "  [INFO]    Hybrid Intel/NVIDIA detected: keep single-GPU NVIDIA env overrides disabled in env.conf.\n"
            fi
        fi
    fi

    echo ""
    echo "=== Summary ==="
    printf "  Missing required: %d | Missing optional: %d\n" "$MISSING_REQ_COUNT" "$MISSING_OPT_COUNT"
    if [ "${#MISSING_APT_PKGS[@]}" -gt 0 ]; then
        printf "  Suggested apt command:\n    sudo apt install -y %s\n" "${MISSING_APT_PKGS[*]}"
    else
        echo "  All required apt packages are present."
    fi
}

install_deps() {
    check_deps
    if [ "${#MISSING_APT_PKGS[@]}" -eq 0 ]; then
        echo ""
        echo "Nothing to install via apt."
        return 0
    fi
    if ! has_bin apt-get; then
        echo "Error: apt-get not found. Install the missing packages manually with your package manager." >&2
        exit 1
    fi
    echo ""
    echo "The following apt packages will be installed (using sudo apt-get install -y):"
    printf "  %s\n" "${MISSING_APT_PKGS[*]}"
    read -r -p "Proceed? [y/N] " reply
    case "$reply" in
        [yY]|[yY][eE][sS])
            sudo apt-get update
            sudo apt-get install -y "${MISSING_APT_PKGS[@]}"
            ;;
        *)
            echo "Aborted. No packages installed."
            ;;
    esac
}

enable_services() {
    echo "=== Service & rfkill Activation (opt-in) ==="
    if ! has_bin systemctl; then
        echo "Error: systemctl not found." >&2
        exit 1
    fi
    local need_sys=()
    local s
    for s in NetworkManager.service bluetooth.service; do
        if [ "$(systemctl is-enabled "$s" 2>/dev/null || echo "")" != "enabled" ] \
            || [ "$(systemctl is-active "$s" 2>/dev/null || echo "")" != "active" ]; then
            need_sys+=("$s")
        fi
    done

    local bt_soft=0
    if has_bin rfkill && rfkill list bluetooth 2>/dev/null | grep -qi 'Soft blocked: yes'; then
        bt_soft=1
    fi

    if [ "${#need_sys[@]}" -gt 0 ] || [ "$bt_soft" -eq 1 ]; then
        [ "${#need_sys[@]}" -gt 0 ] && echo "  System services to enable/start (sudo): ${need_sys[*]}"
        [ "$bt_soft" -eq 1 ] && echo "  rfkill action (may require sudo): unblock bluetooth"
        read -r -p "Apply system service / rfkill changes? [y/N] " reply
        case "$reply" in
            [yY]|[yY][eE][sS])
                for s in "${need_sys[@]+"${need_sys[@]}"}"; do
                    sudo systemctl enable --now "$s"
                done
                if [ "$bt_soft" -eq 1 ]; then
                    rfkill unblock bluetooth 2>/dev/null || sudo rfkill unblock bluetooth
                fi
                ;;
            *)
                echo "Skipped system service / rfkill changes."
                ;;
        esac
    else
        echo "  [OK] NetworkManager.service and bluetooth.service are enabled & active; Bluetooth is unblocked."
    fi

    local u
    for u in pipewire.service pipewire-pulse.service wireplumber.service; do
        if systemctl --user list-unit-files "$u" >/dev/null 2>&1; then
            if [ "$(systemctl --user is-active "$u" 2>/dev/null || echo "")" != "active" ]; then
                read -r -p "Enable & start user service $u? [y/N] " reply
                case "$reply" in
                    [yY]|[yY][eE][sS]) systemctl --user enable --now "$u" ;;
                    *) echo "Skipped $u." ;;
                esac
            else
                echo "  [OK] user $u is active"
            fi
        fi
    done

    echo "  [INFO] xdg-desktop-portal-hyprland.service is D-Bus/session activated inside Hyprland (managed by setup-portals.sh)."
}

build_cffi_plugins() {
    local built=0
    local missing_build=0
    if ! has_bin g++ || ! has_bin pkg-config; then
        echo "  [WARN] g++ or pkg-config missing — cannot build CFFI plugins yet."
        return 0
    fi
    local mod
    for mod in gtk+-3.0 gio-unix-2.0 jsoncpp; do
        if ! pkg-config --exists "$mod" 2>/dev/null; then
            echo "  [WARN] pkg-config module '$mod' missing — install dev headers before building CFFI plugins."
            missing_build=1
        fi
    done
    [ "$missing_build" -eq 0 ] || return 0

    if plugin_needs_build "$REPO_ROOT/apps/taskbar/libgrouped_taskbar.so" \
        "$REPO_ROOT/apps/taskbar/grouped_taskbar.cpp" \
        "$REPO_ROOT/apps/common/waybar_cffi_module.h" \
        "$REPO_ROOT/apps/taskbar/build.sh"; then
        if [ -f "$REPO_ROOT/apps/taskbar/build.sh" ]; then
            echo "Building libgrouped_taskbar.so..."
            bash "$REPO_ROOT/apps/taskbar/build.sh"
            built=$((built + 1))
        fi
    else
        echo "Up to date: $REPO_ROOT/apps/taskbar/libgrouped_taskbar.so"
    fi

    if plugin_needs_build "$REPO_ROOT/apps/workspaces/libsliding_workspaces.so" \
        "$REPO_ROOT/apps/workspaces/sliding_workspaces.cpp" \
        "$REPO_ROOT/apps/common/waybar_cffi_module.h" \
        "$REPO_ROOT/apps/workspaces/build.sh"; then
        if [ -f "$REPO_ROOT/apps/workspaces/build.sh" ]; then
            echo "Building libsliding_workspaces.so..."
            bash "$REPO_ROOT/apps/workspaces/build.sh"
            built=$((built + 1))
        fi
    else
        echo "Up to date: $REPO_ROOT/apps/workspaces/libsliding_workspaces.so"
    fi

    if [ "$built" -gt 0 ]; then
        echo "Rebuilt $built CFFI plugin(s). Restart Waybar if it is currently running."
    fi
}

build_one_native_app() {
    local label="$1"
    local bin_path="$2"
    local src_path="$3"
    local build_sh="$4"
    shift 4
    local mod missing=0
    for mod in "$@"; do
        if ! pkg-config --exists "$mod" 2>/dev/null; then
            echo "  [WARN] Skipping $label — missing pkg-config module '$mod'."
            missing=1
        fi
    done
    [ "$missing" -eq 0 ] || return 0
    if [ -f "$build_sh" ] && plugin_needs_build "$bin_path" "$src_path" "$build_sh"; then
        echo "Building $label..."
        bash "$build_sh"
    else
        echo "Up to date: $bin_path"
    fi
}

build_native_apps() {
    if ! has_bin g++ || ! has_bin pkg-config; then
        echo "  [WARN] g++ or pkg-config missing — cannot build native GTK4 apps yet."
        return 0
    fi
    build_one_native_app "hypr-powermenu" \
        "$REPO_ROOT/apps/powermenu/hypr-powermenu" \
        "$REPO_ROOT/apps/powermenu/powermenu.cpp" \
        "$REPO_ROOT/apps/powermenu/build.sh" \
        gtk4-layer-shell-0 gtk4 jsoncpp
    build_one_native_app "hypr-popover" \
        "$REPO_ROOT/apps/popovers/hypr-popover" \
        "$REPO_ROOT/apps/popovers/quick_popover.cpp" \
        "$REPO_ROOT/apps/popovers/build.sh" \
        gtk4-layer-shell-0 gtk4
    build_one_native_app "hypr-freeze-overlay" \
        "$REPO_ROOT/apps/screenshot/hypr-freeze-overlay" \
        "$REPO_ROOT/apps/screenshot/freeze_overlay.cpp" \
        "$REPO_ROOT/apps/screenshot/build.sh" \
        gtk4-layer-shell-0 gtk4 gdk-pixbuf-2.0 jsoncpp
    build_one_native_app "hypr-settings" \
        "$REPO_ROOT/apps/settings/hypr-settings" \
        "$REPO_ROOT/apps/settings/hypr_settings.cpp" \
        "$REPO_ROOT/apps/settings/build.sh" \
        gtk4 jsoncpp
}

TARGETS=(hypr waybar rofi swaync)

print_plan() {
    check_deps
    echo ""
    echo "=== hyprland-enkush install plan (DRY RUN — no changes made) ==="
    echo "Repo root: $REPO_ROOT"
    local d
    for d in "${TARGETS[@]}"; do
        echo "  LINK  $XDG_CFG/$d  ->  $REPO_ROOT/.config/$d (existing backed up first)"
    done
    if [ "$INCLUDE_KITTY" -eq 1 ]; then
        echo "  LINK  $XDG_CFG/kitty/colors.conf  ->  $REPO_ROOT/.config/kitty/colors.conf (kitty.conf untouched)"
    else
        echo "  SKIP  $XDG_CFG/kitty (pass --include-kitty to link colors.conf only)"
    fi
    echo "  BUILD CFFI plugins if missing or outdated (libgrouped_taskbar.so, libsliding_workspaces.so)"
    echo "  BUILD Native GTK4 apps if missing or outdated (hypr-powermenu, hypr-popover, hypr-freeze-overlay, hypr-settings)"
    echo "  REND  hypr-config.py render --render-only (preserves config/user.toml)"
    echo "  WRAP  $LOCAL_BIN/hypr-settings   -> $REPO_ROOT/apps/settings/hypr-settings"
    echo "  WRAP  $LOCAL_BIN/hypr-powermenu  -> $REPO_ROOT/apps/powermenu/hypr-powermenu"
    echo "  WRAP  $LOCAL_BIN/hypr-config     -> $REPO_ROOT/scripts/hypr-config.py"
    echo "  MKDIR $XDG_DATA/hyprland-enkush/applications $XDG_CACHE/hyprland-enkush"
    echo "  NOTE  GNOME dconf/gsettings, config/user.toml, and wallpapers are NEVER overwritten."
    echo "  NOTE  Next steps:"
    echo "          bash install.sh --install-deps     # opt-in interactive apt install"
    echo "          bash install.sh --enable-services  # opt-in interactive services + rfkill"
    echo "          bash install.sh --apply            # link configs, build plugins, render"
}

apply_install() {
    local ts backup_dir d
    ts="$(date +%Y%m%d-%H%M%S)"
    backup_dir="$HOME/.config-backup-$ts"
    mkdir -p "$XDG_CFG" "$LOCAL_BIN" "$XDG_DATA/hyprland-enkush/applications" "$XDG_CACHE/hyprland-enkush"

    build_cffi_plugins
    build_native_apps

    # Render fresh configs inside repo without overwriting config/user.toml.
    python3 "$REPO_ROOT/scripts/hypr-config.py" render --render-only

    for d in "${TARGETS[@]}"; do
        local dest="$XDG_CFG/$d"
        local src="$REPO_ROOT/.config/$d"
        if [ -e "$dest" ] || [ -L "$dest" ]; then
            if [ "$(readlink -f "$dest" 2>/dev/null || true)" = "$(readlink -f "$src")" ]; then
                echo "Already linked: $dest"
                continue
            fi
            mkdir -p "$backup_dir"
            mv "$dest" "$backup_dir/$d"
            echo "Backed up $dest -> $backup_dir/$d"
        fi
        ln -s "$src" "$dest"
        echo "Linked $dest -> $src"
    done

    if [ "$INCLUDE_KITTY" -eq 1 ]; then
        mkdir -p "$XDG_CFG/kitty"
        local kdest="$XDG_CFG/kitty/colors.conf"
        local ksrc="$REPO_ROOT/.config/kitty/colors.conf"
        if [ -e "$kdest" ] || [ -L "$kdest" ]; then
            if [ "$(readlink -f "$kdest" 2>/dev/null || true)" != "$(readlink -f "$ksrc")" ]; then
                mkdir -p "$backup_dir/kitty"
                mv "$kdest" "$backup_dir/kitty/colors.conf"
                ln -s "$ksrc" "$kdest"
                echo "Linked $kdest -> $ksrc"
            else
                echo "Already linked: $kdest"
            fi
        else
            ln -s "$ksrc" "$kdest"
            echo "Linked $kdest -> $ksrc"
        fi
        local kcfg_dest="$XDG_CFG/kitty/kitty.conf"
        local kcfg_src="$REPO_ROOT/.config/kitty/kitty.conf"
        if [ ! -e "$kcfg_dest" ] && [ ! -L "$kcfg_dest" ] && [ -f "$kcfg_src" ]; then
            ln -s "$kcfg_src" "$kcfg_dest"
            echo "Linked missing $kcfg_dest -> $kcfg_src"
        elif [ -f "$kcfg_dest" ] && ! grep -Eq '^[[:space:]]*include[[:space:]]+colors\.conf' "$kcfg_dest"; then
            echo "NOTE: $kcfg_dest does not contain 'include colors.conf' — add it at the bottom for live theme sync."
        fi
    fi

    # Write executable wrappers in ~/.local/bin.
    cat > "$LOCAL_BIN/hypr-settings" <<EOF
#!/usr/bin/env bash
export PATH="\$HOME/.local/bin:/usr/local/bin:\$PATH"
exec "$REPO_ROOT/apps/settings/hypr-settings" "\$@"
EOF
    cat > "$LOCAL_BIN/hypr-powermenu" <<EOF
#!/usr/bin/env bash
export PATH="\$HOME/.local/bin:/usr/local/bin:\$PATH"
exec "$REPO_ROOT/apps/powermenu/hypr-powermenu" "\$@"
EOF
    cat > "$LOCAL_BIN/hypr-config" <<EOF
#!/usr/bin/env bash
export PATH="\$HOME/.local/bin:/usr/local/bin:\$PATH"
exec python3 "$REPO_ROOT/scripts/hypr-config.py" "\$@"
EOF
    chmod +x "$LOCAL_BIN/hypr-settings" "$LOCAL_BIN/hypr-powermenu" "$LOCAL_BIN/hypr-config"
    chmod +x "$REPO_ROOT/install.sh" "$REPO_ROOT/scripts/hypr-config.py" \
        "$REPO_ROOT/apps/settings/build.sh" \
        "$REPO_ROOT/apps/powermenu/build.sh" \
        "$REPO_ROOT/apps/popovers/build.sh" \
        "$REPO_ROOT/apps/screenshot/build.sh" \
        "$REPO_ROOT/apps/taskbar/build.sh" \
        "$REPO_ROOT/apps/workspaces/build.sh" \
        "$REPO_ROOT"/.config/hypr/scripts/*.sh

    echo ""
    echo "=== Post-Apply Check ==="
    case ":$PATH:" in
        *":$LOCAL_BIN:"*) ;;
        *)
            echo "  [WARN] $LOCAL_BIN is not currently on PATH — add to ~/.profile or ~/.bashrc:"
            echo "         export PATH=\"\$HOME/.local/bin:\$PATH\""
            ;;
    esac
    check_cursor_themes
    if has_bin rfkill && rfkill list bluetooth 2>/dev/null | grep -qi 'Soft blocked: yes'; then
        echo "  [WARN] Bluetooth is soft-blocked — run: rfkill unblock bluetooth"
    fi
    echo "Install complete. Rollback backup (if any): $backup_dir"
    echo "Run 'bash install.sh --enable-services' if Bluetooth/NetworkManager/PipeWire need enabling."
}

install_greeter() {
    local src="$REPO_ROOT/greeter/sddm-enkush"
    local dest="/usr/share/sddm/themes/sddm-enkush"
    echo "=== SDDM Qt6 QML Dependency Check ==="
    local qpkg missing_qml=()
    for qpkg in sddm qml6-module-qtquick qml6-module-qtquick-controls qml6-module-qtquick-layouts qml6-module-qtquick-window; do
        if pkg_installed "$qpkg"; then
            printf "  [OK]      %-34s %s\n" "$qpkg" "$(pkg_version "$qpkg")"
        else
            printf "  [MISSING] %-34s apt: %s\n" "$qpkg" "$qpkg"
            missing_qml+=("$qpkg")
        fi
    done
    if [ "${#missing_qml[@]}" -gt 0 ]; then
        echo "  NOTE: Install missing greeter packages first:"
        echo "        sudo apt install ${missing_qml[*]}"
    fi
    echo ""
    echo "This will copy $src to $dest (requires sudo) and will NOT alter GDM automatically."
    read -r -p "Proceed with opt-in SDDM theme copy? [y/N] " reply
    case "$reply" in
        [yY]|[yY][eE][sS])
            sudo mkdir -p /usr/share/sddm/themes
            sudo cp -r "$src" "$dest"
            echo "Copied to $dest. Add '[Theme]\\nCurrent=sddm-enkush' in /etc/sddm.conf.d/10-enkush.conf"
            echo "and enable SDDM when ready: sudo systemctl enable sddm"
            ;;
        *)
            echo "Aborted. No changes made."
            ;;
    esac
}

extract_wallpapers() {
    local wdir="$HOME/Pictures/wallpapers"
    if [ ! -d "$wdir" ]; then
        echo "Wallpaper directory not found: $wdir"
        exit 0
    fi
    shopt -s nullglob
    local zips=("$wdir"/*.zip)
    shopt -u nullglob
    if [ "${#zips[@]}" -eq 0 ]; then
        echo "No .zip archives found in $wdir (nothing to extract)."
        exit 0
    fi
    for z in "${zips[@]}"; do
        echo "Extracting (non-destructive unzip -n): $z"
        unzip -n "$z" -d "$wdir"
    done
}

case "$MODE" in
    dry-run) print_plan ;;
    check) check_deps ;;
    install-deps) install_deps ;;
    enable-services) enable_services ;;
    apply) apply_install ;;
    install-greeter) install_greeter ;;
    extract-wallpapers) extract_wallpapers ;;
esac
