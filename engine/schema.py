"""Typed schema validation, bounds clamping, deep merge, and TOML persistence."""

from __future__ import annotations

import copy
import os
import re
import tempfile
import tomllib
from pathlib import Path
from typing import Any

from .color_math import Palette, derive_palette, is_valid_hex, normalize_hex

REPO_ROOT = Path(__file__).resolve().parent.parent
CONFIG_DIR = REPO_ROOT / "config"
DEFAULTS_PATH = CONFIG_DIR / "defaults.toml"
PRESETS_PATH = CONFIG_DIR / "presets.toml"
USER_CONFIG_PATH = CONFIG_DIR / "user.toml"

SECTIONS = (
    "theme",
    "typography",
    "appearance",
    "apps",
    "keybinds",
    "power_menu",
    "widgets",
    "icons",
)

THEME_MODES = ("dark", "light")
POWER_ACTIONS = ("lock", "logout", "suspend", "hibernate", "reboot", "shutdown")

# Forbidden global SUPER shortcuts for destructive power actions or mode toggle.
FORBIDDEN_KEYBIND_KEYS = {"logout", "suspend", "hibernate", "reboot", "shutdown", "theme_mode", "dark_light", "toggle_mode"}

KEY_ALIASES: dict[str, str] = {
    "primary_preset": "theme.primary_preset",
    "custom_primary_hex": "theme.custom_primary_hex",
    "mode": "theme.mode",
    "theme_mode": "theme.mode",
    "sync_gtk_apps": "theme.sync_gtk_apps",
    "font_family": "typography.font_family",
    "fallback_font": "typography.fallback_font",
    "ui_font_size": "typography.ui_font_size",
    "bar_font_size": "typography.bar_font_size",
    "lock_clock_size": "typography.lock_clock_size",
    "gaps_in": "appearance.gaps_in",
    "gaps_out": "appearance.gaps_out",
    "rounding": "appearance.rounding",
    "border_size": "appearance.border_size",
    "modal_rounding": "appearance.modal_rounding",
    "modal_border_size": "appearance.modal_border_size",
    "modal_blur_enabled": "appearance.modal_blur_enabled",
    "modal_opacity": "appearance.modal_opacity",
    "blur_enabled": "appearance.blur_enabled",
    "blur_passes": "appearance.blur_passes",
    "blur_size": "appearance.blur_size",
    "bar_opacity": "appearance.bar_opacity",
    "shadow_enabled": "appearance.shadow_enabled",
    "animations_enabled": "appearance.animations_enabled",
    "monitor_scale": "appearance.monitor_scale",
    "xwayland_force_zero_scaling": "appearance.xwayland_force_zero_scaling",
    "cooldown_seconds": "power_menu.cooldown_seconds",
    "default_action": "power_menu.default_action",
    "weather_city": "widgets.weather_city",
    "kb_layouts": "widgets.kb_layouts",
    "kb_xkb_toggle": "widgets.kb_xkb_toggle",
    "wallpaper_dir": "widgets.wallpaper_dir",
    "icon_theme": "icons.icon_theme",
}

INT_BOUNDS: dict[str, tuple[int, int]] = {
    "typography.ui_font_size": (8, 24),
    "typography.bar_font_size": (9, 20),
    "typography.lock_clock_size": (36, 140),
    "appearance.gaps_in": (0, 40),
    "appearance.gaps_out": (0, 60),
    "appearance.rounding": (0, 32),
    "appearance.border_size": (0, 8),
    "appearance.modal_rounding": (0, 32),
    "appearance.modal_border_size": (0, 8),
    "appearance.blur_passes": (1, 4),
    "appearance.blur_size": (1, 12),
    "power_menu.cooldown_seconds": (5, 60),
}

FLOAT_BOUNDS: dict[str, tuple[float, float]] = {
    "appearance.modal_opacity": (0.4, 1.0),
    "appearance.bar_opacity": (0.4, 1.0),
    "appearance.monitor_scale": (0.5, 3.0),
}

