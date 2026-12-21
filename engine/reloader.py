"""Safe live reload dispatcher for Hyprland components and GTK/portal sync.

Uses direct ``os.kill`` via ``pgrep -x`` (immune to procps ``pkill -SIGUSR1``
flag differences), inlined SwayNC CSS reload with detached restart fallback,
popover dismissal on theme change, and smart GTK dark/light theme pairing.
"""

from __future__ import annotations

import json
import os
import shutil
import signal
import subprocess
import time
from pathlib import Path
from typing import Any


def has_live_hyprland() -> bool:
    """Return True only when executing inside an active Hyprland session."""
    if not os.environ.get("HYPRLAND_INSTANCE_SIGNATURE"):
        return False
    desktop = os.environ.get("XDG_CURRENT_DESKTOP", "").lower()
    if "gnome" in desktop and "hyprland" not in desktop:
        return False
    return shutil.which("hyprctl") is not None


def _run_quiet(cmd: list[str], timeout: float = 4.0) -> bool:
    try:
        res = subprocess.run(
            cmd,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            timeout=timeout,
            check=False,
        )
        return res.returncode == 0
    except (OSError, subprocess.SubprocessError):
        return False


def _run_out(cmd: list[str], timeout: float = 3.0) -> str:
    try:
        res = subprocess.run(
            cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            timeout=timeout,
            check=False,
        )
        return res.stdout.strip() if res.returncode == 0 else ""
    except (OSError, subprocess.SubprocessError):
        return ""


def _signal_process(exact_name: str, sig: int) -> int:
    """Send *sig* to every process matching exact comm *exact_name*."""
    if not shutil.which("pgrep"):
        return 0
    out = _run_out(["pgrep", "-x", exact_name])
    count = 0
    for line in out.splitlines():
        try:
            pid = int(line.strip())
            os.kill(pid, sig)
            count += 1
        except (ValueError, OSError):
            continue
    return count


def _theme_exists(name: str) -> bool:
    search_roots = [
        Path("/usr/share/themes"),
        Path.home() / ".themes",
        Path.home() / ".local/share/themes",
    ]
    return any((root / name).is_dir() for root in search_roots)


def _resolve_paired_gtk_theme(current_theme: str, mode: str) -> str:
    cleaned = current_theme.strip().strip("'\"")
    base = cleaned[:-5] if cleaned.lower().endswith("-dark") else cleaned
    if mode == "dark":
        if base and _theme_exists(f"{base}-dark"):
            return f"{base}-dark"
        if _theme_exists("Adwaita-dark"):
            return "Adwaita-dark"
        return cleaned or "Adwaita-dark"
    if base and _theme_exists(base):
        return base
    return "Adwaita"


def sync_gtk_color_scheme(mode: str, enabled: bool) -> bool:
    """Sync color-scheme AND paired gtk-theme so GTK3/GTK4/Flatpak apps flip live."""
    if not enabled or not shutil.which("gsettings"):
        return False
    mode_norm = "light" if mode == "light" else "dark"
    scheme = "prefer-light" if mode_norm == "light" else "prefer-dark"
    ok_scheme = _run_quiet(
        ["gsettings", "set", "org.gnome.desktop.interface", "color-scheme", scheme]
    )
    current_theme = _run_out(
        ["gsettings", "get", "org.gnome.desktop.interface", "gtk-theme"]
    )
    paired_theme = _resolve_paired_gtk_theme(current_theme, mode_norm)
    ok_theme = _run_quiet(
        ["gsettings", "set", "org.gnome.desktop.interface", "gtk-theme", paired_theme]
    )
    return ok_scheme and ok_theme


def _close_open_popovers() -> int:
    runtime = Path(os.environ.get("XDG_RUNTIME_DIR", "/tmp"))
    closed = 0
    for pf in list(runtime.glob("hypr-popover-*.pid")) + [runtime / "hypr-popover.pid"]:
        if not pf.exists():
            continue
        try:
            pid = int(pf.read_text(encoding="utf-8").strip())
            os.kill(pid, signal.SIGTERM)
            closed += 1
        except (ValueError, OSError):
            pass
        try:
            pf.unlink(missing_ok=True)
        except OSError:
            pass
    return closed


def _reload_swaync() -> bool:
    ok_cfg = False
    ok_css = False
    if shutil.which("swaync-client"):
        ok_cfg = _run_quiet(["swaync-client", "-R"], timeout=3.0)
        ok_css = _run_quiet(["swaync-client", "-rs"], timeout=3.0)
    if ok_cfg and ok_css:
        return True
    # Fallback: clean detached restart if swaync-client reload fails or times out.
    if shutil.which("swaync"):
        _signal_process("swaync", signal.SIGTERM)
        try:
            with open("/tmp/swaync.log", "ab") as log_fh:
                subprocess.Popen(
                    ["swaync"],
                    stdin=subprocess.DEVNULL,
                    stdout=log_fh,
                    stderr=log_fh,
                    start_new_session=True,
                )
            return True
        except OSError:
            return False
    return False


