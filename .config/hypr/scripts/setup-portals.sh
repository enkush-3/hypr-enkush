#!/usr/bin/env bash
# Ensures clean XDG desktop portal state inside Hyprland so Flatpak apps
# (Zen Browser theme sync + file picker) work reliably on every boot.
set -euo pipefail

export PATH="$HOME/.local/bin:/usr/local/bin:$PATH"

# Import session variables into systemd user manager & D-Bus activation env.
if command -v systemctl >/dev/null 2>&1; then
    systemctl --user import-environment WAYLAND_DISPLAY DISPLAY XDG_CURRENT_DESKTOP XDG_SESSION_TYPE XDG_SESSION_DESKTOP 2>/dev/null || true
    # Stop GNOME portal inside Hyprland so GTK file-picker / settings portal binds cleanly.
    systemctl --user stop xdg-desktop-portal-gnome.service 2>/dev/null || true
fi
if command -v dbus-update-activation-environment >/dev/null 2>&1; then
    dbus-update-activation-environment --systemd WAYLAND_DISPLAY DISPLAY XDG_CURRENT_DESKTOP XDG_SESSION_TYPE XDG_SESSION_DESKTOP 2>/dev/null || true
fi

if command -v pkill >/dev/null 2>&1; then
    pkill -x xdg-desktop-portal-gnome 2>/dev/null || true
fi

# Restart portal daemons cleanly only when systemd user services exist.
if command -v systemctl >/dev/null 2>&1; then
    systemctl --user restart xdg-desktop-portal-gtk.service 2>/dev/null || true
    systemctl --user restart xdg-desktop-portal.service 2>/dev/null || true
fi
exit 0
