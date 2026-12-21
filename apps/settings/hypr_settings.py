#!/usr/bin/env python3
"""Custom GTK4 Hypr Settings GUI matching images/hypr-settings.png.

Supports Dark/Light mode toggle, optional GTK/Browser color-scheme sync,
5 primary color presets, live preview, collision-checked keybindings, and
Reset to Default / Reset Section.
"""

from __future__ import annotations

import copy
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from engine.color_math import is_valid_hex, normalize_hex  # noqa: E402
from engine.reloader import reload_all  # noqa: E402
from engine.renderer import render_all, render_icon_overrides  # noqa: E402
from engine.schema import (  # noqa: E402
    POWER_ACTIONS,
    list_presets,
    load_config,
    reset_all,
    reset_section,
    save_config,
    validate_config,
    validate_keybinds,
)

import gi  # noqa: E402

gi.require_version("Gtk", "4.0")
from gi.repository import Gdk, GLib, Gtk, Pango  # noqa: E402

APP_DIR = Path(__file__).resolve().parent
CSS_PATH = APP_DIR / "settings.css"

NAV_TABS: list[tuple[str, str, str, str]] = [
    ("colors", "\U000F03D8", "Colors & Theme", "theme"),
    ("typography", "Aa", "Typography", "typography"),
    ("blur", "\U000F058C", "Blur & Effects", "appearance"),
    ("keybinds", "\U000F030C", "Keybindings", "keybinds"),
    ("icons", "\U000F003B", "App Icons", "icons"),
    ("modules", "\U000F0493", "Modules", "power_menu"),
]


def _list_installed_fonts() -> list[str]:
    defaults = [
        "JetBrainsMono Nerd Font",
        "Noto Sans",
        "Inter",
        "DejaVu Sans",
        "monospace",
    ]
    if not shutil.which("fc-list"):
        return defaults
    try:
        out = subprocess.check_output(
            ["fc-list", ":", "family"], text=True, stderr=subprocess.DEVNULL, timeout=4
        )
    except (OSError, subprocess.SubprocessError):
        return defaults
    families = set(defaults)
    for line in out.splitlines():
        for part in line.split(","):
            name = part.strip()
            if name:
                families.add(name)
    return sorted(families)


