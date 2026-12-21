#!/usr/bin/env python3
"""CLI companion for hyprland-enkush dynamic configuration.

Mirrors every action in the Hypr Settings GTK4 GUI (including Dark/Light mode)
and supports offline --render-only rendering to an isolated output directory.
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from engine.color_math import is_valid_hex, normalize_hex  # noqa: E402
from engine.reloader import reload_all  # noqa: E402
from engine.renderer import render_all, render_icon_overrides  # noqa: E402
from engine.schema import (  # noqa: E402
    DEFAULTS_PATH,
    POWER_ACTIONS,
    PRESETS_PATH,
    SECTIONS,
    USER_CONFIG_PATH,
    list_presets,
    load_config,
    reset_all,
    reset_section,
    resolve_palette,
    save_config,
    set_value,
    validate_config,
    validate_keybinds,
)


def _sync_and_render(
    cfg: dict[str, Any],
    output_root: Path,
    render_only: bool,
    preset_override: str | None = None,
    mode_override: str | None = None,
) -> list[Path]:
    written = render_all(
        cfg,
        output_root=output_root,
        preset_override=preset_override,
        mode_override=mode_override,
    )
    if not render_only and output_root.resolve() == REPO_ROOT.resolve():
        live_icon_dir = Path.home() / ".local/share/hyprland-enkush/applications"
        if live_icon_dir.parent.exists():
            render_icon_overrides(cfg, live_icon_dir)
    reload_all(render_only=render_only, config=cfg)
    return written


def _resolve_preset_arg(value: str) -> str:
    presets = list_presets(PRESETS_PATH)
    cleaned = value.strip().lower()
    for p in presets:
        if p["name"].lower() == cleaned or str(p["index"]) == cleaned:
            return p["name"]
    valid = ", ".join(f"{p['index']}:{p['name']}" for p in presets)
    raise ValueError(f"Unknown preset {value!r}. Valid presets: {valid}")


def _parse_kv_pair(pair: str) -> tuple[str, str]:
    if "=" not in pair:
        raise ValueError(f"Expected KEY=VALUE (got {pair!r})")
    key, val = pair.split("=", 1)
    return key.strip(), val.strip()


def _cmd_list(user_path: Path, as_json: bool) -> int:
    cfg = load_config(user_path=user_path)
    palette = resolve_palette(cfg)
    presets = list_presets(PRESETS_PATH)
    if as_json:
        print(
            json.dumps(
                {
                    "config": cfg,
                    "resolved_palette": palette.as_dict(),
                    "on_primary_contrast": palette.on_primary_ratio,
                    "primary_text_contrast": palette.primary_text_ratio,
                    "presets": presets,
                    "power_actions": list(POWER_ACTIONS),
                },
                indent=2,
            )
        )
        return 0

    print(f"=== Theme Mode: {palette.mode.upper()} (sync_gtk_apps={cfg['theme']['sync_gtk_apps']}) ===")
    print("=== Primary Presets ===")
    for p in presets:
        active = " *" if (not cfg["theme"]["custom_primary_hex"] and p["name"] == cfg["theme"]["primary_preset"]) else ""
        default_tag = " [Default]" if p["is_default"] else ""
        print(f"  {p['index']}. {p['name']:<16} {p['primary']}  {p['label']}{default_tag}{active}")
    print(
        f"\nResolved primary: {palette.primary_raw} | on_primary: {palette.on_primary} "
        f"({palette.on_primary_ratio}:1) | primary_text: {palette.primary_text} ({palette.primary_text_ratio}:1)"
    )
    print("\n=== Active Configuration (config/user.toml) ===")
    for section in SECTIONS:
        print(f"[{section}]")
        for key, val in cfg.get(section, {}).items():
            print(f"  {key} = {val}")
    return 0


def _make_common_parser(add_defaults: bool = True) -> argparse.ArgumentParser:
    d_default = argparse.SUPPRESS if not add_defaults else None
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument(
        "--config",
        type=Path,
        default=USER_CONFIG_PATH if add_defaults else argparse.SUPPRESS,
        help="Path to user.toml (defaults to config/user.toml)",
    )
    common.add_argument(
        "--output-root",
        type=Path,
        default=REPO_ROOT if add_defaults else argparse.SUPPRESS,
        help="Root directory for rendered outputs (defaults to repo root)",
    )
    common.add_argument(
        "--render-only",
        action="store_true",
        default=False if add_defaults else argparse.SUPPRESS,
        help="Render files without invoking live Hyprland reload commands",
    )
    common.add_argument(
        "--preset",
        dest="preset_override",
        default=d_default,
        help="Optional preset override used during rendering",
    )
    common.add_argument(
        "--mode",
        dest="mode_override",
        choices=("dark", "light"),
        default=d_default,
        help="Optional mode override (dark|light) used during rendering",
    )
    common.add_argument(
        "--reset",
        action="store_true",
        default=False if add_defaults else argparse.SUPPRESS,
        help="Alias for 'reset' subcommand (restores immutable defaults.toml)",
    )
    common.add_argument(
        "--json",
        action="store_true",
        default=False if add_defaults else argparse.SUPPRESS,
        help="Emit JSON output for 'list'",
    )
    return common


def build_parser() -> argparse.ArgumentParser:
    root_common = _make_common_parser(add_defaults=True)
    sub_common = _make_common_parser(add_defaults=False)

    parser = argparse.ArgumentParser(
        prog="hypr-config.py",
        description="Dynamic configuration CLI for hyprland-enkush",
        parents=[root_common],
    )
    sub = parser.add_subparsers(dest="command")

    p_set = sub.add_parser(
        "set", parents=[sub_common], help="Set one or more config values (KEY VALUE or KEY=VALUE)"
    )
    p_set.add_argument("items", nargs="+", help="Pairs as 'KEY VALUE' or 'KEY=VALUE'")

    p_preset = sub.add_parser(
        "preset", parents=[sub_common], help="Activate a primary color preset (name or 1..5)"
    )
    p_preset.add_argument("name", help="Preset name or index (1..5)")

    p_mode = sub.add_parser(
        "mode", parents=[sub_common], help="Switch appearance mode (toggle | dark | light)"
    )
    p_mode.add_argument("target", choices=("toggle", "dark", "light"), help="Target mode")

    sub.add_parser("list", parents=[sub_common], help="Display presets, mode, and active configuration")
    sub.add_parser(
        "reset", parents=[sub_common], help="Reset ALL sections to immutable config/defaults.toml"
    )

    p_reset_sec = sub.add_parser(
        "reset-section", parents=[sub_common], help="Reset one section to factory defaults"
    )
    p_reset_sec.add_argument("section", choices=SECTIONS, help="Section name to reset")

    sub.add_parser(
        "render", parents=[sub_common], help="Render all target configs from active user.toml"
    )
    sub.add_parser(
        "apply-json",
        parents=[sub_common],
        help="Validate and apply full config JSON from stdin (used by native hypr-settings)",
    )
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    user_path: Path = args.config
    output_root: Path = args.output_root
    render_only: bool = bool(args.render_only)

    if args.reset and not args.command:
        args.command = "reset"

    try:
        if args.command == "list" or args.command is None:
            return _cmd_list(user_path, as_json=bool(args.json))

        if args.command == "mode":
            cfg = load_config(user_path=user_path)
            cur = str(cfg.get("theme", {}).get("mode", "dark")).lower()
            target = ("light" if cur == "dark" else "dark") if args.target == "toggle" else args.target
            cfg = set_value(cfg, "theme.mode", target)
            saved = save_config(cfg, user_path=user_path)
            written = _sync_and_render(saved, output_root, render_only)
            print(f"Switched mode to '{target}' and rendered {len(written)} files into {output_root}")
            return 0

        if args.command == "set":
            cfg = load_config(user_path=user_path)
            tokens: list[str] = args.items
            i = 0
            while i < len(tokens):
                tok = tokens[i]
                if "=" in tok:
                    k, v = _parse_kv_pair(tok)
                    i += 1
                else:
                    if i + 1 >= len(tokens):
                        raise ValueError(f"Missing value for key {tok!r}")
                    k, v = tok, tokens[i + 1]
                    i += 2
                if k in ("primary_preset", "theme.primary_preset"):
                    v = _resolve_preset_arg(v)
                cfg = set_value(cfg, k, v)
            saved = save_config(cfg, user_path=user_path)
            written = _sync_and_render(
                saved,
                output_root,
                render_only,
                preset_override=args.preset_override,
                mode_override=args.mode_override,
            )
            print(f"Updated config and rendered {len(written)} files into {output_root}")
            return 0

        if args.command == "preset":
            preset_name = _resolve_preset_arg(args.name)
            cfg = load_config(user_path=user_path)
            cfg = set_value(cfg, "theme.primary_preset", preset_name)
            saved = save_config(cfg, user_path=user_path)
            written = _sync_and_render(
                saved,
                output_root,
                render_only,
                mode_override=args.mode_override,
            )
            print(f"Applied preset '{preset_name}' and rendered {len(written)} files into {output_root}")
            return 0

        if args.command == "reset":
            cfg = reset_all(defaults_path=DEFAULTS_PATH, presets_path=PRESETS_PATH)
            saved = save_config(cfg, user_path=user_path)
            written = _sync_and_render(
                saved,
                output_root,
                render_only,
                preset_override=args.preset_override,
                mode_override=args.mode_override,
            )
            if args.json:
                print(json.dumps({"config": saved, "rendered": len(written)}, indent=2))
            else:
                print(f"Reset ALL sections to factory defaults and rendered {len(written)} files into {output_root}")
            return 0

        if args.command == "reset-section":
            cfg = load_config(user_path=user_path)
            cfg = reset_section(cfg, args.section)
            saved = save_config(cfg, user_path=user_path)
            written = _sync_and_render(
                saved,
                output_root,
                render_only,
                preset_override=args.preset_override,
                mode_override=args.mode_override,
            )
            if args.json:
                print(json.dumps({"config": saved, "rendered": len(written)}, indent=2))
            else:
                print(f"Reset section '{args.section}' and rendered {len(written)} files into {output_root}")
            return 0

        if args.command == "apply-json":
            raw = sys.stdin.read()
            payload = json.loads(raw)
            if not isinstance(payload, dict):
                raise ValueError("Expected JSON object on stdin")
            custom = str(payload.get("theme", {}).get("custom_primary_hex", "")).strip()
            if custom:
                if not is_valid_hex(custom):
                    raise ValueError(f"Invalid hex color: {custom}")
                payload.setdefault("theme", {})["custom_primary_hex"] = normalize_hex(custom)
            kb_errs = validate_keybinds(payload.get("keybinds", {}))
            if kb_errs:
                raise ValueError(kb_errs[0])
            validated = validate_config(payload)
            saved = save_config(validated, user_path=user_path)
            written = _sync_and_render(
                saved,
                output_root,
                render_only,
                preset_override=args.preset_override,
                mode_override=args.mode_override,
            )
            if args.json:
                print(json.dumps({"config": saved, "rendered": len(written)}, indent=2))
            else:
                print(f"Applied config JSON and rendered {len(written)} files into {output_root}")
            return 0

        if args.command == "render":
            cfg = load_config(user_path=user_path)
            override = _resolve_preset_arg(args.preset_override) if args.preset_override else None
            written = _sync_and_render(
                cfg,
                output_root,
                render_only,
                preset_override=override,
                mode_override=args.mode_override,
            )
            print(f"Rendered {len(written)} files into {output_root}")
            return 0

        parser.print_help()
        return 2
    except Exception as exc:
        print(f"Error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
