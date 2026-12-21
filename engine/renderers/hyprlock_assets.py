"""Hyprlock 0.9.2 config renderer and anti-aliased RGBA PNG asset generators."""

from __future__ import annotations

import struct
import zlib
from pathlib import Path
from typing import Any

from ..color_math import Palette, hex_to_rgb, to_hypr_rgba


def _png_chunk(tag: bytes, payload: bytes) -> bytes:
    crc = zlib.crc32(tag + payload) & 0xFFFFFFFF
    return struct.pack("!I", len(payload)) + tag + payload + struct.pack("!I", crc)


def _encode_rgba_png(width: int, height: int, rows: list[bytearray]) -> bytes:
    raw = b"".join(b"\x00" + bytes(row) for row in rows)
    ihdr = struct.pack("!IIBBBBB", width, height, 8, 6, 0, 0, 0)
    idat = zlib.compress(raw, level=6)
    return (
        b"\x89PNG\r\n\x1a\n"
        + _png_chunk(b"IHDR", ihdr)
        + _png_chunk(b"IDAT", idat)
        + _png_chunk(b"IEND", b"")
    )


def _render_slanted_pill_png(
    fill_left: tuple[int, int, int],
    fill_right: tuple[int, int, int],
    border_rgb: tuple[int, int, int],
    width: int,
    height: int,
    skew: float,
    fill_alpha: float = 0.94,
    border_alpha: float = 0.92,
    border_px: float = 1.6,
    pad_x: float = 6.0,
    pad_y: float = 4.0,
    glow_rgb: tuple[int, int, int] | None = None,
    glow_strength: float = 0.0,
    outer_slashes: bool = False,
    clip_left: bool = False,
    clip_right: bool = False,
) -> bytes:
    """Render an anti-aliased slanted parallelogram PNG with optional soft alpha glow."""
    top_y = pad_y
    bot_y = height - pad_y
    h_span = max(1.0, bot_y - top_y)
    base_left_top = pad_x + skew
    base_right_top = width - pad_x

    rows: list[bytearray] = []
    for y in range(height):
        row = bytearray(width * 4)
        fy = y + 0.5
        t = (fy - top_y) / h_span
        xl = 0.0 if clip_left else (base_left_top - skew * t)
        xr = float(width) if clip_right else (base_right_top - skew * t)
        dy_top = fy - top_y
        dy_bot = bot_y - fy

        for x in range(width):
            fx = x + 0.5
            dx_l = (fx - xl) if not clip_left else 999.0
            dx_r = (xr - fx) if not clip_right else 999.0
            d_in = min(dx_l, dx_r, dy_top, dy_bot)

            r = g = b = 0.0
            a = 0.0

            # Soft outer alpha glow baked into PNG (zero Hyprlock bounding-box shadow artifacts).
            if glow_rgb is not None and glow_strength > 0.0 and d_in < 0.0:
                dist = -d_in
                if dist < 14.0:
                    ga = glow_strength * ((1.0 - dist / 14.0) ** 2.2)
                    r, g, b, a = glow_rgb[0], glow_rgb[1], glow_rgb[2], ga

            if d_in >= -1.0:
                cov = max(0.0, min(1.0, (d_in + 0.8) / 1.4))
                gt = max(0.0, min(1.0, (fx - (base_left_top - skew * t)) / max(1.0, base_right_top - base_left_top)))
                cr = fill_left[0] + (fill_right[0] - fill_left[0]) * gt
                cg = fill_left[1] + (fill_right[1] - fill_left[1]) * gt
                cb = fill_left[2] + (fill_right[2] - fill_left[2]) * gt
                ca = fill_alpha * cov
                if border_px > 0.0 and d_in < border_px:
                    bt = min(1.0, border_alpha)
                    cr = cr * (1.0 - bt) + border_rgb[0] * bt
                    cg = cg * (1.0 - bt) + border_rgb[1] * bt
                    cb = cb * (1.0 - bt) + border_rgb[2] * bt
                    ca = max(ca, border_alpha * cov)
                if ca > 0.0:
                    inv = 1.0 - ca
                    a_out = ca + a * inv
                    if a_out > 0.0:
                        r = (cr * ca + r * a * inv) / a_out
                        g = (cg * ca + g * a * inv) / a_out
                        b = (cb * ca + b * a * inv) / a_out
                        a = a_out

            if outer_slashes and glow_rgb is not None and top_y + 10.0 <= fy <= bot_y - 10.0:
                for offset, thick, sa in ((-18.0, 2.8, 0.85), (-10.0, 1.8, 0.36)):
                    dist_l = abs(fx - (xl + offset))
                    if dist_l < thick + 0.8:
                        sc = max(0.0, min(1.0, (thick + 0.5 - dist_l) / 1.1)) * sa
                        if sc > a:
                            r, g, b, a = glow_rgb[0], glow_rgb[1], glow_rgb[2], sc
                    dist_r = abs(fx - (xr - offset))
                    if dist_r < thick + 0.8:
                        sc = max(0.0, min(1.0, (thick + 0.5 - dist_r) / 1.1)) * sa
                        if sc > a:
                            r, g, b, a = glow_rgb[0], glow_rgb[1], glow_rgb[2], sc

            idx = x * 4
            row[idx] = max(0, min(255, int(r)))
            row[idx + 1] = max(0, min(255, int(g)))
            row[idx + 2] = max(0, min(255, int(b)))
            row[idx + 3] = max(0, min(255, int(a * 255.0)))
        rows.append(row)
    return _encode_rgba_png(width, height, rows)


