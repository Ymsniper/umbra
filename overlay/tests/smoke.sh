#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0
set -euo pipefail
cd "$(dirname "$0")/../.."
if ! command -v lua >/dev/null; then
    echo "Lua is required for fullscreen focus tests." >&2
    exit 1
fi
lua overlay/tests/fullscreen_focus.lua
output=$(mktemp -d)
trap 'rm -rf "$output"' EXIT
target=${CARGO_TARGET_DIR:-"$PWD/build/cargo"}
cargo build --locked --release --manifest-path overlay/Cargo.toml --target-dir "$target"
"${CXX:-c++}" -std=c++17 -Isrc overlay/tests/smoke.cpp src/menu.cpp src/sonar.cpp \
    "$target/release/libumbra_overlay.a" -lX11 -lXext -lXtst -lpthread -ldl -o "$output/smoke"
timeout 20 xvfb-run -a -s '-screen 0 1024x768x24 +extension GLX' \
    env -u HYPRLAND_INSTANCE_SIGNATURE -u WAYLAND_DISPLAY UMBRA_SMOKE_XVFB=1 LIBGL_ALWAYS_SOFTWARE=1 "$output/smoke"
