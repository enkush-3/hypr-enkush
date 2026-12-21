#!/usr/bin/env bash
# Build native GTK4 Hypr Settings binary (hypr-settings).
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT_BIN="$SCRIPT_DIR/hypr-settings"

if ! command -v g++ >/dev/null 2>&1 || ! command -v pkg-config >/dev/null 2>&1; then
    echo "Error: g++ and pkg-config are required to build hypr-settings" >&2
    exit 1
fi

for pkg in gtk4 jsoncpp; do
    if ! pkg-config --exists "$pkg"; then
        echo "Error: missing pkg-config package '$pkg'" >&2
        exit 1
    fi
done

mapfile -t CFLAGS < <(pkg-config --cflags gtk4 jsoncpp | tr ' ' '\n' | grep -v '^$')
mapfile -t LIBS < <(pkg-config --libs gtk4 jsoncpp | tr ' ' '\n' | grep -v '^$')

g++ -std=c++17 -O2 -Wall -Wextra -Werror \
    "$SCRIPT_DIR/hypr_settings.cpp" \
    "${CFLAGS[@]}" \
    -o "$OUT_BIN" \
    "${LIBS[@]}" -lpthread

chmod +x "$OUT_BIN"
echo "Built $OUT_BIN"
