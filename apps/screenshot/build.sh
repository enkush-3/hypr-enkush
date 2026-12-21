#!/usr/bin/env bash
# Build native GTK4 + gtk4-layer-shell freeze-frame screenshot overlay (hypr-freeze-overlay).
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT_BIN="$SCRIPT_DIR/hypr-freeze-overlay"

if ! command -v g++ >/dev/null 2>&1 || ! command -v pkg-config >/dev/null 2>&1; then
    echo "Error: g++ and pkg-config are required to build hypr-freeze-overlay" >&2
    exit 1
fi

for pkg in gtk4-layer-shell-0 gtk4 gdk-pixbuf-2.0 jsoncpp; do
    if ! pkg-config --exists "$pkg"; then
        echo "Error: missing pkg-config package '$pkg'" >&2
        exit 1
    fi
done

mapfile -t CFLAGS < <(pkg-config --cflags gtk4-layer-shell-0 gtk4 gdk-pixbuf-2.0 jsoncpp | tr ' ' '\n' | grep -v '^$')
mapfile -t LIBS < <(pkg-config --libs gtk4-layer-shell-0 gtk4 gdk-pixbuf-2.0 jsoncpp | tr ' ' '\n' | grep -v '^$')

# Ensure libgtk4-layer-shell precedes libwayland-client in ELF DT_NEEDED order.
g++ -std=c++17 -O2 -Wall -Wextra -Werror \
    "$SCRIPT_DIR/freeze_overlay.cpp" \
    "${CFLAGS[@]}" \
    -o "$OUT_BIN" \
    -Wl,--no-as-needed -lgtk4-layer-shell -Wl,--as-needed \
    "${LIBS[@]}"

chmod +x "$OUT_BIN"
echo "Built $OUT_BIN"
