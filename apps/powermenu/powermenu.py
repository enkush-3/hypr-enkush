#!/usr/bin/env python3
"""Custom GTK4 + gtk4-layer-shell Power Menu modal with live countdown.

Matches images/power_menu.jpeg. Uses verified monochrome Nerd Font glyphs only.
"""

from __future__ import annotations

import ctypes
import os
import shutil
import signal
import subprocess
import sys
from pathlib import Path

# Preload gtk4-layer-shell before gi/GTK4 initializes libwayland-client.
try:
    ctypes.CDLL("libgtk4-layer-shell.so.0", mode=ctypes.RTLD_GLOBAL)
except OSError:
    pass

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from engine.schema import load_config  # noqa: E402

import gi  # noqa: E402

gi.require_version("Gtk", "4.0")
gi.require_version("Gdk", "4.0")
from gi.repository import Gdk, GLib, Gtk  # noqa: E402

try:
    gi.require_version("GLibUnix", "2.0")
    from gi.repository import GLibUnix  # type: ignore[attr-defined]
except (ValueError, ImportError):
    GLibUnix = None  # type: ignore[assignment]

try:
    gi.require_version("Gtk4LayerShell", "1.0")
    from gi.repository import Gtk4LayerShell  # type: ignore[attr-defined]

    HAS_LAYER_SHELL = True
except (ValueError, ImportError):
    Gtk4LayerShell = None  # type: ignore[assignment]
    HAS_LAYER_SHELL = False

APP_DIR = Path(__file__).resolve().parent
CSS_PATH = APP_DIR / "powermenu.css"
PID_FILE = Path(os.environ.get("XDG_RUNTIME_DIR", "/tmp")) / "hypr-powermenu.pid"

ACTIONS: list[dict[str, str]] = [
    {"id": "lock", "label": "LOCK", "key": "L", "icon": "\U000F033E", "danger": "0"},
    {"id": "logout", "label": "LOGOUT", "key": "E", "icon": "\U000F0343", "danger": "0"},
    {"id": "suspend", "label": "SUSPEND", "key": "U", "icon": "\U000F04B2", "danger": "0"},
    {"id": "hibernate", "label": "HIBERNATE", "key": "H", "icon": "\U000F02CA", "danger": "0"},
    {"id": "reboot", "label": "REBOOT", "key": "R", "icon": "\U000F0709", "danger": "0"},
    {"id": "shutdown", "label": "SHUTDOWN", "key": "S", "icon": "\U000F0425", "danger": "1"},
]


def _spawn_detached(cmd: list[str]) -> None:
    try:
        subprocess.Popen(
            cmd,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            close_fds=True,
            start_new_session=True,
        )
    except OSError as exc:
        print(f"ERROR: failed to run {' '.join(cmd)}: {exc}", file=sys.stderr)


def _run_power_action(action_id: str) -> None:
    if action_id == "lock":
        if shutil.which("hyprlock"):
            _spawn_detached(["hyprlock"])
        elif shutil.which("loginctl"):
            _spawn_detached(["loginctl", "lock-session"])
    elif action_id == "logout":
        if shutil.which("hyprctl"):
            _spawn_detached(["hyprctl", "dispatch", "exit"])
    elif action_id == "suspend":
        if shutil.which("systemctl"):
            _spawn_detached(["systemctl", "suspend"])
    elif action_id == "hibernate":
        if shutil.which("systemctl"):
            _spawn_detached(["systemctl", "hibernate"])
    elif action_id == "reboot":
        if shutil.which("systemctl"):
            _spawn_detached(["systemctl", "reboot"])
    elif action_id == "shutdown":
        if shutil.which("systemctl"):
            _spawn_detached(["systemctl", "poweroff"])


