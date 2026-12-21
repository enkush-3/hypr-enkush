#!/usr/bin/env python3
"""Persistent top-right GTK4 layer-shell popover anchored right below Waybar.

Behaves like SwayNC's control center: stays open until explicitly dismissed by
re-clicking the Waybar icon, pressing Super+C, pressing Escape, or clicking the
header Close button. Never auto-closes on focus transitions.

Supports:
- Wi-Fi: escaped-colon nmcli parsing, saved-profile detection, inline GTK4
  passphrase prompt for secured unsaved networks, sanitized error feedback.
- Bluetooth: bounded active scanning (scan on with cleanup), proper
  pair -> trust -> connect flow, clear pairing/agent error guidance, Manager
  launcher (blueman-manager) when available.
- Audio: debounced wpctl volume updates with mute toggle.
"""

from __future__ import annotations

import argparse
import ctypes
import os
import re
import shutil
import signal
import subprocess
import sys
import threading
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

APP_DIR = Path(__file__).resolve().parent
CSS_PATH = APP_DIR / "popover.css"
_NMCLI_SPLIT_RE = re.compile(r"(?<!\\):")


def _pid_file(mode: str) -> Path:
    return Path(os.environ.get("XDG_RUNTIME_DIR", "/tmp")) / f"hypr-popover-{mode}.pid"


def _unescape_nmcli(field: str) -> str:
    return field.replace(r"\:", ":").replace(r"\\", "\\")


def _split_nmcli_terse(line: str) -> list[str]:
    return [_unescape_nmcli(part) for part in _NMCLI_SPLIT_RE.split(line)]


def _sanitize_err(raw: str, secret: str = "", limit: int = 110) -> str:
    cleaned = raw or ""
    if secret:
        cleaned = cleaned.replace(secret, "***")
    lines = [ln.strip() for ln in cleaned.splitlines() if ln.strip()]
    msg = lines[-1] if lines else ""
    msg = re.sub(r"\s+", " ", msg)
    if len(msg) > limit:
        return msg[: limit - 3] + "..."
    return msg