def _kill_stale_hyprctl_hyprpaper() -> int:
    """Terminate hung ``hyprctl hyprpaper`` IPC children owned by this user."""
    proc_root = Path("/proc")
    if not proc_root.is_dir():
        return 0
    uid = os.getuid()
    self_pid = os.getpid()
    killed_pids: list[int] = []
    for entry in proc_root.iterdir():
        if not entry.name.isdigit():
            continue
        pid = int(entry.name)
        if pid == self_pid:
            continue
        try:
            if entry.stat().st_uid != uid:
                continue
            raw_cmd = (entry / "cmdline").read_bytes()
        except OSError:
            continue
        parts = [p.decode("utf-8", errors="ignore") for p in raw_cmd.split(b"\x00") if p]
        if len(parts) >= 2 and os.path.basename(parts[0]) == "hyprctl" and parts[1] == "hyprpaper":
            try:
                os.kill(pid, signal.SIGTERM)
                killed_pids.append(pid)
            except OSError:
                continue
    if killed_pids:
        time.sleep(0.1)
        for pid in killed_pids:
            try:
                os.kill(pid, signal.SIGKILL)
            except OSError:
                continue
    return len(killed_pids)


def _has_wallpaper_layer() -> bool:
    """Return True if a background wallpaper layer is currently mounted."""
    raw = _run_out(["hyprctl", "layers", "-j"], timeout=2.0)
    if not raw:
        return False
    try:
        data = json.loads(raw)
    except json.JSONDecodeError:
        return False
    if not isinstance(data, dict) or not data:
        return False
    for mon_info in data.values():
        levels = mon_info.get("levels", {}) if isinstance(mon_info, dict) else {}
        bg_layers = levels.get("0", []) if isinstance(levels, dict) else []
        for layer in bg_layers:
            ns = str(layer.get("namespace", "")) if isinstance(layer, dict) else ""
            if ns in ("hyprpaper", "swaybg", "swww-daemon") or ns.startswith("awww-daemon"):
                return True
    return False


def _ensure_wallpaper() -> str:
    """Ensure a wallpaper layer is active without disturbing a healthy daemon."""
    if _has_wallpaper_layer():
        return "ok"
    candidates = [
        Path.home() / ".config/hypr/scripts/set-wallpaper.sh",
        Path(__file__).resolve().parent.parent / ".config/hypr/scripts/set-wallpaper.sh",
    ]
    script = next((p for p in candidates if p.is_file() and os.access(p, os.X_OK)), None)
    if script is None:
        return "skipped-no-script"
    ok = _run_quiet([str(script), "restore"], timeout=12.0)
    if not ok:
        return "failed"
    return "restored" if _has_wallpaper_layer() else "unverified"


def reload_all(
    render_only: bool = False,
    config: dict[str, Any] | None = None,
) -> dict[str, Any]:
    """Reload live Hyprland desktop components safely when possible."""
    if render_only or not has_live_hyprland():
        return {
            "reloaded": False,
            "reason": "render-only" if render_only else "no-live-hyprland",
            "actions": {},
        }

    actions: dict[str, Any] = {}
    actions["hyprland"] = _run_quiet(["hyprctl", "reload"])
    actions["stale_hyprctl_killed"] = _kill_stale_hyprctl_hyprpaper()
    actions["wallpaper"] = _ensure_wallpaper()

    # Signal Kitty and other live clients BEFORE Waybar SIGUSR2 so a Waybar-triggered
    # child process is never torn down before Kitty/SwayNC/GTK receive their updates.
    actions["kitty_pids"] = _signal_process("kitty", signal.SIGUSR1)

    if config is not None:
        theme = config.get("theme", {})
        mode = str(theme.get("mode", "dark")).lower()
        if bool(theme.get("sync_gtk_apps", False)):
            actions["gtk_sync"] = sync_gtk_color_scheme(mode, enabled=True)

    actions["popovers_closed"] = _close_open_popovers()
    actions["swaync"] = _reload_swaync()

    actions["waybar_mode_pids"] = _signal_process("waybar", signal.SIGRTMIN + 9)
    actions["waybar_css_pids"] = _signal_process("waybar", signal.SIGUSR2)

    return {"reloaded": True, "reason": "ok", "actions": actions}
