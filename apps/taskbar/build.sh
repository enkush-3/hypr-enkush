#!/usr/bin/env bash
# Build native Waybar CFFI grouped taskbar plugin (libgrouped_taskbar.so).
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
OUT_SO="$SCRIPT_DIR/libgrouped_taskbar.so"
WAYBAR_DEST="$REPO_ROOT/.config/waybar/cffi/libgrouped_taskbar.so"

if ! command -v g++ >/dev/null 2>&1 || ! command -v pkg-config >/dev/null 2>&1; then
    echo "Error: g++ and pkg-config are required to build libgrouped_taskbar.so" >&2
    exit 1
fi

mapfile -t CFLAGS < <(pkg-config --cflags gtk+-3.0 gio-unix-2.0 jsoncpp | tr ' ' '\n' | grep -v '^$')
mapfile -t LIBS < <(pkg-config --libs gtk+-3.0 gio-unix-2.0 jsoncpp | tr ' ' '\n' | grep -v '^$')

g++ -std=c++17 -O2 -shared -fPIC -Wall -Wextra \
    -I"$REPO_ROOT/apps/common" \
    "$SCRIPT_DIR/grouped_taskbar.cpp" \
    "${CFLAGS[@]}" \
    -o "$OUT_SO" \
    "${LIBS[@]}" -lpthread

mkdir -p "$(dirname "$WAYBAR_DEST")"
ln -sf "../../../apps/taskbar/libgrouped_taskbar.so" "$WAYBAR_DEST"
echo "Built $OUT_SO and linked $WAYBAR_DEST"