def _run_cmd(
    cmd: list[str],
    timeout: float = 4.0,
    proc_tracker: tuple[threading.Lock, set[subprocess.Popen[str]]] | None = None,
) -> tuple[int, str, str]:
    """Execute *cmd* strictly as argv list (no shell=True) with bounded timeout."""
    if not cmd or not shutil.which(cmd[0]):
        return (127, "", f"Command not found: {cmd[0] if cmd else ''}")
    proc: subprocess.Popen[str] | None = None
    try:
        proc = subprocess.Popen(
            cmd,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        if proc_tracker is not None:
            lock, bucket = proc_tracker
            with lock:
                bucket.add(proc)
        out, err = proc.communicate(timeout=timeout)
        return (proc.returncode, out or "", err or "")
    except subprocess.TimeoutExpired:
        if proc is not None:
            try:
                proc.terminate()
                proc.communicate(timeout=1.0)
            except (OSError, subprocess.SubprocessError):
                try:
                    proc.kill()
                    proc.communicate(timeout=1.0)
                except (OSError, subprocess.SubprocessError):
                    pass
        return (124, "", f"Timed out after {timeout:.0f}s")
    except (OSError, subprocess.SubprocessError) as exc:
        return (1, "", str(exc))
    finally:
        if proc_tracker is not None and proc is not None:
            lock, bucket = proc_tracker
            with lock:
                bucket.discard(proc)


def _run_out(cmd: list[str], timeout: float = 4.0) -> str:
    rc, out, _ = _run_cmd(cmd, timeout=timeout)
    return out if rc == 0 else ""


class QuickPopoverApp(Gtk.Application):
    """Persistent compact top-right Wi-Fi / Bluetooth / Audio popover."""

    def __init__(self, mode: str) -> None:
        super().__init__(application_id=f"org.enkush.quickpopover.{mode}")
        self.mode = mode
        self.pid_path = _pid_file(mode)
        self.window: Gtk.ApplicationWindow | None = None
        self.body_box: Gtk.Box | None = None
        self.status_label: Gtk.Label | None = None
        self._done = False
        self._bt_scanning = False
        self._pending_wifi_ssid: str | None = None
        self._pending_vol_source: int = 0
        self._pending_vol_value: float = 0.0
        self._proc_lock = threading.Lock()
        self._active_procs: set[subprocess.Popen[str]] = set()

    def _write_pid(self) -> None:
        try:
            self.pid_path.write_text(f"{os.getpid()}\n", encoding="utf-8")
        except OSError:
            pass

    def _clear_pid(self) -> None:
        try:
            if (
                self.pid_path.exists()
                and self.pid_path.read_text(encoding="utf-8").strip() == str(os.getpid())
            ):
                self.pid_path.unlink()
        except OSError:
            pass

    def _stop_active_procs(self) -> None:
        with self._proc_lock:
            procs = list(self._active_procs)
            self._active_procs.clear()
        for proc in procs:
            try:
                proc.terminate()
            except OSError:
                continue

    def _close_clean(self) -> None:
        if self._done:
            return
        self._done = True
        if self._pending_vol_source:
            GLib.source_remove(self._pending_vol_source)
            self._pending_vol_source = 0
        self._stop_active_procs()
        self._clear_pid()
        self.quit()

    def _set_status(self, message: str, kind: str = "info") -> bool:
        if self._done or self.status_label is None:
            return False
        self.status_label.remove_css_class("error")
        self.status_label.remove_css_class("ok")
        if not message:
            self.status_label.set_visible(False)
            self.status_label.set_text("")
            return False
        if kind in ("error", "ok"):
            self.status_label.add_css_class(kind)
        self.status_label.set_text(message)
        self.status_label.set_visible(True)
        return False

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

    def _clear_body(self) -> None:
        if self.body_box is None:
            return
        child = self.body_box.get_first_child()
        while child is not None:
            nxt = child.get_next_sibling()
            self.body_box.remove(child)
            child = nxt

    def _async_refresh(self) -> bool:
        if self._done:
            return False
        if self.mode == "wifi":
            threading.Thread(target=self._fetch_wifi, daemon=True).start()
        elif self.mode == "bluetooth":
            threading.Thread(target=self._fetch_bluetooth, daemon=True).start()
        else:
            threading.Thread(target=self._fetch_audio, daemon=True).start()
        return False

    def _run_cmd_and_refresh(
        self,
        cmd: list[str],
        timeout: float = 10.0,
        busy_msg: str = "",
        ok_msg: str = "",
        secret: str = "",
    ) -> None:
        if busy_msg:
            self._set_status(busy_msg)

        def _worker() -> None:
            rc, out, err = _run_cmd(cmd, timeout=timeout, proc_tracker=(self._proc_lock, self._active_procs))
            if self._done:
                return
            if rc == 0:
                if ok_msg:
                    GLib.idle_add(self._set_status, ok_msg, "ok")
            else:
                detail = _sanitize_err(err or out, secret=secret) or f"exit {rc}"
                GLib.idle_add(self._set_status, f"Failed: {detail}", "error")
            GLib.idle_add(self._async_refresh)

        threading.Thread(target=_worker, daemon=True).start()

    # ------------------------------------------------------------------
    # Wi-Fi
    # ------------------------------------------------------------------
    def _fetch_wifi(self) -> None:
        radio = _run_out(["nmcli", "radio", "wifi"]).strip() or "unknown"
        saved_raw = _run_out(["nmcli", "-t", "-f", "NAME,TYPE", "connection", "show"])
        saved_ssids: set[str] = set()
        for line in saved_raw.splitlines():
            parts = _split_nmcli_terse(line)
            if len(parts) >= 2 and "wireless" in parts[1]:
                saved_ssids.add(parts[0])

        raw = _run_out(
            ["nmcli", "-t", "-f", "IN-USE,SSID,SIGNAL,SECURITY", "dev", "wifi", "list", "--rescan", "no"]
        )
        nets: list[tuple[bool, str, str, str, bool]] = []
        seen: set[str] = set()
        for line in raw.splitlines():
            parts = _split_nmcli_terse(line)
            if len(parts) < 4:
                continue
            ssid = parts[1].strip()
            if not ssid or ssid in seen:
                continue
            seen.add(ssid)
            sec = parts[3].strip()
            nets.append((parts[0] == "*", ssid, parts[2], sec, ssid in saved_ssids))
        nets.sort(key=lambda item: (not item[0], -int(item[2]) if item[2].isdigit() else 0))
        GLib.idle_add(self._render_wifi, radio, nets[:10])

    def _connect_wifi(self, ssid: str, sec: str, is_saved: bool) -> None:
        needs_pw = bool(sec) and sec != "--" and not is_saved
        if needs_pw:
            self._pending_wifi_ssid = ssid
            self._set_status(f"Enter passphrase for {ssid}.")
            self._async_refresh()
            return

        def _worker() -> None:
            GLib.idle_add(self._set_status, f"Connecting to {ssid}...")
            rc, out, err = _run_cmd(
                ["nmcli", "dev", "wifi", "connect", ssid],
                timeout=16.0,
                proc_tracker=(self._proc_lock, self._active_procs),
            )
            if self._done:
                return
            if rc == 0:
                self._pending_wifi_ssid = None
                GLib.idle_add(self._set_status, f"Connected to {ssid}.", "ok")
            else:
                combined = f"{err}\n{out}".lower()
                if any(tok in combined for tok in ("secrets were required", "password", "no suitable")):
                    self._pending_wifi_ssid = ssid
                    GLib.idle_add(self._set_status, f"Passphrase required for {ssid}.", "error")
                else:
                    detail = _sanitize_err(err or out) or f"exit {rc}"
                    GLib.idle_add(self._set_status, f"Wi-Fi error: {detail}", "error")
            GLib.idle_add(self._async_refresh)

        threading.Thread(target=_worker, daemon=True).start()

    def _connect_wifi_with_password(self, ssid: str, password: str) -> None:
        if not password:
            self._set_status("Passphrase cannot be empty.", "error")
            return

        def _worker() -> None:
            GLib.idle_add(self._set_status, f"Connecting to {ssid}...")
            rc, out, err = _run_cmd(
                ["nmcli", "dev", "wifi", "connect", ssid, "password", password],
                timeout=20.0,
                proc_tracker=(self._proc_lock, self._active_procs),
            )
            if self._done:
                return
            if rc == 0:
                self._pending_wifi_ssid = None
                GLib.idle_add(self._set_status, f"Connected to {ssid}.", "ok")
            else:
                detail = _sanitize_err(err or out, secret=password) or f"exit {rc}"
                GLib.idle_add(self._set_status, f"Wi-Fi error: {detail}", "error")
            GLib.idle_add(self._async_refresh)

        threading.Thread(target=_worker, daemon=True).start()

    def _render_wifi(self, radio_state: str, nets: list[tuple[bool, str, str, str, bool]]) -> bool:
        if self._done or self.body_box is None:
            return False
        self._clear_body()
        ctrl = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        ctrl.add_css_class("pop-row")
        lbl = Gtk.Label(label=f"\U000F05A9  Wi-Fi: {radio_state.title()}")
        lbl.set_hexpand(True)
        lbl.set_halign(Gtk.Align.START)
        toggle_btn = Gtk.Button(label="Disable" if radio_state == "enabled" else "Enable")
        toggle_btn.add_css_class("pop-action")
        toggle_btn.connect(
            "clicked",
            lambda _b: self._run_cmd_and_refresh(
                ["nmcli", "radio", "wifi", "off" if radio_state == "enabled" else "on"],
                busy_msg="Updating Wi-Fi radio...",
            ),
        )
        rescan_btn = Gtk.Button(label="Scan")
        rescan_btn.add_css_class("pop-action")
        rescan_btn.connect(
            "clicked",
            lambda _b: self._run_cmd_and_refresh(
                ["nmcli", "dev", "wifi", "rescan"],
                timeout=12.0,
                busy_msg="Scanning Wi-Fi networks...",
                ok_msg="Wi-Fi scan complete.",
            ),
        )
        ctrl.append(lbl)
        ctrl.append(rescan_btn)
        ctrl.append(toggle_btn)
        self.body_box.append(ctrl)

        if self._pending_wifi_ssid:
            target_ssid = self._pending_wifi_ssid
            pw_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
            pw_box.add_css_class("pop-row")
            pw_lbl = Gtk.Label(label=f"\U000F033E  Password for {target_ssid}")
            pw_lbl.set_halign(Gtk.Align.START)
            pw_entry = Gtk.PasswordEntry()
            pw_entry.set_show_peek_icon(True)
            pw_entry.add_css_class("pop-entry")
            pw_actions = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
            pw_actions.set_halign(Gtk.Align.END)
            cancel_btn = Gtk.Button(label="Cancel")
            cancel_btn.add_css_class("pop-action")

            def _cancel(_b: Gtk.Button) -> None:
                self._pending_wifi_ssid = None
                self._set_status("")
                self._async_refresh()

            join_btn = Gtk.Button(label="Connect")
            join_btn.add_css_class("pop-action")
            join_btn.connect("clicked", lambda _b, s=target_ssid, e=pw_entry: self._connect_wifi_with_password(s, e.get_text()))
            pw_entry.connect("activate", lambda e, s=target_ssid: self._connect_wifi_with_password(s, e.get_text()))
            cancel_btn.connect("clicked", _cancel)
            pw_actions.append(cancel_btn)
            pw_actions.append(join_btn)
            pw_box.append(pw_lbl)
            pw_box.append(pw_entry)
            pw_box.append(pw_actions)
            self.body_box.append(pw_box)
            pw_entry.grab_focus()

        if not nets:
            empty = Gtk.Label(label="No networks listed (click Scan).")
            empty.add_css_class("pop-row")
            self.body_box.append(empty)
            return False

        list_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        list_box.set_margin_top(4)
        list_box.set_margin_bottom(8)
        for in_use, ssid, sig, sec, is_saved in nets:
            row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
            row.add_css_class("pop-row")
            glyph = "\U000F012C" if in_use else ("\U000F033E" if (sec and sec != "--") else "\U000F05A9")
            info = Gtk.Label(label=f"{glyph}  {ssid}  ({sig}%)")
            info.set_tooltip_text(f"{sec or 'Open'}{' (saved)' if is_saved else ''}")
            info.set_hexpand(True)
            info.set_halign(Gtk.Align.START)
            info.set_ellipsize(3)  # Pango.EllipsizeMode.END
            action = Gtk.Button(label="Connected" if in_use else "Connect")
            action.add_css_class("pop-action")
            action.set_sensitive(not in_use)
            action.connect(
                "clicked",
                lambda _b, s=ssid, sc=sec, sv=is_saved: self._connect_wifi(s, sc, sv),
            )
            row.append(info)
            row.append(action)
            list_box.append(row)

        scroller = Gtk.ScrolledWindow()
        scroller.add_css_class("pop-scroll")
        scroller.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
        scroller.set_propagate_natural_height(True)
        scroller.set_max_content_height(320)
        scroller.set_margin_bottom(4)
        scroller.set_child(list_box)
        self.body_box.append(scroller)
        return False

    # ------------------------------------------------------------------
    # Bluetooth
    # ------------------------------------------------------------------
    def _fetch_bluetooth(self) -> None:
        show_out = _run_out(["bluetoothctl", "show"], timeout=3.0)
        powered = "Powered: yes" in show_out
        raw = _run_out(["bluetoothctl", "devices"], timeout=3.0)
        devices: list[tuple[bool, bool, bool, str, str]] = []
        for line in raw.splitlines():
            if not line.startswith("Device "):
                continue
            parts = line.split(" ", 2)
            if len(parts) < 3:
                continue
            mac, name = parts[1].strip(), parts[2].strip()
            info_out = _run_out(["bluetoothctl", "info", mac], timeout=2.0)
            connected = "Connected: yes" in info_out
            paired = "Paired: yes" in info_out
            trusted = "Trusted: yes" in info_out
            devices.append((connected, paired, trusted, mac, name))
        devices.sort(key=lambda d: (not d[0], not d[1], d[4].lower()))
        GLib.idle_add(self._render_bluetooth, powered, devices[:12])

    def _scan_bluetooth(self) -> None:
        if self._bt_scanning:
            return
        self._bt_scanning = True
        self._set_status("Scanning Bluetooth (6s)...")
        self._async_refresh()

        def _worker() -> None:
            rc, out, err = _run_cmd(
                ["bluetoothctl", "--timeout", "6", "scan", "on"],
                timeout=9.0,
                proc_tracker=(self._proc_lock, self._active_procs),
            )
            self._bt_scanning = False
            if self._done:
                return
            if rc == 0:
                GLib.idle_add(self._set_status, "Bluetooth scan finished.", "ok")
            else:
                detail = _sanitize_err(err or out) or f"exit {rc}"
                GLib.idle_add(self._set_status, f"Scan error: {detail}", "error")
            GLib.idle_add(self._async_refresh)

        threading.Thread(target=_worker, daemon=True).start()

    def _bt_connect_flow(self, mac: str, name: str, paired: bool, trusted: bool) -> None:
        def _worker() -> None:
            tracker = (self._proc_lock, self._active_procs)
            if not paired:
                GLib.idle_add(self._set_status, f"Pairing with {name}...")
                rc, out, err = _run_cmd(["bluetoothctl", "pair", mac], timeout=18.0, proc_tracker=tracker)
                if self._done:
                    return
                if rc != 0 and "AlreadyExists" not in out and "AlreadyExists" not in err:
                    combined = f"{err}\n{out}".lower()
                    if any(k in combined for k in ("authentication", "no agent", "pin", "passkey", "rejected")):
                        GLib.idle_add(
                            self._set_status,
                            "Pairing needs passkey/agent — ensure blueman-applet is running or click Manager.",
                            "error",
                        )
                    else:
                        detail = _sanitize_err(err or out) or f"exit {rc}"
                        GLib.idle_add(self._set_status, f"Pair failed: {detail}", "error")
                    GLib.idle_add(self._async_refresh)
                    return
                trusted = False

            if not trusted:
                rc, out, err = _run_cmd(["bluetoothctl", "trust", mac], timeout=6.0, proc_tracker=tracker)
                if self._done:
                    return
                if rc != 0:
                    detail = _sanitize_err(err or out) or f"exit {rc}"
                    GLib.idle_add(self._set_status, f"Trust failed: {detail}", "error")

            GLib.idle_add(self._set_status, f"Connecting to {name}...")
            rc, out, err = _run_cmd(["bluetoothctl", "connect", mac], timeout=15.0, proc_tracker=tracker)
            if self._done:
                return
            if rc == 0:
                GLib.idle_add(self._set_status, f"Connected to {name}.", "ok")
            else:
                detail = _sanitize_err(err or out) or f"exit {rc}"
                GLib.idle_add(self._set_status, f"Connect failed: {detail}", "error")
            GLib.idle_add(self._async_refresh)

        threading.Thread(target=_worker, daemon=True).start()

    def _open_blueman_manager(self) -> None:
        if shutil.which("blueman-manager"):
            try:
                subprocess.Popen(
                    ["blueman-manager"],
                    stdin=subprocess.DEVNULL,
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                    start_new_session=True,
                )
            except OSError as exc:
                self._set_status(f"Launch error: {exc}", "error")
        else:
            self._set_status("blueman-manager is not installed.", "error")

    def _render_bluetooth(
        self, powered: bool, devices: list[tuple[bool, bool, bool, str, str]]
    ) -> bool:
        if self._done or self.body_box is None:
            return False
        self._clear_body()
        ctrl = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
        ctrl.add_css_class("pop-row")
        lbl = Gtk.Label(label=f"\U000F00AF  Bluetooth: {'On' if powered else 'Off'}")
        lbl.set_hexpand(True)
        lbl.set_halign(Gtk.Align.START)

        scan_btn = Gtk.Button(label="Scanning..." if self._bt_scanning else "Scan")
        scan_btn.add_css_class("pop-action")
        scan_btn.set_sensitive(powered and not self._bt_scanning)
        scan_btn.connect("clicked", lambda _b: self._scan_bluetooth())

        btn = Gtk.Button(label="Off" if powered else "On")
        btn.add_css_class("pop-action")
        btn.connect(
            "clicked",
            lambda _b: self._run_cmd_and_refresh(
                ["bluetoothctl", "power", "off" if powered else "on"],
                busy_msg="Updating Bluetooth power...",
            ),
        )
        ctrl.append(lbl)
        ctrl.append(scan_btn)
        ctrl.append(btn)
        if shutil.which("blueman-manager"):
            mgr_btn = Gtk.Button(label="Manager")
            mgr_btn.add_css_class("pop-action")
            mgr_btn.set_tooltip_text("Open blueman-manager for advanced pairing/PIN prompts")
            mgr_btn.connect("clicked", lambda _b: self._open_blueman_manager())
            ctrl.append(mgr_btn)
        self.body_box.append(ctrl)

        if not devices:
            empty = Gtk.Label(label="No Bluetooth devices yet (click Scan).")
            empty.add_css_class("pop-row")
            self.body_box.append(empty)
            return False

        list_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        list_box.set_margin_top(4)
        list_box.set_margin_bottom(8)
        for connected, paired, trusted, mac, name in devices:
            row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
            row.add_css_class("pop-row")
            info_col = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=1)
            info_col.set_hexpand(True)
            glyph = "\U000F012C" if connected else ("\U000F00B1" if paired else "\U000F00AF")
            lbl_d = Gtk.Label(label=f"{glyph}  {name}")
            lbl_d.set_halign(Gtk.Align.START)
            lbl_d.set_ellipsize(3)
            state_txt = "Connected" if connected else ("Paired" if paired else "New device")
            meta = Gtk.Label(label=f"{state_txt}  ({mac})")
            meta.add_css_class("pop-meta")
            meta.set_halign(Gtk.Align.START)
            info_col.append(lbl_d)
            info_col.append(meta)

            act = Gtk.Button(label="Disconnect" if connected else ("Connect" if paired else "Pair"))
            act.add_css_class("pop-action")
            if connected:
                act.connect(
                    "clicked",
                    lambda _b, m=mac, n=name: self._run_cmd_and_refresh(
                        ["bluetoothctl", "disconnect", m],
                        timeout=10.0,
                        busy_msg=f"Disconnecting {n}...",
                        ok_msg=f"Disconnected {n}.",
                    ),
                )
            else:
                act.connect(
                    "clicked",
                    lambda _b, m=mac, n=name, p=paired, t=trusted: self._bt_connect_flow(m, n, p, t),
                )
            row.append(info_col)
            row.append(act)
            list_box.append(row)

        scroller = Gtk.ScrolledWindow()
        scroller.add_css_class("pop-scroll")
        scroller.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
        scroller.set_propagate_natural_height(True)
        scroller.set_max_content_height(320)
        scroller.set_margin_bottom(4)
        scroller.set_child(list_box)
        self.body_box.append(scroller)
        return False

    # ------------------------------------------------------------------
    # Audio
    # ------------------------------------------------------------------
    def _fetch_audio(self) -> None:
        out = _run_out(["wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@"]).strip()
        muted = "MUTED" in out
        vol = 0
        for token in out.split():
            try:
                vol = int(round(float(token) * 100))
                break
            except ValueError:
                continue
        GLib.idle_add(self._render_audio, vol, muted)

    def _flush_volume(self) -> bool:
        self._pending_vol_source = 0
        val = self._pending_vol_value
        threading.Thread(
            target=_run_cmd,
            args=(["wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", f"{val / 100.0:.2f}"], 2.0),
            daemon=True,
        ).start()
        return False

    def _on_volume_changed(self, scale: Gtk.Scale, lbl: Gtk.Label) -> None:
        val = scale.get_value()
        lbl.set_text(f"\U000F057E  Output Volume: {int(val)}%")
        self._pending_vol_value = val
        if self._pending_vol_source:
            GLib.source_remove(self._pending_vol_source)
        self._pending_vol_source = GLib.timeout_add(60, self._flush_volume)

    def _render_audio(self, vol: int, muted: bool) -> bool:
        if self._done or self.body_box is None:
            return False
        self._clear_body()
        row = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8)
        row.add_css_class("pop-row")
        top = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        icon = "\U000F0581" if muted else "\U000F057E"
        lbl = Gtk.Label(label=f"{icon}  Output Volume: {vol}%" + (" (Muted)" if muted else ""))
        lbl.set_hexpand(True)
        lbl.set_halign(Gtk.Align.START)
        mute_btn = Gtk.Button(label="Unmute" if muted else "Mute")
        mute_btn.add_css_class("pop-action")
        mute_btn.connect(
            "clicked",
            lambda _b: self._run_cmd_and_refresh(["wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", "toggle"]),
        )
        top.append(lbl)
        top.append(mute_btn)
        row.append(top)

        scale = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 0, 150, 5)
        scale.set_value(vol)
        scale.connect("value-changed", self._on_volume_changed, lbl)
        row.append(scale)
        self.body_box.append(row)
        return False

    def _on_key(
        self,
        _ctrl: Gtk.EventControllerKey,
        keyval: int,
        _keycode: int,
        state: Gdk.ModifierType,
    ) -> bool:
        super_held = bool(state & Gdk.ModifierType.SUPER_MASK)
        if keyval == Gdk.KEY_Escape or (super_held and keyval in (Gdk.KEY_c, Gdk.KEY_C)):
            self._close_clean()
            return True
        return False

    def do_activate(self) -> None:
        if self.window is not None:
            self.window.present()
            return

        self._write_pid()
        self._load_css()

        win = Gtk.ApplicationWindow(application=self)
        win.set_title(f"Quick Popover — {self.mode.title()}")
        win.set_decorated(False)
        win.set_resizable(False)
        win.set_default_size(360, -1)
        win.add_css_class("pop-window")

        if HAS_LAYER_SHELL and Gtk4LayerShell is not None:
            if not Gtk4LayerShell.is_supported():
                print(
                    "ERROR: Gtk4LayerShell.is_supported() returned False — "
                    "ensure LD_PRELOAD=/usr/lib/x86_64-linux-gnu/libgtk4-layer-shell.so.0 is set.",
                    file=sys.stderr,
                )
            else:
                Gtk4LayerShell.init_for_window(win)
                Gtk4LayerShell.set_layer(win, Gtk4LayerShell.Layer.OVERLAY)
                Gtk4LayerShell.set_namespace(win, "hypr-popover")
                Gtk4LayerShell.set_anchor(win, Gtk4LayerShell.Edge.TOP, True)
                Gtk4LayerShell.set_anchor(win, Gtk4LayerShell.Edge.RIGHT, True)
                Gtk4LayerShell.set_anchor(win, Gtk4LayerShell.Edge.BOTTOM, False)
                Gtk4LayerShell.set_anchor(win, Gtk4LayerShell.Edge.LEFT, False)
                Gtk4LayerShell.set_margin(win, Gtk4LayerShell.Edge.TOP, 8)
                Gtk4LayerShell.set_margin(win, Gtk4LayerShell.Edge.RIGHT, 10)
                Gtk4LayerShell.set_keyboard_mode(win, Gtk4LayerShell.KeyboardMode.ON_DEMAND)
        else:
            print(
                "ERROR: gir1.2-gtk4layershell-1.0 is unavailable; cannot anchor popover.",
                file=sys.stderr,
            )

        card = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=0)
        card.add_css_class("pop-card")

        titles = {
            "wifi": "\U000F05A9  WI-FI",
            "bluetooth": "\U000F00AF  BLUETOOTH",
            "audio": "\U000F057E  AUDIO",
        }
        header = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        header.add_css_class("pop-header")
        hlbl = Gtk.Label(label=titles.get(self.mode, self.mode.upper()))
        hlbl.add_css_class("pop-header-title")
        hlbl.set_hexpand(True)
        hlbl.set_halign(Gtk.Align.START)
        hlbl.set_valign(Gtk.Align.CENTER)
        close_btn = Gtk.Button(label="\U000F0156")
        close_btn.add_css_class("pop-close")
        close_btn.set_valign(Gtk.Align.CENTER)
        close_btn.set_tooltip_text("Close (Super+C / Esc)")
        close_btn.connect("clicked", lambda _b: self._close_clean())
        header.append(hlbl)
        header.append(close_btn)
        card.append(header)

        status_lbl = Gtk.Label(label="")
        status_lbl.add_css_class("pop-status")
        status_lbl.set_wrap(True)
        status_lbl.set_halign(Gtk.Align.FILL)
        status_lbl.set_xalign(0.0)
        status_lbl.set_visible(False)
        self.status_label = status_lbl
        card.append(status_lbl)

        body = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        body.set_margin_top(8)
        body.set_margin_bottom(12)
        loading = Gtk.Label(label="Loading...")
        loading.add_css_class("pop-row")
        body.append(loading)
        self.body_box = body
        card.append(body)

        footer = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        footer.add_css_class("pop-footer")
        key_lbl = Gtk.Label(label="Super+C")
        key_lbl.add_css_class("pop-footer-key")
        close_lbl = Gtk.Label(label="Close")
        close_lbl.add_css_class("pop-footer-muted")
        close_lbl.set_hexpand(True)
        close_lbl.set_halign(Gtk.Align.START)
        footer.append(key_lbl)
        footer.append(close_lbl)
        card.append(footer)

        win.set_child(card)
        key_ctrl = Gtk.EventControllerKey()
        key_ctrl.connect("key-pressed", self._on_key)
        win.add_controller(key_ctrl)
        win.connect("close-request", lambda _w: self._close_clean())
        sig_add = GLibUnix.signal_add if GLibUnix is not None else GLib.unix_signal_add
        sig_add(
            GLib.PRIORITY_DEFAULT, signal.SIGTERM, lambda: (self._close_clean(), False)[1]
        )
        sig_add(
            GLib.PRIORITY_DEFAULT, signal.SIGINT, lambda: (self._close_clean(), False)[1]
        )

        self.window = win
        win.present()
        self._async_refresh()


def main() -> int:
    parser = argparse.ArgumentParser(description="Persistent top-right quick popover")
    parser.add_argument("--mode", choices=("wifi", "bluetooth", "audio"), default="wifi")
    args = parser.parse_args()
    return QuickPopoverApp(args.mode).run(None)


if __name__ == "__main__":
    raise SystemExit(main())
