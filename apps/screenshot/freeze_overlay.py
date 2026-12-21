#!/usr/bin/env python3
"""Fullscreen GTK4 layer-shell freeze-frame region selector for screenshots.

Displays a pre-captured grim PNG pinned to the OVERLAY layer so videos,
animations, menus, and hover states stay visually frozen while the Wayland
compositor remains fully responsive (no SIGSTOP).

Controls:
  - Drag left mouse button: select region and save cropped PNG on release
  - Enter / F: save full frozen frame
  - Super+C / Escape / Right-click: cancel immediately (no file, no clipboard)
"""

from __future__ import annotations

import argparse
import ctypes
import json
import signal
import sys
from pathlib import Path

# Preload gtk4-layer-shell before gi/GTK4 initializes libwayland-client.
try:
    ctypes.CDLL("libgtk4-layer-shell.so.0", mode=ctypes.RTLD_GLOBAL)
except OSError:
    pass

import gi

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

from PIL import Image  # noqa: E402


def _load_accent_rgb() -> tuple[float, float, float]:
    cfg_path = Path.home() / ".config/hypr/runtime-config.json"
    if not cfg_path.is_file():
        cfg_path = Path(__file__).resolve().parent.parent.parent / ".config/hypr/runtime-config.json"
    hex_color = "#7C3AED"
    try:
        data = json.loads(cfg_path.read_text(encoding="utf-8"))
        hex_color = str(data.get("theme", {}).get("palette", {}).get("primary", hex_color))
    except (OSError, json.JSONDecodeError, ValueError):
        pass
    h = hex_color.lstrip("#")
    if len(h) == 6:
        try:
            return int(h[0:2], 16) / 255.0, int(h[2:4], 16) / 255.0, int(h[4:6], 16) / 255.0
        except ValueError:
            pass
    return 0.486, 0.227, 0.929