BOOL_KEYS: set[str] = {
    "theme.sync_gtk_apps",
    "appearance.modal_blur_enabled",
    "appearance.blur_enabled",
    "appearance.shadow_enabled",
    "appearance.animations_enabled",
    "appearance.xwayland_force_zero_scaling",
}

_TOML_KEY_RE = re.compile(r"^[A-Za-z0-9_-]+$")


def _load_toml(path: Path) -> dict[str, Any]:
    with path.open("rb") as fh:
        return tomllib.load(fh)


def _format_toml_key(key: str) -> str:
    if _TOML_KEY_RE.match(key):
        return key
    escaped = key.replace("\\", "\\\\").replace('"', '\\"')
    return f'"{escaped}"'


def _format_toml_value(value: Any) -> str:
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, int):
        return str(value)
    if isinstance(value, float):
        formatted = f"{value:.6f}".rstrip("0").rstrip(".")
        return formatted if "." in formatted else f"{formatted}.0"
    if isinstance(value, str):
        escaped = (
            value.replace("\\", "\\\\")
            .replace('"', '\\"')
            .replace("\n", "\\n")
            .replace("\r", "\\r")
            .replace("\t", "\\t")
        )
        return f'"{escaped}"'
    if isinstance(value, dict):
        if not value:
            return "{}"
        items = ", ".join(
            f"{_format_toml_key(str(k))} = {_format_toml_value(v)}"
            for k, v in sorted(value.items())
        )
        return "{ " + items + " }"
    if isinstance(value, list):
        return "[" + ", ".join(_format_toml_value(item) for item in value) + "]"
    raise TypeError(f"Unsupported TOML value type: {type(value).__name__}")


def dump_toml(config: dict[str, Any], header: str | None = None) -> str:
    """Serialize validated config dictionary to deterministic TOML text."""
    lines: list[str] = []
    if header:
        for line in header.splitlines():
            lines.append(f"# {line}" if line else "#")
        lines.append("")

    ordered_sections = [s for s in SECTIONS if s in config] + [
        s for s in config if s not in SECTIONS
    ]
    for section in ordered_sections:
        data = config[section]
        if not isinstance(data, dict):
            continue
        lines.append(f"[{section}]")
        for key, value in data.items():
            if isinstance(value, dict) and key != "app_icon_overrides":
                continue
            lines.append(f"{_format_toml_key(key)} = {_format_toml_value(value)}")
        lines.append("")
    return "\n".join(lines).rstrip() + "\n"


def atomic_write_text(path: Path, content: str, mode: int = 0o644) -> None:
    """Atomically write UTF-8 text to *path* via temp file + ``os.replace``."""
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp_name = tempfile.mkstemp(prefix=f".{path.name}.", dir=str(path.parent))
    try:
        with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as fh:
            fh.write(content)
            fh.flush()
            os.fsync(fh.fileno())
        os.chmod(tmp_name, mode)
        os.replace(tmp_name, path)
    except Exception:
        try:
            os.unlink(tmp_name)
        except OSError:
            pass
        raise


def atomic_write_bytes(path: Path, data: bytes, mode: int = 0o644) -> None:
    """Atomically write binary bytes to *path* via temp file + ``os.replace``."""
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp_name = tempfile.mkstemp(prefix=f".{path.name}.", dir=str(path.parent))
    try:
        with os.fdopen(fd, "wb") as fh:
            fh.write(data)
            fh.flush()
            os.fsync(fh.fileno())
        os.chmod(tmp_name, mode)
        os.replace(tmp_name, path)
    except Exception:
        try:
            os.unlink(tmp_name)
        except OSError:
            pass
        raise


def deep_merge(base: dict[str, Any], override: dict[str, Any]) -> dict[str, Any]:
    """Recursively merge *override* onto a deep copy of *base*."""
    result = copy.deepcopy(base)
    for key, val in override.items():
        if key == "app_icon_overrides" and isinstance(val, dict):
            result[key] = copy.deepcopy(val)
        elif isinstance(val, dict) and isinstance(result.get(key), dict):
            result[key] = deep_merge(result[key], val)
        else:
            result[key] = copy.deepcopy(val)
    return result