def _render_lock_clock_png(palette: Palette, width: int = 500, height: int = 166) -> bytes:
    """Slanted hero clock banner with outer double slashes and baked soft glow."""
    return _render_slanted_pill_png(
        fill_left=hex_to_rgb(palette.primary),
        fill_right=hex_to_rgb(palette.primary_soft),
        border_rgb=hex_to_rgb(palette.primary_bright),
        width=width,
        height=height,
        skew=46.0,
        fill_alpha=0.96,
        border_alpha=0.90,
        border_px=2.0,
        pad_x=44.0,
        pad_y=18.0,
        glow_rgb=hex_to_rgb(palette.primary_glow),
        glow_strength=0.42,
        outer_slashes=True,
    )


def _render_lock_date_png(palette: Palette, width: int = 204, height: int = 44) -> bytes:
    """Compact slanted date pill overlapping the lower edge of the clock banner."""
    return _render_slanted_pill_png(
        fill_left=hex_to_rgb(palette.mantle),
        fill_right=hex_to_rgb(palette.surface),
        border_rgb=hex_to_rgb(palette.primary_border),
        width=width,
        height=height,
        skew=15.0,
        fill_alpha=0.94,
        border_alpha=0.88,
        border_px=1.6,
        pad_x=10.0,
        pad_y=4.0,
        glow_rgb=hex_to_rgb(palette.primary_glow),
        glow_strength=0.18,
    )


def _render_lock_submit_png(palette: Palette, width: int = 56, height: int = 46) -> bytes:
    """Slanted accent submit cap on the right edge of the password input field."""
    return _render_slanted_pill_png(
        fill_left=hex_to_rgb(palette.primary),
        fill_right=hex_to_rgb(palette.primary_soft),
        border_rgb=hex_to_rgb(palette.primary_bright),
        width=width,
        height=height,
        skew=12.0,
        fill_alpha=0.98,
        border_alpha=0.70,
        border_px=1.2,
        pad_x=2.0,
        pad_y=1.0,
        clip_right=False,
    )


def _render_lock_weather_png(palette: Palette, width: int = 166, height: int = 42) -> bytes:
    """Slanted bottom-left weather pill matching images/hyprlock.jpeg."""
    return _render_slanted_pill_png(
        fill_left=hex_to_rgb(palette.mantle),
        fill_right=hex_to_rgb(palette.surface),
        border_rgb=hex_to_rgb(palette.primary_border),
        width=width,
        height=height,
        skew=14.0,
        fill_alpha=0.86,
        border_alpha=0.55,
        border_px=1.3,
        pad_x=4.0,
        pad_y=2.0,
    )


def _render_lock_status_png(palette: Palette, width: int = 336, height: int = 42) -> bytes:
    """Slanted bottom-right status group pill matching images/hyprlock.jpeg."""
    return _render_slanted_pill_png(
        fill_left=hex_to_rgb(palette.mantle),
        fill_right=hex_to_rgb(palette.surface),
        border_rgb=hex_to_rgb(palette.primary_border),
        width=width,
        height=height,
        skew=14.0,
        fill_alpha=0.86,
        border_alpha=0.55,
        border_px=1.3,
        pad_x=4.0,
        pad_y=2.0,
    )


def _render_lock_power_png(palette: Palette, width: int = 62, height: int = 42) -> bytes:
    """Slanted far-right accent power cap matching images/hyprlock.jpeg."""
    return _render_slanted_pill_png(
        fill_left=hex_to_rgb(palette.primary),
        fill_right=hex_to_rgb(palette.primary_soft),
        border_rgb=hex_to_rgb(palette.primary_bright),
        width=width,
        height=height,
        skew=14.0,
        fill_alpha=0.96,
        border_alpha=0.80,
        border_px=1.3,
        pad_x=2.0,
        pad_y=2.0,
        glow_rgb=hex_to_rgb(palette.primary_glow),
        glow_strength=0.22,
    )


