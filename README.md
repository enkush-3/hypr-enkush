# hyprland-enkush

Modular, dynamically configurable Hyprland 0.53+ desktop suite with single-primary presets, Dark/Light mode switching, native C++ GTK4 layer-shell modals, native Waybar CFFI plugins, and an opt-in SDDM greeter.

## Target Environment
- **Ubuntu 26.04 (`resolute`)** recommended (provides `hyprland 0.53.3`, `hyprlock 0.9.2`, `hyprpaper 0.8.3`, and `libgtk4-layer-shell-dev 1.3.0` natively in `universe`). On Ubuntu 24.04 LTS, configure a Hyprland 0.53+ / `gtk4-layer-shell` PPA or build from source.
- **Python 3.12+** (pure stdlib `tomllib`, `zlib`, `struct` — zero third-party pip deps; tested on Python 3.14.4)
- **GTK >= 4.12** required for native C++ apps (`gtk_css_provider_load_from_string` in `hypr-settings`; Ubuntu 24.04 ships 4.14, 26.04 ships 4.22).
- **Waybar:** Ubuntu `resolute/universe` ships `waybar 0.15.0-1`; this setup targets CFFI ABI v2 (host runs source-built `/usr/local/bin/waybar` `v0.16.0`, protected from apt overwrite by `install.sh`).
- **SwayNC** 0.12.4, **Kitty** 0.45.0
- Hybrid **Intel Iris Xe + NVIDIA GeForce MX450 (2GB VRAM)** safe defaults (single-GPU NVIDIA env overrides stay disabled in `env.conf`)
- **GNOME ecosystem base apps** only (`nautilus`, `gnome-text-editor`, `loupe`, `file-roller`, `gnome-system-monitor`, `policykit-1-gnome`, `gnome-control-center`, `kitty`)

## Fresh Ubuntu Server Setup Order
Note: running bare `bash install.sh` defaults to `--dry-run` (makes zero changes).
```bash
# 1. Read-only audit of base server plumbing, packages, plugins, services, fonts, cursors
bash install.sh --check

# 2. Opt-in interactive apt install of missing packages (protects /usr/local/bin/waybar)
bash install.sh --install-deps

# 3. Build missing/outdated CFFI plugins & native GTK4 apps, render configs (preserves config/user.toml), symlink
bash install.sh --apply --include-kitty

# 4. Opt-in enable/start Bluetooth, NetworkManager, PipeWire/WirePlumber, check rfkill
bash install.sh --enable-services

# 5. (Optional) SDDM greeter theme copy (never alters GDM automatically)
bash install.sh --install-greeter
```

## Notes
- **Ubuntu Server `netplan` handoff:** Minimal Ubuntu Server defaults `/etc/netplan/*.yaml` to `renderer: networkd`. To manage Wi-Fi/Ethernet via `nmcli` and the quick popover, set `renderer: NetworkManager` and run `sudo netplan apply`.
- **JetBrainsMono Nerd Font (manual):** Apt's `fonts-jetbrains-mono` does **not** include Nerd Font glyphs. Download `JetBrainsMono.tar.xz` from Nerd Fonts releases, extract into `~/.local/share/fonts/JetBrainsMono/`, and run `fc-cache -fv`.
- **`~/.local/bin` on `$PATH`:** Ensure `export PATH="$HOME/.local/bin:$PATH"` is in your shell profile on fresh servers so `hypr-config`, `hypr-settings`, and `hypr-powermenu` resolve from TTY/scripts.
- **Empty wallpapers:** If `~/Pictures/wallpapers/` has no images yet, `set-wallpaper.sh restore` logs an `[INFO]` message and exits `0` cleanly (no crash loop). Add `.png`/`.jpg`/`.webp` images and run `set-wallpaper.sh next` (or `restore`).
- **Waybar `config.jsonc`:** Waybar `0.16.0` passes CFFI `module_path` directly to `dlopen()` without `~`/`$HOME` expansion, so `.config/waybar/config.jsonc` is gitignored and generated locally by `install.sh --apply` / `hypr-config render`.
- **Single source of truth:** Edit `engine/`, `apps/`, or `config/defaults.toml`, then run `hypr-config render`. Do not hand-edit generated files under `~/.config/`.
- **Wallpapers & `libhyprwire3` mismatch:** `hyprpaper.conf` uses a static `wallpaper { ... }` block (no `preload =`) pointing at `~/.local/state/hyprland-enkush/current-wallpaper`. `set-wallpaper.sh` wraps every `hyprctl hyprpaper` call with `timeout -k 1 2`, records backoff state in `${XDG_RUNTIME_DIR:-/tmp}/hyprpaper.backoff`, and falls back automatically to `awww` (if installed) or `swaybg` (optional: `sudo apt install swaybg`).
- **Custom cursors:** Place extracted cursor themes (e.g. `Bibata-Modern-Ice`) into `~/.icons/` or `~/.local/share/icons/`. `install.sh --check` validates cursor directories and `~/.icons/default/index.theme`.
- **SDDM greeter:** Strictly opt-in via `bash install.sh --install-greeter` (requires `qml6-module-qtquick`, `qml6-module-qtquick-controls`, `qml6-module-qtquick-layouts`, `qml6-module-qtquick-window`; run `sudo systemctl enable sddm` only when ready to switch from GDM).
- **Native GTK4 C++ apps:** `hypr-powermenu`, `hypr-popover`, `hypr-freeze-overlay`, and `hypr-settings` are compiled locally with `g++ -std=c++17 -O2 -Wall -Wextra -Werror` via each app's `build.sh` (or `install.sh --apply`) using `libgtk-4-dev`, `libgtk4-layer-shell-dev`, `libjsoncpp-dev`, `libgdk-pixbuf-2.0-dev`, and `libpng-dev`. `engine/` and `scripts/hypr-config.py` remain in Python as the single source of truth.
- **Clean distributable archive** (keeps `images/` untouched on disk):
  ```bash
  tar --exclude='images' --exclude='__pycache__' --exclude='*.py[cod]' --exclude='*.so' \
      --exclude='apps/powermenu/hypr-powermenu' --exclude='apps/popovers/hypr-popover' \
      --exclude='apps/screenshot/hypr-freeze-overlay' --exclude='apps/settings/hypr-settings' \
      --exclude='.venv' --exclude='*.log' -czf hyprland-enkush.tar.gz -C .. hyprland-enkush
  ```

## Hyprland Live Verification Checklist
- Bluetooth: toggle power, run **Scan**, pair/trust/connect a device (with `blueman-applet` active), confirm status feedback.
- Wi-Fi: scan, connect to a secured unsaved network via the inline passphrase prompt.
- Wallpaper: verify `hyprctl layers` shows layer 0 background on login and `set-wallpaper.sh next` updates cleanly without hanging.
- Waybar: check crisp HiDPI `grouped-taskbar` icons, slanted cap alignment, calendar tooltip contrast, `kb-layout` (`3s`), `theme-mode` (`60s`), and `sliding_workspaces` scrolling past workspace 5.
- SwayNC: verify notification card borders, hover contrast, and circular close button in both Dark and Light modes.
- Hyprlock & Kitty: check `hyprlock --version` (`v0.9.2`) and verify Dark/Light toggle updates both existing (`SIGUSR1`) and newly opened Kitty windows.