class PowerMenuApp(Gtk.Application):
    """Centered blurred 3x2 Power Menu with live configurable countdown."""

    def __init__(self) -> None:
        super().__init__(application_id="org.enkush.powermenu")
        cfg = load_config()
        pm_cfg = cfg["power_menu"]
        self.remaining = int(pm_cfg.get("cooldown_seconds", 15))
        default_id = str(pm_cfg.get("default_action", "lock")).lower()
        self.selected_idx = 0
        for idx, item in enumerate(ACTIONS):
            if item["id"] == default_id:
                self.selected_idx = idx
                break

        self.window: Gtk.ApplicationWindow | None = None
        self.buttons: list[Gtk.Button] = []
        self.badge_label: Gtk.Label | None = None
        self.footer_timer_label: Gtk.Label | None = None
        self._timer_id: int | None = None
        self._done = False

    def _write_pid(self) -> None:
        try:
            PID_FILE.write_text(f"{os.getpid()}\n", encoding="utf-8")
        except OSError:
            pass

    def _clear_pid(self) -> None:
        try:
            if PID_FILE.exists() and PID_FILE.read_text(encoding="utf-8").strip() == str(os.getpid()):
                PID_FILE.unlink()
        except OSError:
            pass

    def _load_css(self) -> None:
        if not CSS_PATH.is_file():
            return
        provider = Gtk.CssProvider()
        provider.load_from_path(str(CSS_PATH))
        display = Gdk.Display.get_default()
        if display is not None:
            Gtk.StyleContext.add_provider_for_display(
                display, provider, Gtk.STYLE_PROVIDER_PRIORITY_USER
            )

    def _cancel_and_quit(self) -> None:
        if self._done:
            return
        self._done = True
        if self._timer_id is not None:
            GLib.source_remove(self._timer_id)
            self._timer_id = None
        self._clear_pid()
        self.quit()

    def _execute_and_quit(self, action_id: str) -> None:
        if self._done:
            return
        self._done = True
        if self._timer_id is not None:
            GLib.source_remove(self._timer_id)
            self._timer_id = None
        self._clear_pid()
        self.quit()
        _run_power_action(action_id)

    def _update_selection(self, new_idx: int) -> None:
        self.selected_idx = new_idx % len(ACTIONS)
        for idx, btn in enumerate(self.buttons):
            if idx == self.selected_idx:
                btn.add_css_class("selected")
            else:
                btn.remove_css_class("selected")

    def _tick(self) -> bool:
        if self._done:
            return False
        self.remaining -= 1
        if self.remaining <= 0:
            self._execute_and_quit(ACTIONS[self.selected_idx]["id"])
            return False
        if self.badge_label is not None:
            self.badge_label.set_text(f"{self.remaining}s")
        if self.footer_timer_label is not None:
            self.footer_timer_label.set_text(f"\U000F051B Auto-run in {self.remaining}s")
        return True

    def _build_tile(self, idx: int, spec: dict[str, str]) -> Gtk.Button:
        btn = Gtk.Button()
        btn.add_css_class("pm-tile")
        if spec["danger"] == "1":
            btn.add_css_class("danger")
        if idx == self.selected_idx:
            btn.add_css_class("selected")
        btn.set_can_focus(True)

        overlay = Gtk.Overlay()
        center_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10)
        center_box.set_valign(Gtk.Align.CENTER)
        center_box.set_halign(Gtk.Align.CENTER)

        icon_lbl = Gtk.Label(label=spec["icon"])
        icon_lbl.add_css_class("pm-icon")
        text_lbl = Gtk.Label(label=spec["label"])
        text_lbl.add_css_class("pm-label")
        center_box.append(icon_lbl)
        center_box.append(text_lbl)
        overlay.set_child(center_box)

        keycap = Gtk.Label(label=spec["key"])
        keycap.add_css_class("pm-keycap")
        keycap.set_halign(Gtk.Align.END)
        keycap.set_valign(Gtk.Align.START)
        overlay.add_overlay(keycap)

        btn.set_child(overlay)

        hover = Gtk.EventControllerMotion()
        hover.connect("enter", lambda _ctrl, _x, _y, i=idx: self._update_selection(i))
        btn.add_controller(hover)
        btn.connect("clicked", lambda _b, aid=spec["id"]: self._execute_and_quit(aid))
        return btn

    def _on_key_pressed(
        self,
        _controller: Gtk.EventControllerKey,
        keyval: int,
        _keycode: int,
        state: Gdk.ModifierType,
    ) -> bool:
        super_held = bool(state & Gdk.ModifierType.SUPER_MASK)
        ctrl_held = bool(state & Gdk.ModifierType.CONTROL_MASK)
        alt_held = bool(state & Gdk.ModifierType.ALT_MASK)

        if keyval == Gdk.KEY_Escape or (super_held and keyval in (Gdk.KEY_c, Gdk.KEY_C)):
            self._cancel_and_quit()
            return True
        if keyval in (Gdk.KEY_Return, Gdk.KEY_KP_Enter):
            self._execute_and_quit(ACTIONS[self.selected_idx]["id"])
            return True
        if keyval == Gdk.KEY_Left:
            self._update_selection(self.selected_idx - 1)
            return True
        if keyval == Gdk.KEY_Right:
            self._update_selection(self.selected_idx + 1)
            return True
        if keyval == Gdk.KEY_Up:
            self._update_selection(self.selected_idx - 3)
            return True
        if keyval == Gdk.KEY_Down:
            self._update_selection(self.selected_idx + 3)
            return True
        if keyval == Gdk.KEY_Tab:
            self._update_selection(self.selected_idx + 1)
            return True

        if not (super_held or ctrl_held or alt_held):
            ch = Gdk.keyval_to_unicode(keyval)
            if ch:
                low = chr(ch).lower()
                for spec in ACTIONS:
                    if spec["key"].lower() == low:
                        self._execute_and_quit(spec["id"])
                        return True
        return False

    def do_activate(self) -> None:
        if self.window is not None:
            self.window.present()
            return

        self._write_pid()
        self._load_css()

        win = Gtk.ApplicationWindow(application=self)
        win.set_title("Power Menu")
        win.set_decorated(False)
        win.set_resizable(False)
        win.add_css_class("pm-window")

        if HAS_LAYER_SHELL and Gtk4LayerShell is not None and Gtk4LayerShell.is_supported():
            Gtk4LayerShell.init_for_window(win)
            Gtk4LayerShell.set_layer(win, Gtk4LayerShell.Layer.OVERLAY)
            Gtk4LayerShell.set_namespace(win, "hypr-powermenu")
            Gtk4LayerShell.set_keyboard_mode(win, Gtk4LayerShell.KeyboardMode.EXCLUSIVE)

        card = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=0)
        card.add_css_class("pm-card")

        header = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=0)
        header.add_css_class("pm-header-wrap")
        title = Gtk.Label(label="\U000F0425  POWER MENU")
        title.add_css_class("pm-header-title")
        title.set_halign(Gtk.Align.START)
        title.set_valign(Gtk.Align.CENTER)
        title.set_hexpand(True)
        self.badge_label = Gtk.Label(label=f"{self.remaining}s")
        self.badge_label.add_css_class("pm-countdown-badge")
        self.badge_label.set_halign(Gtk.Align.END)
        self.badge_label.set_valign(Gtk.Align.CENTER)
        close_btn = Gtk.Button(label="\U000F0156")
        close_btn.add_css_class("pm-close")
        close_btn.set_valign(Gtk.Align.CENTER)
        close_btn.set_tooltip_text("Close (Super+C / Esc)")
        close_btn.connect("clicked", lambda _b: self._cancel_and_quit())
        header.append(title)
        header.append(self.badge_label)
        header.append(close_btn)
        card.append(header)

        grid = Gtk.Grid()
        grid.add_css_class("pm-grid")
        grid.set_row_spacing(14)
        grid.set_column_spacing(14)
        grid.set_row_homogeneous(True)
        grid.set_column_homogeneous(True)
        self.buttons = []
        for idx, spec in enumerate(ACTIONS):
            btn = self._build_tile(idx, spec)
            self.buttons.append(btn)
            grid.attach(btn, idx % 3, idx // 3, 1, 1)
        card.append(grid)

        footer = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        footer.add_css_class("pm-footer")
        key_lbl = Gtk.Label(label="Super+C")
        key_lbl.add_css_class("pm-footer-key")
        close_lbl = Gtk.Label(label="Close")
        close_lbl.add_css_class("pm-footer-muted")
        close_lbl.set_hexpand(True)
        close_lbl.set_halign(Gtk.Align.START)
        self.footer_timer_label = Gtk.Label(label=f"\U000F051B Auto-run in {self.remaining}s")
        self.footer_timer_label.add_css_class("pm-footer-muted")
        footer.append(key_lbl)
        footer.append(close_lbl)
        footer.append(self.footer_timer_label)
        card.append(footer)

        win.set_child(card)
        key_ctrl = Gtk.EventControllerKey()
        key_ctrl.connect("key-pressed", self._on_key_pressed)
        win.add_controller(key_ctrl)
        win.connect("close-request", lambda _w: self._cancel_and_quit())
        sig_add = GLibUnix.signal_add if GLibUnix is not None else GLib.unix_signal_add
        sig_add(GLib.PRIORITY_DEFAULT, signal.SIGTERM, self._handle_sigterm)
        sig_add(GLib.PRIORITY_DEFAULT, signal.SIGINT, self._handle_sigterm)

        self.window = win
        win.present()
        self._timer_id = GLib.timeout_add_seconds(1, self._tick)

    def _handle_sigterm(self) -> bool:
        self._cancel_and_quit()
        return False


def main() -> int:
    return PowerMenuApp().run(None)


if __name__ == "__main__":
    raise SystemExit(main())
