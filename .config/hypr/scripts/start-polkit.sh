#!/usr/bin/env bash
# Starts the first installed polkit authentication agent cleanly inside Hyprland.
# Prefers GNOME's policykit-1-gnome agent over KDE/other fallbacks.
set -euo pipefail

uid="$(id -u)"
for agent in \
    /usr/lib/policykit-1-gnome/polkit-gnome-authentication-agent-1 \
    /usr/libexec/polkit-gnome-authentication-agent-1 \
    /usr/libexec/hyprpolkitagent \
    /usr/lib/hyprpolkitagent/hyprpolkitagent \
    /usr/lib/x86_64-linux-gnu/libexec/polkit-kde-authentication-agent-1 \
    /usr/lib/mate-polkit/polkit-mate-authentication-agent-1; do
    if [ -x "$agent" ]; then
        if ! pgrep -u "$uid" -f "^${agent}( |$)" >/dev/null 2>&1; then
            setsid -f "$agent" >/dev/null 2>&1 </dev/null
        fi
        exit 0
    fi
done
exit 0
