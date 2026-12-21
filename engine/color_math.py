"""Color palette derivation and WCAG contrast math for dark & light modes."""

from __future__ import annotations

import colorsys
import re
from dataclasses import dataclass

HEX_RE = re.compile(r"^#?([0-9a-fA-F]{6})$")

DARK_BASE: dict[str, str] = {
    "bg": "#0F111E",
    "mantle": "#0B0D18",
    "surface": "#171B2E",
    "surface_alt": "#1F243D",
    "overlay": "#2B3252",
    "text": "#F1F5F9",
    "subtext": "#94A3B8",
    "shadow_hex": "#000000",
    "shadow_alpha": "0.45",
    "critical": "#EF4444",
    "warning": "#F59E0B",
    "success": "#10B981",
}

LIGHT_BASE: dict[str, str] = {
    "bg": "#F4F6FB",
    "mantle": "#E6EAF4",
    "surface": "#FFFFFF",
    "surface_alt": "#E2E8F0",
    "overlay": "#CBD5E1",
    "text": "#0F172A",
    "subtext": "#475569",
    "shadow_hex": "#0F172A",
    "shadow_alpha": "0.16",
    "critical": "#DC2626",
    "warning": "#D97706",
    "success": "#059669",
}

ANSI_DARK: dict[str, str] = {
    "color0": "#1F243D",
    "color8": "#475569",
    "color1": "#EF4444",
    "color9": "#F87171",
    "color2": "#10B981",
    "color10": "#34D399",
    "color3": "#F59E0B",
    "color11": "#FBBF24",
    "color4": "#60A5FA",
    "color12": "#93C5FD",
    "color5": "#C084FC",
    "color13": "#D8B4FE",
    "color6": "#2DD4BF",
    "color14": "#5EEAD4",
    "color7": "#CBD5E1",
    "color15": "#F1F5F9",
}

ANSI_LIGHT: dict[str, str] = {
    "color0": "#0F172A",
    "color8": "#475569",
    "color1": "#B91C1C",
    "color9": "#DC2626",
    "color2": "#047857",
    "color10": "#059669",
    "color3": "#B45309",
    "color11": "#D97706",
    "color4": "#1D4ED8",
    "color12": "#2563EB",
    "color5": "#6D28D9",
    "color13": "#7C3AED",
    "color6": "#0F766E",
    "color14": "#0D9488",
    "color7": "#334155",
    "color15": "#0F172A",
}


def normalize_hex(value: str) -> str:
    """Validate and normalize a 6-digit hex color to uppercase ``#RRGGBB``."""
    match = HEX_RE.match(value.strip())
    if not match:
        raise ValueError(f"Invalid hex color: {value!r}")
    return f"#{match.group(1).upper()}"


def is_valid_hex(value: str) -> bool:
    """Return True if *value* is a valid 6-digit hex color."""
    return bool(HEX_RE.match(value.strip()))


def hex_to_rgb(value: str) -> tuple[int, int, int]:
    """Convert ``#RRGGBB`` to ``(r, g, b)`` integers in 0..255."""
    h = normalize_hex(value)[1:]
    return int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16)


def rgb_to_hex(r: int, g: int, b: int) -> str:
    """Convert ``(r, g, b)`` integers to uppercase ``#RRGGBB``."""
    rc = max(0, min(255, round(r)))
    gc = max(0, min(255, round(g)))
    bc = max(0, min(255, round(b)))
    return f"#{rc:02X}{gc:02X}{bc:02X}"


def mix_hex(color_a: str, color_b: str, weight_b: float) -> str:
    """Linearly interpolate between *color_a* and *color_b* (weight_b in 0..1)."""
    w = max(0.0, min(1.0, weight_b))
    ra, ga, ba = hex_to_rgb(color_a)
    rb, gb, bb = hex_to_rgb(color_b)
    return rgb_to_hex(
        ra + (rb - ra) * w,
        ga + (gb - ga) * w,
        ba + (bb - ba) * w,
    )