def _render_hyprlock_module(cfg: dict[str, Any], p: Palette, face_exists: bool) -> str:
    t = cfg["typography"]
    font = t["font_family"]
    clock_size = min(82, int(t["lock_clock_size"]))
    face_path = (
        "~/.face" if (Path.home() / ".face").is_file()
        else ("~/.face.icon" if (Path.home() / ".face.icon").is_file() else "")
    )
    if face_exists and face_path:
        avatar_block = f"""image {{
    monitor =
    path = {face_path}
    size = 128
    rounding = -1
    border_size = 4
    border_color = {to_hypr_rgba(p.primary_bright, 0.96)}
    shadow_passes = 3
    shadow_size = 14
    shadow_color = {to_hypr_rgba(p.primary_glow, 0.45)}
    position = 0, -24
    halign = center
    valign = center
    zindex = 2
}}"""
    else:
        avatar_bg = "#171B2E" if p.mode == "light" else p.surface
        avatar_fg = "#F1F5F9" if p.mode == "light" else p.text
        avatar_block = f"""shape {{
    monitor =
    size = 128, 128
    color = {to_hypr_rgba(avatar_bg, 0.90)}
    rounding = -1
    border_size = 4
    border_color = {to_hypr_rgba(p.primary_bright, 0.96)}
    shadow_passes = 3
    shadow_size = 14
    shadow_color = {to_hypr_rgba(p.primary_glow, 0.45)}
    position = 0, -24
    halign = center
    valign = center
    zindex = 2
}}

label {{
    monitor =
    text = \U000F0004
    color = {to_hypr_rgba(avatar_fg, 0.96)}
    font_size = 62
    font_family = {font}
    position = 0, -24
    halign = center
    valign = center
    zindex = 3
}}"""

    bg_source = "~/.local/state/hyprland-enkush/current-wallpaper" if (
        Path.home() / ".local/state/hyprland-enkush/current-wallpaper"
    ).exists() else "screenshot"

    # Match Dark/Light mode on date pill, input field, and bottom status pills cleanly.
    pill_fg = p.text
    input_bg = "#E2E8F0" if p.mode == "light" else p.surface
    input_fg = "#0F172A" if p.mode == "light" else p.text
    input_icon_fg = "#475569" if p.mode == "light" else p.subtext
    input_alpha = 0.92 if p.mode == "light" else 0.88

    return f"""# Generated by engine/renderer.py — DO NOT EDIT MANUALLY.
# Hyprlock 0.9.2 redesign matching images/hyprlock.jpeg (Mode: {p.mode}).
# Slanted PNG assets bake soft alpha glow (shadow_passes = 0 on images to avoid box artifacts).
# Monochrome Nerd Font icons only; single font_family name for Cairo/Pango compatibility.

general {{
    hide_cursor = false
    ignore_empty_input = true
    immediate_render = true
    text_trim = true
}}

background {{
    monitor =
    path = {bg_source}
    color = {to_hypr_rgba(p.bg, 1.0)}
    blur_passes = {int(cfg['appearance']['blur_passes'])}
    blur_size = {int(cfg['appearance']['blur_size'])}
    noise = 0.012
    contrast = 0.94
    brightness = {"0.68" if p.mode == "light" else "0.52"}
    vibrancy = 0.24
}}

# Slanted hero clock banner with baked outer glow & parallel accent slashes.
image {{
    monitor =
    path = ~/.config/hypr/assets/lock-clock-bg.png
    size = 166
    rounding = 0
    border_size = 0
    shadow_passes = 0
    position = 0, 194
    halign = center
    valign = center
    zindex = 1
}}

label {{
    monitor =
    text = cmd[update:1000] date +"%H:%M"
    color = {to_hypr_rgba(p.on_primary, 1.0)}
    font_size = {clock_size}
    font_family = {font}
    shadow_passes = 1
    shadow_size = 3
    shadow_color = {to_hypr_rgba("#000000", 0.35)}
    position = 0, 194
    halign = center
    valign = center
    zindex = 2
}}

# Compact slanted date pill overlapping lower edge of the clock banner.
image {{
    monitor =
    path = ~/.config/hypr/assets/lock-date-bg.png
    size = 44
    rounding = 0
    border_size = 0
    shadow_passes = 0
    position = 0, 118
    halign = center
    valign = center
    zindex = 3
}}

label {{
    monitor =
    text = cmd[update:60000] date +"%a, %b %d"
    color = {to_hypr_rgba(pill_fg, 0.96)}
    font_size = 15
    font_family = {font}
    position = 0, 118
    halign = center
    valign = center
    zindex = 4
}}

{avatar_block}

# Rounded password input field with lock glyph on left and slanted submit cap on right.
input-field {{
    monitor =
    size = 348, 50
    outline_thickness = 2
    dots_size = 0.25
    dots_spacing = 0.26
    dots_center = true
    outer_color = {to_hypr_rgba(p.primary_border, 0.95)}
    inner_color = {to_hypr_rgba(input_bg, input_alpha)}
    font_color = {to_hypr_rgba(input_fg, 1.0)}
    fade_on_empty = false
    placeholder_text = Enter password...
    hide_input = false
    check_color = {to_hypr_rgba(p.primary_soft, 1.0)}
    fail_color = {to_hypr_rgba(p.critical, 1.0)}
    fail_text = Incorrect password
    capslock_color = {to_hypr_rgba(p.warning, 1.0)}
    bothlock_color = {to_hypr_rgba(p.warning, 1.0)}
    numlock_color = -1
    swap_font_color = false
    rounding = 12
    shadow_passes = 2
    shadow_size = 10
    shadow_color = {to_hypr_rgba(p.primary_glow, 0.35)}
    position = 0, -148
    halign = center
    valign = center
    zindex = 1
}}

label {{
    monitor =
    text = \U000F033E
    color = {to_hypr_rgba(input_icon_fg, 0.92)}
    font_size = 16
    font_family = {font}
    position = -148, -148
    halign = center
    valign = center
    zindex = 3
}}

image {{
    monitor =
    path = ~/.config/hypr/assets/lock-submit-bg.png
    size = 38
    rounding = 0
    border_size = 0
    shadow_passes = 0
    position = 143, -148
    halign = center
    valign = center
    zindex = 2
}}

label {{
    monitor =
    text = \U000F0142
    color = {to_hypr_rgba(p.on_primary, 1.0)}
    font_size = 18
    font_family = {font}
    position = 144, -148
    halign = center
    valign = center
    zindex = 3
}}

# Bottom floating bar — slanted weather pill (left).
image {{
    monitor =
    path = ~/.config/hypr/assets/lock-weather-bg.png
    size = 42
    rounding = 0
    border_size = 0
    shadow_passes = 0
    position = 24, 18
    halign = left
    valign = bottom
    zindex = 1
}}

label {{
    monitor =
    text = cmd[update:600000] ~/.config/hypr/scripts/weather.sh --lock
    color = {to_hypr_rgba(pill_fg, 0.96)}
    font_size = 14
    font_family = {font}
    position = 46, 18
    halign = left
    valign = bottom
    zindex = 2
}}

# Bottom floating bar — clean center spacer matching images/hyprlock.jpeg.
shape {{
    monitor =
    size = 480, 38
    color = {to_hypr_rgba(p.mantle, 0.45)}
    rounding = 10
    border_size = 1
    border_color = {to_hypr_rgba(p.primary_border, 0.30)}
    position = -112, 20
    halign = center
    valign = bottom
    zindex = 1
}}

# Bottom floating bar — slanted right status pill + slanted power cap.
image {{
    monitor =
    path = ~/.config/hypr/assets/lock-status-bg.png
    size = 42
    rounding = 0
    border_size = 0
    shadow_passes = 0
    position = -68, 18
    halign = right
    valign = bottom
    zindex = 1
}}

label {{
    monitor =
    text = cmd[update:1000] ~/.config/hypr/scripts/kb-layout.sh --plain
    color = {to_hypr_rgba(pill_fg, 0.96)}
    font_size = 13
    font_family = {font}
    position = -336, 18
    halign = right
    valign = bottom
    zindex = 2
}}

label {{
    monitor =
    text = cmd[update:10000] ~/.config/hypr/scripts/lock-status.sh wifi
    color = {to_hypr_rgba(pill_fg, 0.96)}
    font_size = 13
    font_family = {font}
    position = -256, 18
    halign = right
    valign = bottom
    zindex = 2
}}

label {{
    monitor =
    text = cmd[update:15000] ~/.config/hypr/scripts/lock-status.sh battery
    color = {to_hypr_rgba(pill_fg, 0.96)}
    font_size = 13
    font_family = {font}
    position = -172, 18
    halign = right
    valign = bottom
    zindex = 2
}}

label {{
    monitor =
    text = cmd[update:5000] ~/.config/hypr/scripts/lock-status.sh audio
    color = {to_hypr_rgba(pill_fg, 0.96)}
    font_size = 14
    font_family = {font}
    position = -102, 18
    halign = right
    valign = bottom
    zindex = 2
}}

image {{
    monitor =
    path = ~/.config/hypr/assets/lock-power-bg.png
    size = 42
    rounding = 0
    border_size = 0
    shadow_passes = 0
    position = -20, 18
    halign = right
    valign = bottom
    zindex = 1
}}

label {{
    monitor =
    text = \U000F0425
    color = {to_hypr_rgba(p.on_primary, 1.0)}
    font_size = 18
    font_family = {font}
    position = -42, 18
    halign = right
    valign = bottom
    zindex = 2
}}
"""