class FreezeScreenshotApp(Gtk.Application):
    """Frozen fullscreen overlay for region selection with instant cancel."""

    def __init__(self, image_path: Path, out_path: Path) -> None:
        super().__init__(application_id="org.enkush.screenshotfreeze")
        self.image_path = image_path
        self.out_path = out_path
        self.accent_rgb = _load_accent_rgb()
        self.exit_code = 130  # canceled unless capture succeeds

        self.start_x = 0.0
        self.start_y = 0.0
        self.cur_x = 0.0
        self.cur_y = 0.0
        self._img_w = 1
        self._img_h = 1
        self.dragging = False
        self.area: Gtk.DrawingArea | None = None
        self.win: Gtk.ApplicationWindow | None = None
        self._done = False

    def _finish(self, code: int) -> None:
        if self._done:
            return
        self._done = True
        self.exit_code = code
        self.quit()

    def _crop_and_save(self, rect: tuple[float, float, float, float] | None) -> bool:
        try:
            with Image.open(self.image_path) as img:
                self.out_path.parent.mkdir(parents=True, exist_ok=True)
                if rect is None:
                    img.save(self.out_path, format="PNG")
                    return True
                rx, ry, rw, rh = rect
                if rw < 3 or rh < 3 or self.area is None:
                    return False
                ww = max(1.0, float(self.area.get_width()))
                wh = max(1.0, float(self.area.get_height()))
                sx = img.width / ww
                sy = img.height / wh
                left = max(0, min(img.width - 1, int(round(rx * sx))))
                top = max(0, min(img.height - 1, int(round(ry * sy))))
                right = max(left + 1, min(img.width, int(round((rx + rw) * sx))))
                bottom = max(top + 1, min(img.height, int(round((ry + rh) * sy))))
                img.crop((left, top, right, bottom)).save(self.out_path, format="PNG")
                return True
        except (OSError, ValueError) as exc:
            print(f"ERROR: failed to save screenshot: {exc}", file=sys.stderr)
            return False

    def _current_rect(self) -> tuple[float, float, float, float]:
        x1 = min(self.start_x, self.cur_x)
        y1 = min(self.start_y, self.cur_y)
        w = abs(self.cur_x - self.start_x)
        h = abs(self.cur_y - self.start_y)
        return x1, y1, w, h

    def _on_draw(self, _area: Gtk.DrawingArea, cr: object, width: int, height: int) -> None:
        # Cairo context duck-typed so py_compile works everywhere without stubs.
        r, g, b = self.accent_rgb
        if not self.dragging:
            cr.set_source_rgba(0.0, 0.0, 0.0, 0.22)  # type: ignore[attr-defined]
            cr.rectangle(0, 0, width, height)  # type: ignore[attr-defined]
            cr.fill()  # type: ignore[attr-defined]
            # Minimal floating hint at top center.
            msg = "Drag to select  |  Enter Full  |  Super+C / Esc Cancel"
            cr.select_font_face("JetBrainsMono Nerd Font", 0, 0)  # type: ignore[attr-defined]
            cr.set_font_size(13)  # type: ignore[attr-defined]
            ext = cr.text_extents(msg)  # type: ignore[attr-defined]
            pad_x, pad_y = 14, 8
            bx = (width - ext.width) / 2.0 - pad_x
            by = 20.0
            bw = ext.width + pad_x * 2
            bh = ext.height + pad_y * 2
            cr.set_source_rgba(0.06, 0.07, 0.12, 0.86)  # type: ignore[attr-defined]
            cr.rectangle(bx, by, bw, bh)  # type: ignore[attr-defined]
            cr.fill()  # type: ignore[attr-defined]
            cr.set_source_rgba(r, g, b, 0.95)  # type: ignore[attr-defined]
            cr.set_line_width(1.5)  # type: ignore[attr-defined]
            cr.rectangle(bx, by, bw, bh)  # type: ignore[attr-defined]
            cr.stroke()  # type: ignore[attr-defined]
            cr.set_source_rgba(0.95, 0.96, 0.98, 1.0)  # type: ignore[attr-defined]
            cr.move_to(bx + pad_x, by + pad_y + ext.height - 1)  # type: ignore[attr-defined]
            cr.show_text(msg)  # type: ignore[attr-defined]
            return

        x, y, w, h = self._current_rect()
        # Dim 4 strips around the clear un-dimmed frozen selection window.
        cr.set_source_rgba(0.0, 0.0, 0.0, 0.42)  # type: ignore[attr-defined]
        cr.rectangle(0, 0, width, y)  # type: ignore[attr-defined]
        cr.rectangle(0, y + h, width, height - (y + h))  # type: ignore[attr-defined]
        cr.rectangle(0, y, x, h)  # type: ignore[attr-defined]
        cr.rectangle(x + w, y, width - (x + w), h)  # type: ignore[attr-defined]
        cr.fill()  # type: ignore[attr-defined]

        # Crisp theme-colored border around selection.
        cr.set_source_rgba(r, g, b, 1.0)  # type: ignore[attr-defined]
        cr.set_line_width(2.0)  # type: ignore[attr-defined]
        cr.rectangle(x, y, w, h)  # type: ignore[attr-defined]
        cr.stroke()  # type: ignore[attr-defined]

        # Live pixel dimensions pill.
        if self.area is not None and w >= 10 and h >= 10:
            ww = max(1.0, float(self.area.get_width()))
            wh = max(1.0, float(self.area.get_height()))
            pw, ph = int(round(w * (self._img_w / ww))), int(round(h * (self._img_h / wh)))
            label = f"{pw} x {ph}"
            cr.select_font_face("JetBrainsMono Nerd Font", 0, 1)  # type: ignore[attr-defined]
            cr.set_font_size(12)  # type: ignore[attr-defined]
            ext = cr.text_extents(label)  # type: ignore[attr-defined]
            lx = x
            ly = y - 24 if y >= 28 else y + 6
            cr.set_source_rgba(0.06, 0.07, 0.12, 0.88)  # type: ignore[attr-defined]
            cr.rectangle(lx, ly, ext.width + 12, 20)  # type: ignore[attr-defined]
            cr.fill()  # type: ignore[attr-defined]
            cr.set_source_rgba(0.95, 0.96, 0.98, 1.0)  # type: ignore[attr-defined]
            cr.move_to(lx + 6, ly + 14)  # type: ignore[attr-defined]
            cr.show_text(label)  # type: ignore[attr-defined]

    def _on_drag_begin(self, _gesture: Gtk.GestureDrag, x: float, y: float) -> None:
        self.start_x = self.cur_x = x
        self.start_y = self.cur_y = y
        self.dragging = True
        if self.area is not None:
            self.area.queue_draw()

    def _on_drag_update(self, _gesture: Gtk.GestureDrag, dx: float, dy: float) -> None:
        self.cur_x = self.start_x + dx
        self.cur_y = self.start_y + dy
        if self.area is not None:
            self.area.queue_draw()

    def _on_drag_end(self, _gesture: Gtk.GestureDrag, dx: float, dy: float) -> None:
        self.cur_x = self.start_x + dx
        self.cur_y = self.start_y + dy
        rect = self._current_rect()
        self.dragging = False
        if rect[2] >= 5 and rect[3] >= 5 and self._crop_and_save(rect):
            self._finish(0)
        elif self.area is not None:
            self.area.queue_draw()

    def _on_key(
        self,
        _ctrl: Gtk.EventControllerKey,
        keyval: int,
        _keycode: int,
        state: Gdk.ModifierType,
    ) -> bool:
        super_held = bool(state & Gdk.ModifierType.SUPER_MASK)
        if keyval == Gdk.KEY_Escape or (super_held and keyval in (Gdk.KEY_c, Gdk.KEY_C)):
            self._finish(130)
            return True
        if keyval in (Gdk.KEY_Return, Gdk.KEY_KP_Enter, Gdk.KEY_f, Gdk.KEY_F):
            if self._crop_and_save(None):
                self._finish(0)
            else:
                self._finish(1)
            return True
        return False

    def do_activate(self) -> None:
        if self.win is not None:
            return
        try:
            with Image.open(self.image_path) as img:
                self._img_w, self._img_h = img.size
        except (OSError, ValueError) as exc:
            print(f"ERROR: failed to open frozen screenshot {self.image_path}: {exc}", file=sys.stderr)
            self._finish(1)
            return

        win = Gtk.ApplicationWindow(application=self)
        win.set_title("Screenshot Freeze")
        win.set_decorated(False)
        win.set_cursor_from_name("crosshair")

        if HAS_LAYER_SHELL and Gtk4LayerShell is not None and Gtk4LayerShell.is_supported():
            Gtk4LayerShell.init_for_window(win)
            Gtk4LayerShell.set_layer(win, Gtk4LayerShell.Layer.OVERLAY)
            Gtk4LayerShell.set_namespace(win, "hypr-screenshot-freeze")
            Gtk4LayerShell.set_exclusive_zone(win, -1)
            Gtk4LayerShell.set_anchor(win, Gtk4LayerShell.Edge.TOP, True)
            Gtk4LayerShell.set_anchor(win, Gtk4LayerShell.Edge.BOTTOM, True)
            Gtk4LayerShell.set_anchor(win, Gtk4LayerShell.Edge.LEFT, True)
            Gtk4LayerShell.set_anchor(win, Gtk4LayerShell.Edge.RIGHT, True)
            Gtk4LayerShell.set_keyboard_mode(win, Gtk4LayerShell.KeyboardMode.EXCLUSIVE)
        else:
            win.fullscreen()

        overlay = Gtk.Overlay()
        picture = Gtk.Picture.new_for_filename(str(self.image_path))
        picture.set_content_fit(Gtk.ContentFit.FILL)
        picture.set_can_shrink(True)
        overlay.set_child(picture)

        area = Gtk.DrawingArea()
        area.set_hexpand(True)
        area.set_vexpand(True)
        area.set_draw_func(self._on_draw)
        overlay.add_overlay(area)
        self.area = area

        drag = Gtk.GestureDrag.new()
        drag.set_button(1)
        drag.connect("drag-begin", self._on_drag_begin)
        drag.connect("drag-update", self._on_drag_update)
        drag.connect("drag-end", self._on_drag_end)
        area.add_controller(drag)

        rclick = Gtk.GestureClick.new()
        rclick.set_button(3)
        rclick.connect("pressed", lambda *_args: self._finish(130))
        area.add_controller(rclick)

        key_ctrl = Gtk.EventControllerKey()
        key_ctrl.connect("key-pressed", self._on_key)
        win.add_controller(key_ctrl)

        sig_add = GLibUnix.signal_add if GLibUnix is not None else GLib.unix_signal_add
        sig_add(GLib.PRIORITY_DEFAULT, signal.SIGTERM, lambda: (self._finish(130), False)[1])
        sig_add(GLib.PRIORITY_DEFAULT, signal.SIGINT, lambda: (self._finish(130), False)[1])

        win.connect("close-request", lambda _w: self._finish(130))
        win.set_child(overlay)
        self.win = win
        win.present()


def main() -> int:
    parser = argparse.ArgumentParser(description="Freeze-frame screenshot selector")
    parser.add_argument("--image", type=Path, required=True, help="Frozen PNG path")
    parser.add_argument("--out", type=Path, required=True, help="Destination PNG path")
    args = parser.parse_args()
    app = FreezeScreenshotApp(args.image, args.out)
    app.run(None)
    return app.exit_code


if __name__ == "__main__":
    raise SystemExit(main())