class HyprSettingsApp(Gtk.Application):
    """GTK4 Hypr Settings modal mirroring scripts/hypr-config.py."""

    def __init__(self) -> None:
        GLib.set_prgname("hyprland-settings")
        super().__init__(application_id="org.enkush.hyprsettings")
        self.cfg: dict[str, Any] = load_config()
        self.presets = list_presets()
        self.window: Gtk.ApplicationWindow | None = None
        self.css_provider: Gtk.CssProvider | None = None
        self.stack: Gtk.Stack | None = None
        self.nav_buttons: dict[str, Gtk.Button] = {}
        self.active_tab = "colors"
        self.status_label: Gtk.Label | None = None

        self._swatch_buttons: dict[str, Gtk.Button] = {}
        self._mode_buttons: dict[str, Gtk.Button] = {}
        self._custom_hex_entry: Gtk.Entry | None = None
        self._kb_entries: dict[str, Gtk.Entry] = {}
        self._override_box: Gtk.Box | None = None

    def _reload_css(self) -> None:
        if not CSS_PATH.is_file():
            return
        if self.css_provider is None:
            self.css_provider = Gtk.CssProvider()
            display = Gdk.Display.get_default()
            if display is not None:
                Gtk.StyleContext.add_provider_for_display(
                    display, self.css_provider, Gtk.STYLE_PROVIDER_PRIORITY_USER
                )
        self.css_provider.load_from_path(str(CSS_PATH))

    def _set_status(self, message: str, error: bool = False) -> None:
        if self.status_label is None:
            return
        self.status_label.set_text(message)
        self.status_label.remove_css_class("hs-status-ok")
        self.status_label.remove_css_class("hs-status-err")
        self.status_label.add_css_class("hs-status-err" if error else "hs-status-ok")

    def _switch_tab(self, tab_id: str) -> None:
        self.active_tab = tab_id
        if self.stack is not None:
            self.stack.set_visible_child_name(tab_id)
        for tid, btn in self.nav_buttons.items():
            if tid == tab_id:
                btn.add_css_class("active")
            else:
                btn.remove_css_class("active")

    def _card(self, title: str, subtitle: str | None = None) -> Gtk.Box:
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10)
        box.add_css_class("hs-card")
        t_lbl = Gtk.Label(label=title)
        t_lbl.add_css_class("hs-card-title")
        t_lbl.set_halign(Gtk.Align.START)
        box.append(t_lbl)
        if subtitle:
            s_lbl = Gtk.Label(label=subtitle)
            s_lbl.add_css_class("hs-muted")
            s_lbl.set_halign(Gtk.Align.START)
            box.append(s_lbl)
        return box

    def _labeled_row(self, label_text: str, widget: Gtk.Widget) -> Gtk.Box:
        row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=12)
        lbl = Gtk.Label(label=label_text)
        lbl.set_hexpand(True)
        lbl.set_halign(Gtk.Align.START)
        row.append(lbl)
        row.append(widget)
        return row

    def _sync_swatches(self) -> None:
        active = self.cfg["theme"]["primary_preset"]
        has_custom = bool(self.cfg["theme"]["custom_primary_hex"].strip())
        for name, btn in self._swatch_buttons.items():
            if not has_custom and name == active:
                btn.add_css_class("selected")
                btn.set_label("\uF00C")
            else:
                btn.remove_css_class("selected")
                btn.set_label("")

    def _sync_mode_buttons(self) -> None:
        cur = str(self.cfg["theme"].get("mode", "dark")).lower()
        for m, btn in self._mode_buttons.items():
            if m == cur:
                btn.add_css_class("active")
            else:
                btn.remove_css_class("active")

    def _build_colors_page(self) -> Gtk.Widget:
        page = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)

        mode_card = self._card("Appearance Mode", "Toggle Dark or Light mode (also on Waybar next to the color icon)")
        mode_box = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=10)
        self._mode_buttons = {}
        for m_id, m_glyph, m_label in (
            ("dark", "\U000F0594", "Dark"),
            ("light", "\U000F0599", "Light"),
        ):
            mbtn = Gtk.Button(label=f"{m_glyph}  {m_label}")
            mbtn.add_css_class("hs-mode-btn")

            def _pick_mode(_b: Gtk.Button, val: str = m_id) -> None:
                self.cfg["theme"]["mode"] = val
                self._sync_mode_buttons()
                self._set_status(f"Selected {val} mode (click Apply)")

            mbtn.connect("clicked", _pick_mode)
            self._mode_buttons[m_id] = mbtn
            mode_box.append(mbtn)
        mode_card.append(self._labeled_row("Mode", mode_box))
        self._sync_mode_buttons()

        sync_sw = Gtk.Switch(active=bool(self.cfg["theme"].get("sync_gtk_apps", True)))
        sync_sw.connect(
            "notify::active",
            lambda sw, _p: self.cfg["theme"].__setitem__("sync_gtk_apps", bool(sw.get_active())),
        )
        mode_card.append(self._labeled_row("Sync GTK / Browser apps", sync_sw))
        page.append(mode_card)

        card = self._card("Primary Color", "Select system-wide accent preset")
        swatch_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=16)
        self._swatch_buttons = {}
        for item in self.presets:
            col = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
            col.set_halign(Gtk.Align.CENTER)
            badge = Gtk.Label(label="Default" if item["is_default"] else " ")
            if item["is_default"]:
                badge.add_css_class("hs-swatch-badge")
            col.append(badge)

            btn = Gtk.Button()
            btn.add_css_class("hs-swatch")
            btn.set_tooltip_text(f"{item['label']} ({item['primary']})")
            p_prov = Gtk.CssProvider()
            p_prov.load_from_data(
                f"window.hs-window button.hs-swatch {{ background-color: {item['primary']}; background-image: none; }}".encode(
                    "utf-8"
                )
            )
            btn.get_style_context().add_provider(p_prov, Gtk.STYLE_PROVIDER_PRIORITY_USER + 1)

            def _pick(_b: Gtk.Button, pname: str = item["name"]) -> None:
                self.cfg["theme"]["primary_preset"] = pname
                self.cfg["theme"]["custom_primary_hex"] = ""
                if self._custom_hex_entry is not None:
                    self._custom_hex_entry.set_text("")
                self._sync_swatches()
                self._set_status(f"Selected preset: {pname} (click Apply)")

            btn.connect("clicked", _pick)
            self._swatch_buttons[item["name"]] = btn
            col.append(btn)
            swatch_row.append(col)
        card.append(swatch_row)
        self._sync_swatches()

        custom_entry = Gtk.Entry()
        custom_entry.set_placeholder_text("#7C3AED (optional override)")
        custom_entry.set_text(self.cfg["theme"]["custom_primary_hex"])
        custom_entry.connect(
            "changed",
            lambda e: (
                self.cfg["theme"].__setitem__("custom_primary_hex", e.get_text().strip()),
                self._sync_swatches(),
            ),
        )
        self._custom_hex_entry = custom_entry
        card.append(self._labeled_row("Custom Primary Hex", custom_entry))
        page.append(card)

        op_card = self._card("Surface Opacity", "Controls translucent modals and top bar")
        modal_scale = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 0.4, 1.0, 0.02)
        modal_scale.set_hexpand(True)
        modal_scale.set_draw_value(True)
        modal_scale.set_value(float(self.cfg["appearance"]["modal_opacity"]))
        modal_scale.connect(
            "value-changed",
            lambda s: self.cfg["appearance"].__setitem__("modal_opacity", round(s.get_value(), 2)),
        )
        op_card.append(self._labeled_row("Modal Opacity", modal_scale))

        bar_scale = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 0.4, 1.0, 0.02)
        bar_scale.set_hexpand(True)
        bar_scale.set_draw_value(True)
        bar_scale.set_value(float(self.cfg["appearance"]["bar_opacity"]))
        bar_scale.connect(
            "value-changed",
            lambda s: self.cfg["appearance"].__setitem__("bar_opacity", round(s.get_value(), 2)),
        )
        op_card.append(self._labeled_row("Waybar Opacity", bar_scale))
        page.append(op_card)
        return page

    def _build_typography_page(self) -> Gtk.Widget:
        page = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        card = self._card("Typography", "Font family and sizing across bar, UI, and lock screen")

        fonts = _list_installed_fonts()
        cur_font = self.cfg["typography"]["font_family"]
        if cur_font not in fonts:
            fonts.insert(0, cur_font)

        model = Gtk.StringList.new(fonts)
        dropdown = Gtk.DropDown(model=model)
        dropdown.set_selected(fonts.index(cur_font))

        preview = Gtk.Label(label="The quick brown fox jumps over the lazy dog.")
        preview.add_css_class("hs-preview-box")
        preview.set_halign(Gtk.Align.FILL)
        preview.set_xalign(0.0)

        def _update_preview() -> None:
            fam = self.cfg["typography"]["font_family"]
            sz = int(self.cfg["typography"]["ui_font_size"])
            desc = Pango.FontDescription.from_string(f"{fam} {sz}")
            attr_list = Pango.AttrList()
            attr_list.insert(Pango.attr_font_desc_new(desc))
            preview.set_attributes(attr_list)

        dropdown.connect(
            "notify::selected",
            lambda dd, _p: (
                self.cfg["typography"].__setitem__("font_family", fonts[dd.get_selected()]),
                _update_preview(),
            ),
        )
        card.append(self._labeled_row("Font Family", dropdown))

        fb_entry = Gtk.Entry()
        fb_entry.set_text(self.cfg["typography"]["fallback_font"])
        fb_entry.connect("changed", lambda e: self.cfg["typography"].__setitem__("fallback_font", e.get_text()))
        card.append(self._labeled_row("Fallback Font (Cyrillic/MN)", fb_entry))

        for key, label, lo, hi in (
            ("ui_font_size", "UI Font Size", 8, 24),
            ("bar_font_size", "Waybar Font Size", 9, 20),
            ("lock_clock_size", "Lock Clock Size", 36, 140),
        ):
            spin = Gtk.SpinButton.new_with_range(lo, hi, 1)
            spin.set_value(int(self.cfg["typography"][key]))
            spin.connect(
                "value-changed",
                lambda sp, k=key: (
                    self.cfg["typography"].__setitem__(k, int(sp.get_value())),
                    _update_preview(),
                ),
            )
            card.append(self._labeled_row(label, spin))

        card.append(preview)
        _update_preview()
        page.append(card)
        return page

    def _build_blur_page(self) -> Gtk.Widget:
        page = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        a = self.cfg["appearance"]

        blur_card = self._card("Blur & Effects", "Tuned lightweight for hybrid Intel/NVIDIA MX450")
        blur_sw = Gtk.Switch(active=bool(a["blur_enabled"]))
        blur_sw.connect("notify::active", lambda sw, _p: a.__setitem__("blur_enabled", bool(sw.get_active())))
        blur_card.append(self._labeled_row("Blur Enabled", blur_sw))

        passes_sc = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 1, 4, 1)
        passes_sc.set_digits(0)
        passes_sc.set_hexpand(True)
        passes_sc.set_draw_value(True)
        passes_sc.set_value(int(a["blur_passes"]))
        passes_sc.connect("value-changed", lambda s: a.__setitem__("blur_passes", int(s.get_value())))
        blur_card.append(self._labeled_row("Passes (1-4)", passes_sc))

        size_sc = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 1, 12, 1)
        size_sc.set_digits(0)
        size_sc.set_hexpand(True)
        size_sc.set_draw_value(True)
        size_sc.set_value(int(a["blur_size"]))
        size_sc.connect("value-changed", lambda s: a.__setitem__("blur_size", int(s.get_value())))
        blur_card.append(self._labeled_row("Size (1-12)", size_sc))

        shadow_sw = Gtk.Switch(active=bool(a["shadow_enabled"]))
        shadow_sw.connect("notify::active", lambda sw, _p: a.__setitem__("shadow_enabled", bool(sw.get_active())))
        blur_card.append(self._labeled_row("Shadows Enabled", shadow_sw))

        anim_sw = Gtk.Switch(active=bool(a["animations_enabled"]))
        anim_sw.connect("notify::active", lambda sw, _p: a.__setitem__("animations_enabled", bool(sw.get_active())))
        blur_card.append(self._labeled_row("Animations Enabled", anim_sw))
        page.append(blur_card)

        geom_card = self._card("Tiled Window & Modal Geometry", "Tiled defaults stay sharp (0/0/0/1); modals stay rounded")
        for key, label, lo, hi in (
            ("gaps_in", "Tiled Gaps In", 0, 40),
            ("gaps_out", "Tiled Gaps Out", 0, 60),
            ("rounding", "Tiled Rounding", 0, 32),
            ("border_size", "Tiled Border Size", 0, 8),
            ("modal_rounding", "Modal Rounding", 0, 32),
            ("modal_border_size", "Modal Border Size", 0, 8),
        ):
            spin = Gtk.SpinButton.new_with_range(lo, hi, 1)
            spin.set_value(int(a[key]))
            spin.connect("value-changed", lambda sp, k=key: a.__setitem__(k, int(sp.get_value())))
            geom_card.append(self._labeled_row(label, spin))

        mb_sw = Gtk.Switch(active=bool(a["modal_blur_enabled"]))
        mb_sw.connect("notify::active", lambda sw, _p: a.__setitem__("modal_blur_enabled", bool(sw.get_active())))
        geom_card.append(self._labeled_row("Modal Blur Enabled", mb_sw))
        page.append(geom_card)
        return page

    def _build_keybinds_page(self) -> Gtk.Widget:
        page = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        card = self._card(
            "Shortcuts",
            "Format: MODS, KEY (validated for zero collisions). Dark/Light mode is Waybar-icon-only.",
        )
        self._kb_entries = {}
        for key, val in self.cfg["keybinds"].items():
            entry = Gtk.Entry()
            entry.set_text(str(val))
            entry.set_width_chars(22)
            entry.connect("changed", lambda e, k=key: self.cfg["keybinds"].__setitem__(k, e.get_text().strip()))
            self._kb_entries[key] = entry
            nice = key.replace("_", " ").title()
            card.append(self._labeled_row(nice, entry))
        page.append(card)
        return page

    def _refresh_override_rows(self) -> None:
        if self._override_box is None:
            return
        child = self._override_box.get_first_child()
        while child is not None:
            nxt = child.get_next_sibling()
            self._override_box.remove(child)
            child = nxt
        overrides: dict[str, str] = self.cfg["icons"].get("app_icon_overrides", {})
        if not overrides:
            lbl = Gtk.Label(label="No custom overrides configured (auto-pairs Papirus-Dark / Papirus-Light).")
            lbl.add_css_class("hs-muted")
            lbl.set_halign(Gtk.Align.START)
            self._override_box.append(lbl)
            return
        for app_id, icon_val in sorted(overrides.items()):
            row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
            lbl = Gtk.Label(label=f"{app_id}  ->  {icon_val}")
            lbl.set_hexpand(True)
            lbl.set_halign(Gtk.Align.START)
            rm_btn = Gtk.Button(label="Remove")
            rm_btn.add_css_class("hs-btn-secondary")
            rm_btn.connect(
                "clicked",
                lambda _b, aid=app_id: (
                    self.cfg["icons"]["app_icon_overrides"].pop(aid, None),
                    self._refresh_override_rows(),
                ),
            )
            row.append(lbl)
            row.append(rm_btn)
            self._override_box.append(row)

    def _build_icons_page(self) -> Gtk.Widget:
        page = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        card = self._card(
            "App Icons (Hyprland-only)",
            "Scoped to $XDG_DATA_HOME/hyprland-enkush/applications — auto-pairs Papirus-Dark / Papirus-Light.",
        )
        theme_entry = Gtk.Entry()
        theme_entry.set_text(self.cfg["icons"]["icon_theme"])
        theme_entry.connect("changed", lambda e: self.cfg["icons"].__setitem__("icon_theme", e.get_text().strip()))
        card.append(self._labeled_row("Icon Theme", theme_entry))
        page.append(card)

        ov_card = self._card("Per-App Icon Overrides", "Map .desktop ID or WM class to an icon name or absolute path")
        add_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        key_e = Gtk.Entry()
        key_e.set_placeholder_text("app.zen_browser.zen.desktop")
        key_e.set_hexpand(True)
        val_e = Gtk.Entry()
        val_e.set_placeholder_text("zen-browser or /path/icon.svg")
        val_e.set_hexpand(True)
        add_btn = Gtk.Button(label="Add")
        add_btn.add_css_class("hs-btn-secondary")

        def _add_ov(_b: Gtk.Button) -> None:
            k = key_e.get_text().strip()
            v = val_e.get_text().strip()
            if k and v:
                self.cfg["icons"]["app_icon_overrides"][k] = v
                key_e.set_text("")
                val_e.set_text("")
                self._refresh_override_rows()

        add_btn.connect("clicked", _add_ov)
        add_row.append(key_e)
        add_row.append(val_e)
        add_row.append(add_btn)
        ov_card.append(add_row)

        self._override_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        ov_card.append(self._override_box)
        self._refresh_override_rows()
        page.append(ov_card)
        return page

    def _build_modules_page(self) -> Gtk.Widget:
        page = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)

        pm_card = self._card("Power Menu", "Countdown and default highlighted action")
        cd_spin = Gtk.SpinButton.new_with_range(5, 60, 1)
        cd_spin.set_value(int(self.cfg["power_menu"]["cooldown_seconds"]))
        cd_spin.connect(
            "value-changed",
            lambda sp: self.cfg["power_menu"].__setitem__("cooldown_seconds", int(sp.get_value())),
        )
        pm_card.append(self._labeled_row("Cooldown Seconds (5-60)", cd_spin))

        act_list = Gtk.StringList.new(list(POWER_ACTIONS))
        act_dd = Gtk.DropDown(model=act_list)
        cur_act = self.cfg["power_menu"]["default_action"]
        act_dd.set_selected(list(POWER_ACTIONS).index(cur_act) if cur_act in POWER_ACTIONS else 0)
        act_dd.connect(
            "notify::selected",
            lambda dd, _p: self.cfg["power_menu"].__setitem__(
                "default_action", POWER_ACTIONS[dd.get_selected()]
            ),
        )
        pm_card.append(self._labeled_row("Default Action", act_dd))
        page.append(pm_card)

        w_card = self._card("Widgets & Display", "Weather city, keyboard layouts, wallpapers, and monitor scale")
        for key, label in (
            ("weather_city", "Weather City"),
            ("kb_layouts", "Keyboard Layouts"),
            ("kb_xkb_toggle", "XKB Toggle Option"),
            ("wallpaper_dir", "Wallpaper Directory"),
        ):
            ent = Gtk.Entry()
            ent.set_text(str(self.cfg["widgets"][key]))
            ent.set_width_chars(24)
            ent.connect("changed", lambda e, k=key: self.cfg["widgets"].__setitem__(k, e.get_text().strip()))
            w_card.append(self._labeled_row(label, ent))

        scale_spin = Gtk.SpinButton.new_with_range(0.5, 3.0, 0.05)
        scale_spin.set_digits(5)
        scale_spin.set_value(float(self.cfg["appearance"]["monitor_scale"]))
        scale_spin.connect(
            "value-changed",
            lambda sp: self.cfg["appearance"].__setitem__("monitor_scale", round(sp.get_value(), 5)),
        )
        w_card.append(self._labeled_row("Monitor Scale", scale_spin))

        xwl_sw = Gtk.Switch(active=bool(self.cfg["appearance"]["xwayland_force_zero_scaling"]))
        xwl_sw.connect(
            "notify::active",
            lambda sw, _p: self.cfg["appearance"].__setitem__(
                "xwayland_force_zero_scaling", bool(sw.get_active())
            ),
        )
        w_card.append(self._labeled_row("XWayland Force Zero Scaling", xwl_sw))
        page.append(w_card)

        apps_card = self._card("Default Applications", "Commands launched by shortcuts and Waybar")
        for key, val in self.cfg["apps"].items():
            ent = Gtk.Entry()
            ent.set_text(str(val))
            ent.set_width_chars(28)
            ent.connect("changed", lambda e, k=key: self.cfg["apps"].__setitem__(k, e.get_text().strip()))
            apps_card.append(self._labeled_row(key.replace("_", " ").title(), ent))
        page.append(apps_card)
        return page

    def _rebuild_pages(self) -> None:
        if self.stack is None:
            return
        child = self.stack.get_first_child()
        while child is not None:
            nxt = child.get_next_sibling()
            self.stack.remove(child)
            child = nxt
        builders = {
            "colors": self._build_colors_page,
            "typography": self._build_typography_page,
            "blur": self._build_blur_page,
            "keybinds": self._build_keybinds_page,
            "icons": self._build_icons_page,
            "modules": self._build_modules_page,
        }
        for tid, builder in builders.items():
            sc = Gtk.ScrolledWindow()
            sc.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
            sc.set_child(builder())
            self.stack.add_named(sc, tid)
        self._switch_tab(self.active_tab)

    def _apply_config(self, _btn: Gtk.Button | None = None) -> None:
        custom = self.cfg["theme"]["custom_primary_hex"].strip()
        if custom and not is_valid_hex(custom):
            self._set_status(f"Invalid hex color: {custom}", error=True)
            return
        if custom:
            self.cfg["theme"]["custom_primary_hex"] = normalize_hex(custom)

        kb_errs = validate_keybinds(self.cfg["keybinds"])
        if kb_errs:
            self._set_status(kb_errs[0], error=True)
            return

        try:
            validated = validate_config(copy.deepcopy(self.cfg))
            saved = save_config(validated)
            self.cfg = saved
            render_all(saved, output_root=REPO_ROOT)
            live_icon_dir = Path.home() / ".local/share/hyprland-enkush/applications"
            if live_icon_dir.parent.exists():
                render_icon_overrides(saved, live_icon_dir)
            reload_all(render_only=False, config=saved)
            self._reload_css()
            self._set_status("Applied & reloaded cleanly.")
        except Exception as exc:
            self._set_status(f"Error: {exc}", error=True)

    def _reset_current_section(self, _btn: Gtk.Button) -> None:
        section_map = {t[0]: t[3] for t in NAV_TABS}
        sec = section_map.get(self.active_tab, "theme")
        try:
            self.cfg = reset_section(self.cfg, sec)
            save_config(self.cfg)
            render_all(self.cfg, output_root=REPO_ROOT)
            if sec == "icons":
                live_icon_dir = Path.home() / ".local/share/hyprland-enkush/applications"
                if live_icon_dir.parent.exists():
                    render_icon_overrides(self.cfg, live_icon_dir)
            reload_all(render_only=False, config=self.cfg)
            self._reload_css()
            self._rebuild_pages()
            self._set_status(f"Section '{sec}' reset to default.")
        except Exception as exc:
            self._set_status(f"Reset failed: {exc}", error=True)

    def _reset_all_defaults(self, _btn: Gtk.Button) -> None:
        try:
            self.cfg = reset_all()
            save_config(self.cfg)
            render_all(self.cfg, output_root=REPO_ROOT)
            live_icon_dir = Path.home() / ".local/share/hyprland-enkush/applications"
            if live_icon_dir.parent.exists():
                render_icon_overrides(self.cfg, live_icon_dir)
            reload_all(render_only=False, config=self.cfg)
            self._reload_css()
            self._rebuild_pages()
            self._set_status("All settings reset to factory defaults.")
        except Exception as exc:
            self._set_status(f"Reset failed: {exc}", error=True)

    def _on_key(
        self,
        _ctrl: Gtk.EventControllerKey,
        keyval: int,
        _keycode: int,
        state: Gdk.ModifierType,
    ) -> bool:
        super_held = bool(state & Gdk.ModifierType.SUPER_MASK)
        if keyval == Gdk.KEY_Escape or (super_held and keyval in (Gdk.KEY_c, Gdk.KEY_C)):
            self.quit()
            return True
        return False

    def do_activate(self) -> None:
        if self.window is not None:
            self.window.present()
            return

        self._reload_css()
        win = Gtk.ApplicationWindow(application=self)
        win.set_title("Hypr Settings")
        win.set_default_size(940, 620)
        win.set_decorated(False)
        win.add_css_class("hs-window")

        root = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=0)

        handle = Gtk.WindowHandle()
        header = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=10)
        header.add_css_class("hs-header")
        title = Gtk.Label(label="\uF013  HYPR SETTINGS")
        title.add_css_class("hs-header-title")
        title.set_hexpand(True)
        title.set_halign(Gtk.Align.START)
        badge = Gtk.Label(label="Super+C")
        badge.add_css_class("hs-kbd-badge")
        close_btn = Gtk.Button(label="Close  \U000F0156")
        close_btn.add_css_class("hs-close-btn")
        close_btn.connect("clicked", lambda _b: self.quit())
        header.append(title)
        header.append(badge)
        header.append(close_btn)
        handle.set_child(header)
        root.append(handle)

        body = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=0)
        body.set_vexpand(True)

        sidebar = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
        sidebar.add_css_class("hs-sidebar")
        self.nav_buttons = {}
        for tid, icon, label, _sec in NAV_TABS:
            btn = Gtk.Button(label=f"{icon}   {label}")
            btn.add_css_class("hs-nav-btn")
            child_lbl = btn.get_child()
            if isinstance(child_lbl, Gtk.Label):
                child_lbl.set_halign(Gtk.Align.START)
            btn.connect("clicked", lambda _b, target=tid: self._switch_tab(target))
            self.nav_buttons[tid] = btn
            sidebar.append(btn)
        body.append(sidebar)

        stack = Gtk.Stack()
        stack.add_css_class("hs-content")
        stack.set_hexpand(True)
        stack.set_vexpand(True)
        self.stack = stack
        self._rebuild_pages()
        body.append(stack)
        root.append(body)

        footer = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=10)
        footer.add_css_class("hs-footer")
        reset_btn = Gtk.Button(label="Reset to Default")
        reset_btn.add_css_class("hs-btn-secondary")
        reset_btn.connect("clicked", self._reset_all_defaults)

        sec_reset_btn = Gtk.Button(label="Reset Section")
        sec_reset_btn.add_css_class("hs-btn-secondary")
        sec_reset_btn.connect("clicked", self._reset_current_section)

        self.status_label = Gtk.Label(label="Ready")
        self.status_label.add_css_class("hs-muted")
        self.status_label.set_hexpand(True)
        self.status_label.set_halign(Gtk.Align.CENTER)

        apply_btn = Gtk.Button(label="Apply")
        apply_btn.add_css_class("hs-btn-primary")
        apply_btn.connect("clicked", self._apply_config)

        footer.append(reset_btn)
        footer.append(sec_reset_btn)
        footer.append(self.status_label)
        footer.append(apply_btn)
        root.append(footer)

        win.set_child(root)
        key_ctrl = Gtk.EventControllerKey()
        key_ctrl.connect("key-pressed", self._on_key)
        win.add_controller(key_ctrl)
        self.window = win
        win.present()


def main() -> int:
    return HyprSettingsApp().run(None)


if __name__ == "__main__":
    raise SystemExit(main())