def load_defaults(defaults_path: Path = DEFAULTS_PATH) -> dict[str, Any]:
    """Load immutable factory defaults TOML."""
    return _load_toml(defaults_path)


def load_presets(presets_path: Path = PRESETS_PATH) -> dict[str, Any]:
    """Load shared neutrals and the 5 primary presets."""
    return _load_toml(presets_path)


def list_presets(presets_path: Path = PRESETS_PATH) -> list[dict[str, Any]]:
    """Return ordered list of preset definitions."""
    data = load_presets(presets_path)
    items: list[dict[str, Any]] = []
    for name, info in data.get("presets", {}).items():
        items.append(
            {
                "name": name,
                "index": int(info.get("index", 99)),
                "label": str(info.get("label", name)),
                "primary": normalize_hex(str(info["primary"])),
                "description": str(info.get("description", "")),
                "is_default": name == data.get("default_preset"),
            }
        )
    items.sort(key=lambda item: item["index"])
    return items


def normalize_binding(binding: str) -> str:
    """Normalize a Hyprland keybind string for duplicate comparison."""
    parts = [p.strip() for p in binding.split(",", 1)]
    if len(parts) != 2:
        return binding.strip().upper()
    mods = " ".join(sorted(parts[0].upper().split()))
    key = parts[1].strip().upper()
    return f"{mods},{key}"


def validate_keybinds(keybinds: dict[str, str]) -> list[str]:
    """Return list of validation errors (forbidden keys, malformed, duplicates)."""
    errors: list[str] = []
    seen: dict[str, str] = {}
    for name, raw in keybinds.items():
        if name in FORBIDDEN_KEYBIND_KEYS:
            errors.append(
                f"Keybind '{name}' is forbidden as a global SUPER shortcut."
            )
            continue
        if not isinstance(raw, str) or "," not in raw:
            errors.append(f"Keybind '{name}' must use 'MODS, KEY' format (got {raw!r}).")
            continue
        key_part = raw.split(",", 1)[1].strip()
        if not key_part:
            errors.append(f"Keybind '{name}' is missing a key name (got {raw!r}).")
            continue
        norm = normalize_binding(raw)
        if norm in seen:
            errors.append(
                f"Duplicate keybind '{raw}' shared by '{seen[norm]}' and '{name}'."
            )
        else:
            seen[norm] = name
    return errors


def _coerce_value(full_key: str, value: Any, default_value: Any) -> Any:
    if full_key in BOOL_KEYS:
        if isinstance(value, bool):
            return value
        if isinstance(value, str):
            low = value.strip().lower()
            if low in ("true", "1", "yes", "on"):
                return True
            if low in ("false", "0", "no", "off"):
                return False
        raise ValueError(f"Expected boolean for {full_key}, got {value!r}")

    if full_key in INT_BOUNDS:
        low, high = INT_BOUNDS[full_key]
        if isinstance(value, bool):
            raise ValueError(f"Expected integer for {full_key}, got bool {value!r}")
        parsed = int(value)
        return max(low, min(high, parsed))

    if full_key in FLOAT_BOUNDS:
        low, high = FLOAT_BOUNDS[full_key]
        if isinstance(value, bool):
            raise ValueError(f"Expected float for {full_key}, got bool {value!r}")
        parsed = float(value)
        return round(max(low, min(high, parsed)), 5)

    if isinstance(default_value, dict):
        if not isinstance(value, dict):
            raise ValueError(f"Expected table/dict for {full_key}, got {value!r}")
        return {str(k).strip(): str(v).strip() for k, v in value.items() if str(k).strip()}

    return str(value)


