# SDDM Login Greeter — `sddm-enkush`

Matches `images/wlogout.jpeg` (boot/logout login screen matching `hyprlock.jpeg` aesthetics) with:
- Slanted primary clock banner + dark date pill
- Glowing circular avatar with `<` `>` user-switcher arrows
- Rounded password field with lock icon and primary submit arrow
- Bottom floating bar with weather/city badge, `en`/`EN`/`mn`/`MN` keyboard indicator, **Settings Gear** opening an upward session selector (`Hyprland`, `GNOME`, etc.), and far-right primary power cap.

## Colors Sync
`greeter/sddm-enkush/theme.conf` is updated automatically whenever you apply a preset or custom color via `hypr-settings` or `scripts/hypr-config.py`.

## Opt-In Manual Installation (never executed automatically)
1. Install SDDM and Qt6 QML modules if not already installed (note: switching away from GDM changes your display manager):
   ```bash
   sudo apt install sddm qml6-module-qtquick qml6-module-qtquick-controls qml6-module-qtquick-layouts qml6-module-qtquick-window
   ```
2. Copy this theme into `/usr/share/sddm/themes/`:
   ```bash
   sudo cp -r greeter/sddm-enkush /usr/share/sddm/themes/sddm-enkush
   ```
   (Or run `bash install.sh --install-greeter`, which checks the QML6 modules above and asks for confirmation before copying.)
3. Enable in `/etc/sddm.conf.d/10-enkush.conf`:
   ```ini
   [Theme]
   Current=sddm-enkush
   ```
4. Enable `sddm.service` (opt-in — switches away from GDM on next boot):
   ```bash
   sudo systemctl enable sddm
   ```
5. Test safely in a window (only after installing SDDM, inside a live graphical session):
   ```bash
   sddm-greeter-qt6 --test-mode --theme /usr/share/sddm/themes/sddm-enkush
   ```

## Rollback to GDM
```bash
sudo dpkg-reconfigure gdm3
```
