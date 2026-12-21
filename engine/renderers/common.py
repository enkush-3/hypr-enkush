"""Shared formatting and opacity helpers for target renderers."""

from __future__ import annotations

from typing import Any

from ..color_math import Palette


def _split_bind(binding: str) -> tuple[str, str]:
    mods, key = binding.split(",", 1)
    return mods.strip(), key.strip()


def _keybind_label(binding: str) -> str:
    mods, key = _split_bind(binding)
    parts = [m.capitalize() for m in mods.split() if m]
    parts.append(key)
    return "+".join(parts)


def _effective_modal_opacity(p: Palette, a: dict[str, Any]) -> float:
    base = float(a["modal_opacity"])
    return min(0.95, base + 0.05) if p.mode == "light" else base


def _effective_bar_opacity(p: Palette, a: dict[str, Any]) -> float:
    base = float(a["bar_opacity"])
    return min(0.96, base + 0.04) if p.mode == "light" else base


def _modal_radius(a: dict[str, Any]) -> int:
    return max(14, int(a["modal_rounding"]))