def validate_config(
    raw_config: dict[str, Any],
    defaults: dict[str, Any] | None = None,
    presets: dict[str, Any] | None = None,
    strict_keybinds: bool = True,
) -> dict[str, Any]:
    """Deep-merge *raw_config* onto factory defaults, clamp bounds, and validate."""
    defs = defaults if defaults is not None else load_defaults()
    pres = presets if presets is not None else load_presets()
    merged = deep_merge(defs, raw_config)

    validated: dict[str, Any] = {}
    for section in SECTIONS:
        sec_def = defs.get(section, {})
        sec_raw = merged.get(section, {})
        if not isinstance(sec_raw, dict):
            sec_raw = copy.deepcopy(sec_def)
        sec_out: dict[str, Any] = {}
        for key, default_val in sec_def.items():
            full_key = f"{section}.{key}"
            val = sec_raw.get(key, default_val)
            sec_out[key] = _coerce_value(full_key, val, default_val)
        if section == "icons":
            overrides = sec_raw.get("app_icon_overrides", {})
            sec_out["app_icon_overrides"] = (
                {
                    str(k).strip(): str(v).strip()
                    for k, v in overrides.items()
                    if str(k).strip() and str(v).strip()
                }
                if isinstance(overrides, dict)
                else {}
            )
        validated[section] = sec_out

    # Validate theme mode ("dark" | "light").
    mode_val = str(validated["theme"].get("mode", "dark")).strip().lower()
    if mode_val not in THEME_MODES:
        validated["theme"]["mode"] = "dark"
    else:
        validated["theme"]["mode"] = mode_val

    # Validate primary preset name and custom hex.
    preset_names = set(pres.get("presets", {}).keys())
    if validated["theme"]["primary_preset"] not in preset_names:
        validated["theme"]["primary_preset"] = str(pres.get("default_preset", "electric_violet"))

    custom_hex = validated["theme"]["custom_primary_hex"].strip()
    if custom_hex:
        if is_valid_hex(custom_hex):
            validated["theme"]["custom_primary_hex"] = normalize_hex(custom_hex)
        else:
            raise ValueError(f"Invalid theme.custom_primary_hex: {custom_hex!r}")
    else:
        validated["theme"]["custom_primary_hex"] = ""

    # Validate power_menu default_action.
    action = validated["power_menu"]["default_action"].strip().lower()
    validated["power_menu"]["default_action"] = action if action in POWER_ACTIONS else "lock"

    # Guard against accidental double-toggle in kb_xkb_toggle.
    kb_opt = validated["widgets"]["kb_xkb_toggle"]
    if "win_space" in kb_opt:
        kb_opt = ",".join(
            part.strip()
            for part in kb_opt.split(",")
            if part.strip() and "win_space" not in part.strip()
        )
        validated["widgets"]["kb_xkb_toggle"] = kb_opt or "grp:alt_shift_toggle"

    if strict_keybinds:
        kb_errors = validate_keybinds(validated["keybinds"])
        if kb_errors:
            raise ValueError("; ".join(kb_errors))

    return validated


def resolve_palette(
    config: dict[str, Any],
    presets: dict[str, Any] | None = None,
    preset_override: str | None = None,
    mode_override: str | None = None,
) -> Palette:
    """Resolve the active :class:`Palette` from config (with optional overrides)."""
    pres = presets if presets is not None else load_presets()
    neutrals = pres["neutrals"]
    preset_map = pres["presets"]

    active_mode = str(mode_override or config.get("theme", {}).get("mode", "dark")).strip().lower()
    if active_mode not in THEME_MODES:
        active_mode = "dark"

    if preset_override is not None:
        if preset_override in preset_map:
            info = preset_map[preset_override]
            return derive_palette(
                str(info["primary"]),
                neutrals,
                preset_name=preset_override,
                preset_label=str(info.get("label", preset_override)),
                mode=active_mode,
            )
        if is_valid_hex(preset_override):
            return derive_palette(
                preset_override,
                neutrals,
                preset_name="custom",
                preset_label="Custom",
                mode=active_mode,
            )
        raise ValueError(f"Unknown preset or hex color: {preset_override!r}")

    custom_hex = str(config.get("theme", {}).get("custom_primary_hex", "")).strip()
    if custom_hex:
        return derive_palette(
            custom_hex,
            neutrals,
            preset_name="custom",
            preset_label="Custom",
            mode=active_mode,
        )

    name = str(config.get("theme", {}).get("primary_preset", "electric_violet"))
    if name not in preset_map:
        name = str(pres.get("default_preset", "electric_violet"))
    info = preset_map[name]
    return derive_palette(
        str(info["primary"]),
        neutrals,
        preset_name=name,
        preset_label=str(info.get("label", name)),
        mode=active_mode,
    )