def shift_hsl(color: str, dl: float = 0.0, ds: float = 0.0, dh: float = 0.0) -> str:
    """Adjust hue/saturation/lightness of a hex color and return ``#RRGGBB``."""
    r, g, b = (c / 255.0 for c in hex_to_rgb(color))
    h, l, s = colorsys.rgb_to_hls(r, g, b)
    h = (h + dh) % 1.0
    l = max(0.0, min(1.0, l + dl))
    s = max(0.0, min(1.0, s + ds))
    nr, ng, nb = colorsys.hls_to_rgb(h, l, s)
    return rgb_to_hex(nr * 255.0, ng * 255.0, nb * 255.0)


def _srgb_channel_to_linear(channel: int) -> float:
    c = channel / 255.0
    if c <= 0.04045:
        return c / 12.92
    return ((c + 0.055) / 1.055) ** 2.4


def relative_luminance(color: str) -> float:
    """Compute WCAG 2.1 relative luminance for ``#RRGGBB``."""
    r, g, b = hex_to_rgb(color)
    return (
        0.2126 * _srgb_channel_to_linear(r)
        + 0.7152 * _srgb_channel_to_linear(g)
        + 0.0722 * _srgb_channel_to_linear(b)
    )


def contrast_ratio(fg: str, bg: str) -> float:
    """Compute WCAG 2.1 contrast ratio between two hex colors."""
    l1 = relative_luminance(fg)
    l2 = relative_luminance(bg)
    lighter = max(l1, l2)
    darker = min(l1, l2)
    return (lighter + 0.05) / (darker + 0.05)


def best_on_color(bg: str, light: str = "#FFFFFF", dark: str = "#0B0D18") -> str:
    """Pick the foreground color with higher WCAG contrast on *bg*."""
    ratio_light = contrast_ratio(light, bg)
    ratio_dark = contrast_ratio(dark, bg)
    if ratio_light >= 4.5 and ratio_light >= ratio_dark:
        return normalize_hex(light)
    if ratio_dark >= 4.5 and ratio_dark >= ratio_light:
        return normalize_hex(dark)
    return normalize_hex(light if ratio_light >= ratio_dark else dark)


def to_hypr_rgba(color: str, alpha: float = 1.0) -> str:
    """Format hex color as Hyprland ``rgba(rrggbbaa)``."""
    h = normalize_hex(color)[1:].lower()
    a = max(0, min(255, round(alpha * 255)))
    return f"rgba({h}{a:02x})"


def to_css_rgba(color: str, alpha: float = 1.0) -> str:
    """Format hex color as CSS ``rgba(r, g, b, a)``."""
    r, g, b = hex_to_rgb(color)
    a = max(0.0, min(1.0, alpha))
    return f"rgba({r}, {g}, {b}, {a:.2f})"


def ensure_min_contrast_bg(
    primary: str,
    fg_light: str = "#FFFFFF",
    fg_dark: str = "#0B0D18",
    min_ratio: float = 4.5,
) -> tuple[str, str]:
    """Return ``(on_primary, adjusted_primary)`` guaranteeing >= min_ratio contrast."""
    primary_n = normalize_hex(primary)
    rl = contrast_ratio(fg_light, primary_n)
    rd = contrast_ratio(fg_dark, primary_n)
    if max(rl, rd) >= min_ratio:
        return (normalize_hex(fg_light) if rl >= rd else normalize_hex(fg_dark)), primary_n

    for step in range(1, 35):
        delta = step * 0.02
        darker = shift_hsl(primary_n, dl=-delta)
        if contrast_ratio(fg_light, darker) >= min_ratio:
            return normalize_hex(fg_light), darker
        lighter = shift_hsl(primary_n, dl=delta)
        if contrast_ratio(fg_dark, lighter) >= min_ratio:
            return normalize_hex(fg_dark), lighter
    return best_on_color(primary_n, fg_light, fg_dark), primary_n