def load_config(
    user_path: Path = USER_CONFIG_PATH,
    defaults_path: Path = DEFAULTS_PATH,
    presets_path: Path = PRESETS_PATH,
) -> dict[str, Any]:
    """Load and validate merged user config over factory defaults."""
    defs = load_defaults(defaults_path)
    pres = load_presets(presets_path)
    raw = _load_toml(user_path) if user_path.exists() else {}
    return validate_config(raw, defs, pres)


def save_config(
    config: dict[str, Any],
    user_path: Path = USER_CONFIG_PATH,
    defaults_path: Path = DEFAULTS_PATH,
    presets_path: Path = PRESETS_PATH,
) -> dict[str, Any]:
    """Validate and atomically write *config* to *user_path*."""
    defs = load_defaults(defaults_path)
    pres = load_presets(presets_path)
    validated = validate_config(config, defs, pres)
    header = (
        "Active user configuration for hyprland-enkush.\n"
        "Edit via Hypr Settings GUI or scripts/hypr-config.py.\n"
        "Factory defaults live in immutable config/defaults.toml."
    )
    atomic_write_text(user_path, dump_toml(validated, header=header))
    return validated


def resolve_key_path(key: str) -> tuple[str, str]:
    """Resolve dotted ``section.key`` or short alias to ``(section, key)``."""
    cleaned = key.strip()
    if cleaned in KEY_ALIASES:
        cleaned = KEY_ALIASES[cleaned]
    if "." not in cleaned:
        raise ValueError(f"Unknown configuration key: {key!r} (expected section.key)")
    section, field = cleaned.split(".", 1)
    if section not in SECTIONS:
        raise ValueError(f"Unknown configuration section: {section!r}")
    return section, field


def set_value(
    config: dict[str, Any],
    key: str,
    value: Any,
    defaults_path: Path = DEFAULTS_PATH,
    presets_path: Path = PRESETS_PATH,
) -> dict[str, Any]:
    """Return a new validated config with *key* updated to *value*."""
    defs = load_defaults(defaults_path)
    pres = load_presets(presets_path)
    section, field = resolve_key_path(key)
    if section == "icons" and field.startswith("app_icon_overrides."):
        desktop_id = field.split(".", 1)[1].strip()
        if not desktop_id:
            raise ValueError("app_icon_overrides key cannot be empty")
        updated = copy.deepcopy(config)
        overrides = dict(updated.get("icons", {}).get("app_icon_overrides", {}))
        val_str = str(value).strip()
        if val_str:
            overrides[desktop_id] = val_str
        else:
            overrides.pop(desktop_id, None)
        updated.setdefault("icons", {})["app_icon_overrides"] = overrides
        return validate_config(updated, defs, pres)

    if field not in defs.get(section, {}):
        raise ValueError(f"Unknown key '{field}' in section '[{section}]'")

    updated = copy.deepcopy(config)
    updated.setdefault(section, {})[field] = value
    if section == "theme" and field == "primary_preset":
        updated["theme"]["custom_primary_hex"] = ""
    return validate_config(updated, defs, pres)


def reset_section(
    config: dict[str, Any],
    section: str,
    defaults_path: Path = DEFAULTS_PATH,
    presets_path: Path = PRESETS_PATH,
) -> dict[str, Any]:
    """Reset one configuration *section* back to factory defaults."""
    if section not in SECTIONS:
        raise ValueError(f"Unknown section: {section!r}. Valid: {', '.join(SECTIONS)}")
    defs = load_defaults(defaults_path)
    pres = load_presets(presets_path)
    updated = copy.deepcopy(config)
    updated[section] = copy.deepcopy(defs[section])
    return validate_config(updated, defs, pres)


def reset_all(
    defaults_path: Path = DEFAULTS_PATH,
    presets_path: Path = PRESETS_PATH,
) -> dict[str, Any]:
    """Return a clean deep copy of immutable factory defaults."""
    defs = load_defaults(defaults_path)
    pres = load_presets(presets_path)
    return validate_config(copy.deepcopy(defs), defs, pres)