def ensure_min_contrast_fg(fg: str, bg: str, mode: str, min_ratio: float = 4.5) -> str:
    """Adjust *fg* darker (light mode) or lighter (dark mode) until ratio >= min_ratio."""
    fg_n = normalize_hex(fg)
    bg_n = normalize_hex(bg)
    if contrast_ratio(fg_n, bg_n) >= min_ratio:
        return fg_n
    direction = -0.02 if mode == "light" else 0.02
    candidate = fg_n
    for _ in range(40):
        candidate = shift_hsl(candidate, dl=direction)
        if contrast_ratio(candidate, bg_n) >= min_ratio:
            return candidate
    return "#0F172A" if mode == "light" else "#F1F5F9"


def effective_icon_theme(configured_theme: str, mode: str) -> str:
    """Auto-pair Papirus-Dark / Papirus-Light unless the user chose another theme."""
    cleaned = configured_theme.strip()
    if cleaned in ("", "Papirus-Dark", "Papirus-Light"):
        return "Papirus-Light" if mode == "light" else "Papirus-Dark"
    return cleaned


@dataclass(frozen=True)
class Palette:
    """Complete derived theme palette for a given preset + dark/light mode."""

    mode: str
    preset_name: str
    preset_label: str
    primary_raw: str
    primary: str
    primary_soft: str
    primary_bright: str
    primary_dim: str
    primary_tint: str
    primary_glow: str
    primary_text: str
    primary_border: str
    on_primary: str
    on_primary_tint: str
    badge_accent: str
    bg: str
    mantle: str
    surface: str
    surface_alt: str
    overlay: str
    text: str
    subtext: str
    shadow_hex: str
    shadow_alpha: float
    shadow_css: str
    critical: str
    critical_soft: str
    warning: str
    success: str
    on_primary_ratio: float
    primary_text_ratio: float

    def ansi_palette(self) -> dict[str, str]:
        """Return ANSI 16-color terminal palette suited for current mode."""
        base = dict(ANSI_LIGHT if self.mode == "light" else ANSI_DARK)
        base["color5"] = self.primary_text
        base["color13"] = self.primary_soft if self.mode == "dark" else self.primary_raw
        return base

    def as_dict(self) -> dict[str, str]:
        """Return string-valued token map for templates and diagnostics."""
        return {
            "mode": self.mode,
            "primary": self.primary,
            "primary_raw": self.primary_raw,
            "primary_soft": self.primary_soft,
            "primary_bright": self.primary_bright,
            "primary_dim": self.primary_dim,
            "primary_tint": self.primary_tint,
            "primary_glow": self.primary_glow,
            "primary_text": self.primary_text,
            "primary_border": self.primary_border,
            "on_primary": self.on_primary,
            "on_primary_tint": self.on_primary_tint,
            "badge_accent": self.badge_accent,
            "bg": self.bg,
            "mantle": self.mantle,
            "surface": self.surface,
            "surface_alt": self.surface_alt,
            "overlay": self.overlay,
            "text": self.text,
            "subtext": self.subtext,
            "shadow_css": self.shadow_css,
            "critical": self.critical,
            "critical_soft": self.critical_soft,
            "warning": self.warning,
            "success": self.success,
        }


def derive_palette(
    primary_hex: str,
    neutrals: dict[str, str] | None = None,
    preset_name: str = "custom",
    preset_label: str = "Custom",
    mode: str = "dark",
) -> Palette:
    """Derive a cohesive WCAG-compliant dark or light palette from one primary hex."""
    mode_norm = "light" if str(mode).strip().lower() == "light" else "dark"
    base = dict(LIGHT_BASE if mode_norm == "light" else DARK_BASE)
    if neutrals and mode_norm == "dark":
        # Preserve preset dark neutral overrides when supplied.
        for k in ("bg", "mantle", "surface", "surface_alt", "overlay", "text", "subtext", "critical", "warning", "success"):
            if k in neutrals:
                base[k] = neutrals[k]

    bg = normalize_hex(base["bg"])
    mantle = normalize_hex(base["mantle"])
    surface = normalize_hex(base["surface"])
    surface_alt = normalize_hex(base["surface_alt"])
    overlay = normalize_hex(base["overlay"])
    text = normalize_hex(base["text"])
    subtext = normalize_hex(base["subtext"])
    shadow_hex = normalize_hex(base["shadow_hex"])
    shadow_alpha = float(base["shadow_alpha"])
    shadow_css = to_css_rgba(shadow_hex, shadow_alpha)

    primary_raw = normalize_hex(primary_hex)
    fg_dark_ref = "#0B0D18" if mode_norm == "dark" else "#0F172A"
    on_primary, primary = ensure_min_contrast_bg(
        primary_raw,
        fg_light="#FFFFFF",
        fg_dark=fg_dark_ref,
        min_ratio=4.5,
    )

    if mode_norm == "light":
        # Slightly deeper borders and accessible accent text on white/light surfaces.
        primary_text = ensure_min_contrast_fg(primary_raw, surface, mode="light", min_ratio=4.5)
        primary_border = ensure_min_contrast_fg(primary_raw, bg, mode="light", min_ratio=3.2)
        primary_soft = shift_hsl(primary_raw, dl=0.05, ds=0.02, dh=0.03)
        primary_bright = shift_hsl(primary_border, dl=-0.04, ds=0.04)
        primary_dim = mix_hex(primary_raw, bg, 0.78)
        primary_tint = mix_hex(primary_raw, "#FFFFFF", 0.84)
        primary_glow = primary_border
        on_primary_tint = ensure_min_contrast_fg("#0F172A", primary_tint, mode="light", min_ratio=4.5)
        badge_accent = "#0F766E" if primary_raw == "#7C3AED" else shift_hsl(primary_border, dl=-0.05, ds=0.04)
        critical = normalize_hex(base["critical"])
        critical_soft = mix_hex(critical, surface, 0.84)
    else:
        primary_text = ensure_min_contrast_fg(primary_raw, surface, mode="dark", min_ratio=4.5)
        primary_border = primary_raw
        primary_soft = shift_hsl(primary_raw, dl=0.07, ds=0.02, dh=0.035)
        primary_bright = shift_hsl(primary_raw, dl=0.14, ds=0.04, dh=0.02)
        primary_dim = mix_hex(primary_raw, bg, 0.62)
        primary_tint = mix_hex(primary_raw, "#FFFFFF", 0.84)
        primary_glow = shift_hsl(primary_raw, dl=0.10, ds=0.06)
        on_primary_tint = best_on_color(primary_tint, light="#FFFFFF", dark="#0F172A")
        badge_accent = "#2DD4BF" if primary_raw == "#7C3AED" else shift_hsl(primary_raw, dl=0.16, ds=0.06)
        critical = normalize_hex(base["critical"])
        critical_soft = mix_hex(critical, bg, 0.72)

    return Palette(
        mode=mode_norm,
        preset_name=preset_name,
        preset_label=preset_label,
        primary_raw=primary_raw,
        primary=primary,
        primary_soft=primary_soft,
        primary_bright=primary_bright,
        primary_dim=primary_dim,
        primary_tint=primary_tint,
        primary_glow=primary_glow,
        primary_text=primary_text,
        primary_border=primary_border,
        on_primary=on_primary,
        on_primary_tint=on_primary_tint,
        badge_accent=badge_accent,
        bg=bg,
        mantle=mantle,
        surface=surface,
        surface_alt=surface_alt,
        overlay=overlay,
        text=text,
        subtext=subtext,
        shadow_hex=shadow_hex,
        shadow_alpha=shadow_alpha,
        shadow_css=shadow_css,
        critical=critical,
        critical_soft=critical_soft,
        warning=normalize_hex(base["warning"]),
        success=normalize_hex(base["success"]),
        on_primary_ratio=round(contrast_ratio(on_primary, primary), 2),
        primary_text_ratio=round(contrast_ratio(primary_text, surface), 2),
    )
