# `hyprland-enkush` — Төслийн Бүрэн Гарын Авлага

Энэхүү баримт бичиг нь `hyprland-enkush` төслийн (`main` салбар, commit `2085f36` төлөв) фолдер бүтэц, бүх Python болон C++ файлуудын функц бүрийн оролт/гаралт/ажиллагаа, `install.sh` скриптийн бүтэц, мөн төслийг 100% ажиллуулахад шаардлагатай бүх програм, сан, фонт, сервисүүдийг нэгтгэн тайлбарлана.

> **Архитектурын гол зарчим:** `engine/` ба `scripts/hypr-config.py` нь зөвхөн Python стандарт сан (`tomllib`, `zlib`, `struct`, `json`, `colorsys`) ашиглан **цорын ганц эх сурвалж (single source of truth)** байж тохиргоонуудыг render хийнэ. Харин байнга дуудагддаг 4 интерактив UI програм (`powermenu`, `popover`, `freeze-overlay`, `settings`) болон 2 Waybar CFFI plugin нь **native C++17** дээр бичигдэж хурдан асалт, бага RAM зарцуулалтыг хангана.

---

## 1. Фолдер бүтэц ба файл бүрийн товч тайлбар

```text
hyprland-enkush/
├── .gitignore                        # Bytecode, .so, 4 native binary, config/user.toml, .config/waybar/config.jsonc-г Git-ээс хасна
├── README.md                         # Төслийн товч танилцуулга, Ubuntu 26.04 шаардлага, суулгах дараалал, live шалгах жагсаалт
├── manifest.toml                     # Төслийн metadata, хамаарал, 5 preset, symlink mapping, wrapper бүртгэл
├── install.sh                        # Аюулгүй, idempotent аудит, apt суулгагч, build, render, symlink, SDDM opt-in скрипт
│
├── config/
│   ├── defaults.toml                 # Өөрчлөгддөггүй үйлдвэрийн үндсэн тохиргоо ("Reset to Default" эх сурвалж)
│   ├── presets.toml                  # 5 үндсэн өнгөний preset (electric_violet, cobalt_blue, cyber_teal, ember_peach, neon_rose) ба neutral суурь
│   └── user.toml                     # [gitignored] Хэрэглэгчийн хувийн өөрчлөлт (defaults дээр deep merge хийгдэнэ)
│
├── engine/                           # Тохиргоо шалгах, өнгө бодох, render хийх, live reload хийх Python цөм
│   ├── __init__.py                   # engine package-ийн __all__ export (color_math, reloader, renderer, schema)
│   ├── color_math.py                 # WCAG 2.1 contrast тооцоо, HSL/RGB шилжилт, Dark/Light Palette гаргалт
│   ├── schema.py                     # TOML унших/бичих, atomic file write, хязгаар шалгах, keybind давхардал илрүүлэх
│   ├── reloader.py                   # Hyprland/Waybar/SwayNC/Kitty/GTK live reload ба wallpaper шалгах хамгаалалттай dispatcher
│   ├── renderer.py                   # Бүх target render-ийг нэгтгэж atomic бичих orchestrator (render_all)
│   └── renderers/
│       ├── __init__.py               # renderers package marker
│       ├── common.py                 # Keybind формат, Dark/Light opacity, unified modal_radius (>= 14px) туслахууд
│       ├── hypr.py                   # Hyprland 0.53+ (.conf), hypridle, hyprpaper 0.8.3 тохиргоо үүсгэгч
│       ├── hyprlock_assets.py        # Pure Python (struct+zlib) RGBA slanted pill PNG 6 зураг + hyprlock 0.9.2 config үүсгэгч
│       ├── waybar.py                 # Waybar colors.css, config.jsonc (dlopen замтай), GTK3 style.css үүсгэгч
│       ├── swaync_rofi.py            # Rofi 2.0.0 (.rasi) болон SwayNC 0.12.4 (GTK4/Libadwaita) config/style үүсгэгч
│       ├── kitty.py                  # Kitty терминалын colors.conf (16 ANSI өнгө + accent) үүсгэгч
│       └── apps_and_runtime.py       # powermenu.css, settings.css, popover.css, SDDM theme.conf, runtime-config.json, .desktop icon override
│
├── scripts/
│   └── hypr-config.py                # CLI удирдлага (list, set, preset, mode, reset, reset-section, render, apply-json)
│
├── apps/                             # Native C++17 UI програмууд болон Waybar CFFI plugin-ууд
│   ├── common/
│   │   └── waybar_cffi_module.h      # Waybar CFFI ABI v2 C интерфэйс header (хоёр .so plugin хуваалцана)
│   ├── taskbar/
│   │   ├── grouped_taskbar.cpp       # Hyprland socket2 дээр суурилсан HiDPI icon-тэй grouped taskbar plugin
│   │   ├── build.sh                  # libgrouped_taskbar.so compile хийж .config/waybar/cffi/ руу symlink хийнэ
│   │   └── libgrouped_taskbar.so     # [gitignored] Compiled Waybar CFFI shared library
│   ├── workspaces/
│   │   ├── sliding_workspaces.cpp    # Яг 5 дараалсан workspace гүйлгэж харуулах Waybar CFFI plugin
│   │   ├── build.sh                  # libsliding_workspaces.so compile хийж .config/waybar/cffi/ руу symlink хийнэ
│   │   └── libsliding_workspaces.so  # [gitignored] Compiled Waybar CFFI shared library
│   ├── powermenu/
│   │   ├── powermenu.cpp             # GTK4 + gtk4-layer-shell 3x2 Power Menu (countdown, keyboard, detached action)
│   │   ├── powermenu.css             # [rendered] Power Menu GTK4 загвар (14px border-radius, flush gradient header)
│   │   ├── build.sh                  # hypr-powermenu compile хийнэ (-Wall -Wextra -Werror)
│   │   └── hypr-powermenu            # [gitignored] Compiled binary
│   ├── popovers/
│   │   ├── quick_popover.cpp         # GTK4 + gtk4-layer-shell Wi-Fi / Bluetooth / Audio popover (GSubprocess, shell-гүй)
│   │   ├── popover.css               # [rendered] Popover GTK4 загвар (scroll clipping зассан, keycap footer)
│   │   ├── build.sh                  # hypr-popover compile хийнэ
│   │   └── hypr-popover              # [gitignored] Compiled binary
│   ├── screenshot/
│   │   ├── freeze_overlay.cpp        # GTK4 + gtk4-layer-shell + Cairo + GdkPixbuf freeze-frame бүс сонгогч
│   │   ├── build.sh                  # hypr-freeze-overlay compile хийнэ
│   │   └── hypr-freeze-overlay       # [gitignored] Compiled binary
│   └── settings/
│       ├── hypr_settings.cpp         # 6 tab-тай GTK4 Hypr Settings UI (hypr-config.py руу GSubprocess-оор холбогдоно)
│       ├── settings.css              # [rendered] Hypr Settings GTK4 загвар (Adwaita chrome reset)
│       ├── build.sh                  # hypr-settings compile хийнэ
│       └── hypr-settings             # [gitignored] Compiled binary
│
├── .config/                          # Render хийгдсэн болон статик desktop тохиргоонууд (~/.config/ руу symlink хийгдэнэ)
│   ├── hypr/
│   │   ├── hyprland.conf             # [rendered] Бүх core/*.conf файлуудыг source хийх үндсэн config
│   │   ├── colors.conf               # [rendered] Hyprland өнгөний хувьсагч ($primary, $border_active, $border_inactive гэх мэт)
│   │   ├── hypridle.conf             # [rendered] modules/lock_idle/hypridle.conf руу source хийх wrapper
│   │   ├── hyprlock.conf             # [rendered] modules/lock_idle/hyprlock.conf руу source хийх wrapper
│   │   ├── hyprpaper.conf            # [rendered] Hyprpaper 0.8.3 static wallpaper {} блок (preload-гүй)
│   │   ├── runtime-config.json       # [rendered] Shell script, powermenu, freeze_overlay унших нэгдсэн JSON
│   │   ├── core/
│   │   │   ├── env.conf              # [rendered] Hybrid Intel/NVIDIA MX450 аюулгүй орчны хувьсагчид
│   │   │   ├── monitors.conf         # [rendered] Дэлгэцийн scale ба XWayland zero scaling
│   │   │   ├── input.conf            # [rendered] Гар layout (us,mn), touchpad ба 3 gesture
│   │   │   ├── appearance.conf       # [rendered] Gaps, rounding, border, blur, shadow, animation, dwindle/master
│   │   │   ├── rules.conf            # [rendered] Hyprland 0.53+ named windowrule/layerrule (зөвхөн modal-уудад)
│   │   │   ├── keybinds.conf         # [rendered] Давхардалгүй товчны хослолууд + медиа/гэрэлтүүлгийн товчнууд
│   │   │   └── autostart.conf        # [rendered] env import, portal, polkit, blueman/nm-applet, wallpaper restore
│   │   ├── modules/lock_idle/
│   │   │   ├── hyprlock.conf         # [rendered] Hyprlock 0.9.2 layout (6 RGBA PNG block, hide_cursor = false)
│   │   │   └── hypridle.conf         # [rendered] 300s lock / 420s dpms off / 900s suspend
│   │   ├── assets/
│   │   │   └── lock-{clock,date,submit,weather,status,power}-bg.png  # [rendered] Pure-Python 6 slanted RGBA PNG
│   │   └── scripts/
│   │       ├── common.sh             # Дундын PATH, XDG_*, hypr_cfg_get, hypr_is_live туслахууд
│   │       ├── kb-layout.sh          # Гарны хэл (us/mn + CapsLock) Waybar JSON ба солих скрипт
│   │       ├── lock-status.sh        # Hyprlock доод мөрийн Wi-Fi / дуу / батерейн статус
│   │       ├── open-browser.sh       # Configured browser -> fallback -> Flatpak Zen Browser эхлүүлэгч
│   │       ├── open-popover.sh       # Wi-Fi/BT/Audio popover toggle (mutual exclusion, swaync хаах, setsid)
│   │       ├── open-sysmon.sh        # btop -> htop -> gnome-system-monitor дарааллаар нээх скрипт
│   │       ├── rofi-launcher.sh      # Rofi drun toggle (өмнө нээлттэй modal-уудыг хааж нээнэ)
│   │       ├── screenshot.sh         # grim -> hypr-freeze-overlay (fallback: slurp+magick) -> wl-copy + notify-send
│   │       ├── set-wallpaper.sh      # Atomic symlink, flock, timeout-тай hyprpaper IPC, crash backoff, awww/swaybg fallback
│   │       ├── setup-portals.sh      # Hyprland дотор GNOME portal зогсоож GTK/Hyprland portal зөв bind хийх
│   │       ├── smart-close.sh        # Super+C дараалал: screenshot -> powermenu -> rofi -> popover -> swaync -> active window
│   │       ├── start-polkit.sh       # policykit-1-gnome (fallback бусад) agent-ийг нэг удаа асаах
│   │       ├── switch-primary.sh     # Primary өнгө солих (next) эсвэл Rofi menu-ээр сонгох
│   │       ├── theme-mode.sh         # Waybar Dark/Light icon + JSON төлөв
│   │       ├── toggle-swaync.sh      # Popover/Rofi хааж SwayNC panel нээх/хаах
│   │       └── weather.sh            # wttr.in цаг агаар (cache-тэй, curl --max-time 3)
│   ├── waybar/
│   │   ├── colors.css                # [rendered] Waybar GTK3 өнгөний @define-color хувьсагч
│   │   ├── style.css                 # [rendered] Diagonal slanted segment, solid tooltip, power cap CSS
│   │   ├── config.jsonc              # [gitignored, rendered] Waybar модулууд (dlopen абсолют замтай тул local render хийнэ)
│   │   └── cffi/                     # [gitignored] libgrouped_taskbar.so ба libsliding_workspaces.so symlink
│   ├── rofi/
│   │   ├── colors.rasi               # [rendered] Rofi өнгөний хувьсагч
│   │   ├── config.rasi               # [rendered] APPS launcher unified layout (gradient header, textbox-close, keycap footer)
│   │   └── theme-picker.rasi         # [rendered] Primary color сонгогч Rofi layout
│   ├── swaync/
│   │   ├── colors.css                # [rendered] SwayNC өнгөний хувьсагч
│   │   ├── config.json               # [rendered] SwayNC 0.12.4 config (menubar#header, dnd, 3-column buttons-grid, label)
│   │   └── style.css                 # [rendered] SwayNC GTK4/Libadwaita :root override, flush header/footer CSS
│   └── kitty/
│       ├── kitty.conf                # Статик Kitty тохиргоо (төгсгөлд include colors.conf)
│       ├── colors.conf               # [rendered] Kitty accent ба 16 ANSI өнгө (SIGUSR1 live reload)
│       └── kitty-themes/*.conf       # 171 ширхэг бэлэн Kitty өнгөний загвар (сонголтоор ашиглана)
│
├── greeter/
│   ├── README.md                     # Opt-in SDDM greeter суулгах, QML6 багц, GDM руу буцах заавар
│   └── sddm-enkush/
│       ├── Main.qml                  # Qt6 QML login дэлгэц (slanted цаг, avatar, нууц үг, session/power popup)
│       ├── metadata.desktop          # SDDM theme бүртгэлийн файл
│       └── theme.conf                # [rendered] Идэвхтэй primary/mode өнгийг SDDM theme руу синхрончлох config
│
├── docs/
│   ├── kitty-audit.md                # Kitty 0.45.0 config нийцтэй байдлын read-only аудит
│   └── PROJECT_GUIDE.md              # Энэхүү бүрэн гарын авлага
│
└── images/                           # UI дизайны жишиг 7 зураг (hypr-settings, hyprlock, power_menu, rofi, swaync, waybar, wlogout)
```

---

## 2. Бүх Python ба C++ файлуудын функц бүрийн тайлбар

---

### 2.1 Python файлууд (14 файл)

#### `engine/__init__.py` (10 мөр)
Зөвхөн package export (`__all__ = ["color_math", "reloader", "renderer", "schema"]`). Функцгүй.

#### `engine/color_math.py` (396 мөр)
Dark болон Light горимд зориулсан өнгөний хувиргалт, WCAG 2.1 contrast тооцоолол, `Palette` үүсгэлт.

| Функц / Класс | Оролт (Input) | Гаралт (Output) | Хэрхэн ажилладаг |
| --- | --- | --- | --- |
| `normalize_hex` | `value: str` | `str` (`#RRGGBB`) | Хоосон зайг цэвэрлэж `HEX_RE`-ээр 6 оронтой hex мөн эсэхийг шалгана. Буруу бол `ValueError`, зөв бол том үсэгтэй `#RRGGBB` буцаана. |
| `is_valid_hex` | `value: str` | `bool` | `HEX_RE.match(value.strip())` ашиглан 6 оронтой hex зөв эсэхийг exception шидэхгүйгээр шалгана. |
| `hex_to_rgb` | `value: str` | `tuple[int, int, int]` | `normalize_hex` дуудаад R, G, B суваг бүрийг base-16-аас `0..255` бүхэл тоо руу хөрвүүлнэ. |
| `rgb_to_hex` | `r, g, b: int` | `str` (`#RRGGBB`) | Утга бүрийг `0..255` хооронд clamp + round хийж `#RRGGBB` формат руу хөрвүүлнэ. |
| `mix_hex` | `color_a, color_b: str`, `weight_b: float` | `str` | `weight_b`-г `0..1` хооронд хязгаарлаж хоёр өнгөний RGB сувгуудыг шугаман интерполяцаар холино. |
| `shift_hsl` | `color: str`, `dl, ds, dh: float = 0.0` | `str` | `colorsys.rgb_to_hls` ашиглан hue/lightness/saturation-г өөрчилж (`h % 1.0`, `l/s` `0..1` clamp) буцаан hex болгоно. |
| `_srgb_channel_to_linear` | `channel: int` | `float` | sRGB gamma тохируулгын дагуу `0..255` сувгийг шугаман `0..1` утга руу шилжүүлнэ. |
| `relative_luminance` | `color: str` | `float` | WCAG 2.1 томьёо (`0.2126*R + 0.7152*G + 0.0722*B`) ашиглан гэрэлтэлтийг бодно. |
| `contrast_ratio` | `fg, bg: str` | `float` | Хоёр өнгөний `(Lmax + 0.05) / (Lmin + 0.05)` contrast харьцааг бодно. |
| `best_on_color` | `bg: str`, `light='#FFFFFF'`, `dark='#0B0D18'` | `str` | `light` болон `dark` үсэгний аль нь `bg` дээр илүү өндөр contrast өгч буйг сонгоно (`>= 4.5` давуу эрхтэй). |
| `to_hypr_rgba` | `color: str`, `alpha: float = 1.0` | `str` | Hyprland-ийн `rgba(rrggbbaa)` формат руу хувиргана. |
| `to_css_rgba` | `color: str`, `alpha: float = 1.0` | `str` | CSS/Rofi-ийн `rgba(r, g, b, a.2f)` формат руу хувиргана. |
| `ensure_min_contrast_bg` | `primary`, `fg_light`, `fg_dark`, `min_ratio=4.5` | `tuple[str, str]` | `(on_primary, adjusted_primary)` буцаана. Хэрэв contrast хүрэхгүй бол primary өнгийг алхам алхмаар бараан/цайвар болгож `>= min_ratio` хангана. |
| `ensure_min_contrast_fg` | `fg, bg, mode`, `min_ratio=4.5` | `str` | Light горимд `fg`-г бараан, Dark горимд цайвар болгон 40 хүртэл алхмаар `>= min_ratio` хангана; хүрэхгүй бол fallback өнгө буцаана. |
| `effective_icon_theme` | `configured_theme, mode: str` | `str` | Хэрэглэгч `Papirus-Dark`/`Papirus-Light`/хоосон сонгосон бол mode-той автоматаар хослуулна; өөр нэртэй бол тэр хэвээр үлдээнэ. |
| `Palette.ansi_palette` | `self` | `dict[str, str]` | Mode-оос хамааран `ANSI_LIGHT` эсвэл `ANSI_DARK` хуулж `color5`/`color13`-г primary өнгөөр солино. |
| `Palette.as_dict` | `self` | `dict[str, str]` | Бүх өнгөний token-уудыг JSON/template-д бэлэн string dictionary болгон буцаана. |
| `derive_palette` | `primary_hex`, `neutrals`, `preset_name`, `preset_label`, `mode='dark'` | `Palette` | Нэг primary hex-ээс `LIGHT_BASE`/`DARK_BASE` (dark дээр preset neutrals) суурьлан `primary_soft/bright/dim/tint/glow/text/border`, `on_primary`, contrast ratio бүгдийг нэг дор бодож immutable `Palette` буцаана. |

#### `engine/schema.py` (562 мөр)
Тохиргооны schema шалгалт, bounds clamping, deep merge, TOML бичилт ба atomic persistence.

| Функц | Оролт (Input) | Гаралт (Output) | Хэрхэн ажилладаг |
| --- | --- | --- | --- |
| `_load_toml` | `path: Path` | `dict[str, Any]` | Файлыг binary (`"rb"`) горимоор нээж `tomllib.load` дуудан dict буцаана. |
| `_format_toml_key` | `key: str` | `str` | Энгийн identifier бол шууд, үгүй бол JSON-escaped quote-тэй TOML түлхүүр болгоно. |
| `_format_toml_value` | `value: Any` | `str` | `bool`, `int`, `float`, `str`, `list` утгуудыг хүчинтэй TOML синтакс руу форматлана. |
| `dump_toml` | `config: dict`, `header: str \| None` | `str` | Section-үүдийг deterministic дарааллаар (nested dict-ийг inline эсвэл `[section.sub]` хэлбэрээр) TOML текст болгоно. |
| `atomic_write_text` | `path: Path`, `content: str`, `mode=0o644` | `None` | Нэг хавтаст temp файл үүсгэж бичээд `chmod` хийж `os.replace`-ээр атом хэлбэрээр солино (хагас бичигдсэн файл үүсэхгүй). |
| `atomic_write_bytes` | `path: Path`, `data: bytes`, `mode=0o644` | `None` | Binary (PNG гэх мэт) файлыг temp файл + `os.replace`-ээр атом бичнэ. |
| `deep_merge` | `base, override: dict` | `dict[str, Any]` | `base`-ийг `deepcopy` хийж nested dict-үүдийг рекурсив нэгтгэнэ. |
| `load_defaults` | `defaults_path=DEFAULTS_PATH` | `dict[str, Any]` | Өөрчлөгддөггүй `config/defaults.toml`-г уншина. |
| `load_presets` | `presets_path=PRESETS_PATH` | `dict[str, Any]` | `config/presets.toml`-г (neutrals + 5 preset) уншина. |
| `list_presets` | `presets_path=PRESETS_PATH` | `list[dict]` | Preset-үүдийг индекс, нэр, label, primary hex, default тэмдэгтэй дараалсан жагсаалт болгон буцаана. |
| `normalize_binding` | `binding: str` | `str` | Keybind-ийн modifier/key-үүдийг жижиг үсэг + sorted хэлбэрт оруулж давхардал харьцуулахад бэлдэнэ. |
| `validate_keybinds` | `keybinds: dict[str, str]` | `list[str]` | Хориотой түлхүүр (`logout`, `suspend`, `theme_mode` гэх мэт), буруу формат (`MODS, KEY` таслалгүй), давхар binding-уудыг илрүүлж алдааны жагсаалт буцаана. |
| `_coerce_value` | `full_key, value, default_value` | `Any` | CLI/JSON-оос ирсэн string/number утгыг default утгын төрөл (`bool`/`int`/`float`/`str`/`dict`) рүү аюулгүй хувиргана. |
| `validate_config` | `raw_config, defaults, presets, strict_keybinds=True` | `dict[str, Any]` | `defaults` дээр `deep_merge` хийж, бүх тоон утгуудыг боломжит хязгаарт clamp хийж, `mode`/`preset`/`hex`/`keybinds`-ийг шалгана. |
| `resolve_palette` | `config, presets, preset_override, mode_override` | `Palette` | Идэвхтэй эсвэл override preset/custom hex/mode-г авч `derive_palette` дуудна. |
| `load_config` | `user_path, defaults_path, presets_path` | `dict[str, Any]` | `user.toml` байвал уншиж, байхгүй бол хоосон dict авч `validate_config`-аар шалгасан config буцаана (`user.toml` үүсгэхгүй). |
| `save_config` | `config, user_path, defaults_path, presets_path` | `dict[str, Any]` | Config-ийг шалгаад `dump_toml` + `atomic_write_text`-ээр `user.toml`-д бичээд буцаана. |
| `resolve_key_path` | `key: str` | `tuple[str, str]` | `section.key` эсвэл `KEY_ALIASES` богино нэрийг `(section, key)` болгон хөрвүүлнэ. |
| `set_value` | `config, key, value, defaults_path, presets_path` | `dict[str, Any]` | Config-ийг хуулж нэг түлхүүрийг шинэчилээд (`primary_preset` солиход `custom_primary_hex`-г цэвэрлэнэ) validate хийж буцаана. |
| `reset_section` | `config, section, defaults_path, presets_path` | `dict[str, Any]` | Зөвхөн нэг хэсгийг `defaults.toml`-оос сэргээж шалгасан config буцаана. |
| `reset_all` | `defaults_path, presets_path` | `dict[str, Any]` | Үйлдвэрийн `defaults.toml`-ийн цэвэр хуулбарыг буцаана. |

#### `engine/reloader.py` (270 мөр)
Render хийсний дараа live Hyprland session-ийн бүрэлдэхүүнүүдийг аюулгүй reload хийнэ (GNOME session дотор юу ч хийхгүй).

| Функц | Оролт (Input) | Гаралт (Output) | Хэрхэн ажилладаг |
| --- | --- | --- | --- |
| `has_live_hyprland` | байхгүй | `bool` | `HYPRLAND_INSTANCE_SIGNATURE` байгаа, `XDG_CURRENT_DESKTOP` нь цэвэр `gnome` биш, `hyprctl` байгаа үед `True`. |
| `_run_quiet` | `cmd: list[str]`, `timeout=4.0` | `bool` | Stdout/stderr-г хааж timeout-тай `subprocess.run` дуудаад `returncode == 0` эсэх буцаана. |
| `_run_out` | `cmd: list[str]`, `timeout=3.0` | `str` | Stdout уншиж, амжилттай бол `.strip()`, алдаа/timeout бол `""` буцаана. |
| `_signal_process` | `exact_name: str`, `sig: int` | `int` | `pgrep -x` ашиглан PID-үүд олж `os.kill`-ээр сигнал илгээсэн тоог буцаана (`pkill` flag зөрүүнээс сэргийлнэ). |
| `_theme_exists` | `name: str` | `bool` | `/usr/share/themes`, `~/.themes`, `~/.local/share/themes`-д theme хавтас бий эсэхийг шалгана. |
| `_resolve_paired_gtk_theme` | `current_theme, mode: str` | `str` | Dark/Light солигдоход `-dark` хос GTK theme-ийг (`Adwaita-dark`/`Adwaita` fallback-тэй) сонгоно. |
| `sync_gtk_color_scheme` | `mode: str`, `enabled: bool` | `bool` | `gsettings`-ээр `color-scheme` (`prefer-dark`/`prefer-light`) болон `gtk-theme`-г синхрончилно. |
| `_close_open_popovers` | байхгүй | `int` | `XDG_RUNTIME_DIR` доторх `hypr-popover-*.pid` файлуудын процессуудад `SIGTERM` илгээж цэвэрлэнэ. |
| `_reload_swaync` | байхгүй | `bool` | `swaync-client -R` ба `-rs` дуудна; бүтэлгүйтвэл `swaync`-г зогсоож `/tmp/swaync.log` руу detached дахин асаана. |
| `_kill_stale_hyprctl_hyprpaper` | байхгүй | `int` | `/proc/<pid>/cmdline`-аар өөрийн гацсан `hyprctl hyprpaper` процессуудыг олж `SIGTERM` → `SIGKILL` хийнэ. |
| `_has_wallpaper_layer` | байхгүй | `bool` | `hyprctl layers -j` шалгаж `hyprpaper`/`swaybg`/`swww-daemon`/`awww-daemon` layer 0 дээр байгаа эсэхийг мэднэ. |
| `_ensure_wallpaper` | байхгүй | `str` | Wallpaper layer байхгүй бол `set-wallpaper.sh restore` дуудаж `ok` / `restored` / `unverified` / `failed` / `skipped-no-script` буцаана. |
| `reload_all` | `render_only=False`, `config=None` | `dict[str, Any]` | Live Hyprland үед: `hyprctl reload` → stale hyprctl цэвэрлэгээ → wallpaper шалгах → Kitty `SIGUSR1` → GTK sync → popover хаах → SwayNC reload → Waybar `SIGRTMIN+9` & `SIGUSR2` хийж үр дүнгийн dict буцаана. |

#### `engine/renderer.py` (158 мөр)
Бүх модуль renderer-үүдийг нэгтгэх нимгэн orchestrator.

| Функц | Оролт (Input) | Гаралт (Output) | Хэрхэн ажилладаг |
| --- | --- | --- | --- |
| `render_all` | `config`, `output_root`, `preset_override`, `mode_override`, `user_path`, `defaults_path`, `presets_path` | `list[Path]` | `load_config` + `resolve_palette` хийж бүх 28 текст файл + 6 RGBA PNG файлыг `atomic_write_text`/`atomic_write_bytes`-ээр бичиж, `render_icon_overrides` дуудан бичигдсэн нийт замуудыг буцаана. |

#### `engine/renderers/__init__.py` (1 мөр)
Зөвхөн docstring. Функцгүй.

#### `engine/renderers/common.py` (33 мөр)

| Функц | Оролт | Гаралт | Хэрхэн ажилладаг |
| --- | --- | --- | --- |
| `_split_bind` | `binding: str` | `tuple[str, str]` | `"MODS, KEY"` мөрийг таслалаар салгаж `(mods, key)` буцаана. |
| `_keybind_label` | `binding: str` | `str` | `"SUPER, C"` -> `"Super+C"` хэлбэрийн харуулах нэр болгоно. |
| `_effective_modal_opacity` | `p: Palette`, `a: dict` | `float` | Light горимд уншигдах чадварт зориулж `modal_opacity + 0.05` (хамгийн их `0.95`). |
| `_effective_bar_opacity` | `p: Palette`, `a: dict` | `float` | Light горимд `bar_opacity + 0.04` (хамгийн их `0.96`). |
| `_modal_radius` | `a: dict` | `int` | `max(14, int(a["modal_rounding"]))` буцааж 5 modal-ийн гадна буланг жигд `14px`-аас доошгүй байлгана. |

#### `engine/renderers/hypr.py` (488 мөр)

| Функц | Оролт | Гаралт | Хэрхэн ажилладаг |
| --- | --- | --- | --- |
| `_render_hypr_colors` | `p: Palette`, `a: dict` | `str` | `colors.conf` (`$primary`, `$border_active = $primary`, саарал `$border_inactive`, shadow гэх мэт) үүсгэнэ. |
| `_render_hypr_env` | байхгүй | `str` | Hybrid Intel Iris Xe / NVIDIA MX450-д аюулгүй `env.conf` (single-GPU NVIDIA env override-ууд хаалттай) үүсгэнэ. |
| `_render_hypr_monitors` | `cfg: dict` | `str` | `monitor_scale` ба `xwayland.force_zero_scaling` бүхий `monitors.conf` үүсгэнэ. |
| `_render_hypr_input` | `cfg: dict` | `str` | `kb_layouts`, `kb_xkb_toggle`, touchpad natural scroll болон 3 `gesture =` дүрэмтэй `input.conf` үүсгэнэ. |
| `_render_hypr_appearance` | `cfg: dict`, `p: Palette` | `str` | `general`, `decoration` (blur, shadow), `animations`, `dwindle`, `master`, `misc` хэсэгтэй `appearance.conf` үүсгэнэ. |
| `_render_hypr_rules` | `cfg: dict`, `p: Palette` | `str` | Hyprland 0.53+ named `layerrule`/`windowrule` (`waybar`, `rofi`, `hypr-powermenu`, `swaync`, `hypr-popover`, `hypr-screenshot-freeze`, `hypr-settings`) үүсгэнэ. |
| `_render_hypr_autostart` | байхгүй | `str` | `systemctl`/`dbus` env import, `setup-portals.sh`, `start-polkit.sh`, `blueman-applet`, `nm-applet --indicator`, serialized `set-wallpaper.sh restore` үүсгэнэ. |
| `_render_hypr_keybinds` | `cfg: dict` | `str` | Бүх `bind`/`bindel`/`bindl`/`bindm` мөрүүдийг (`sh -c` PATH/XDG_DATA_DIRS export-тэй) үүсгэнэ. |
| `_render_hyprland_conf` | `cfg: dict`, `p: Palette` | `str` | 8 `source = ~/.config/hypr/...` мөртэй үндсэн `hyprland.conf` үүсгэнэ. |
| `_render_hypridle` | байхгүй | `str` | 300s lock / 420s dpms off / 900s suspend listener-тэй `hypridle.conf` үүсгэнэ. |
| `_render_hyprpaper` | байхгүй | `str` | Hyprpaper 0.8.3-т зориулсан `preload`-гүй static `wallpaper { path = ~/.local/state/hyprland-enkush/current-wallpaper; fit_mode = cover }` блок үүсгэнэ. |

#### `engine/renderers/hyprlock_assets.py` (576 мөр)

| Функц | Оролт | Гаралт | Хэрхэн ажилладаг |
| --- | --- | --- | --- |
| `_png_chunk` | `tag: bytes`, `payload: bytes` | `bytes` | PNG стандарт chunk (`len + tag + payload + CRC32`) бэлдэнэ. |
| `_encode_rgba_png` | `width, height: int`, `rows: list[bytearray]` | `bytes` | Pillow-гүйгээр `zlib.compress` + `struct.pack` ашиглан 8-bit RGBA PNG byte-ууд бүтээнэ. |
| `_render_slanted_pill_png` | `fill_left/right`, `border_rgb`, `width/height`, `skew`, `alpha/border/glow/slashes/clip` | `bytes` | Anti-aliased налуу параллелограмм (signed-distance + soft glow + давхар зураас) зураад RGBA PNG буцаана. |
| `_render_lock_clock_png` | `palette`, `width=500`, `height=166` | `bytes` | Налуу цагийн banner PNG (гадна давхар зураас + glow) үүсгэнэ. |
| `_render_lock_date_png` | `palette`, `width=204`, `height=44` | `bytes` | Огнооны жижиг slanted pill PNG үүсгэнэ. |
| `_render_lock_submit_png` | `palette`, `width=56`, `height=46` | `bytes` | Нууц үгийн баруун талын submit товчны slanted PNG үүсгэнэ. |
| `_render_lock_weather_png` | `palette`, `width=166`, `height=42` | `bytes` | Зүүн доод цаг агаарын pill PNG үүсгэнэ. |
| `_render_lock_status_png` | `palette`, `width=336`, `height=42` | `bytes` | Баруун доод статусын pill PNG үүсгэнэ. |
| `_render_lock_power_png` | `palette`, `width=62`, `height=42` | `bytes` | Баруун булангийн power cap PNG үүсгэнэ. |
| `_render_hyprlock_module` | `cfg`, `p: Palette`, `face_exists: bool` | `str` | Hyprlock 0.9.2 config (`background path = screenshot`, `hide_cursor = false`, PNG блокууд дээр `shadow_passes = 0`, input/label/cmd) үүсгэнэ. |

#### `engine/renderers/kitty.py` (56 мөр)

| Функц | Оролт | Гаралт | Хэрхэн ажилладаг |
| --- | --- | --- | --- |
| `_render_kitty_colors` | `p: Palette` | `str` | `p.ansi_palette()` + foreground/background/cursor/tab/mark өнгөнүүдтэй Kitty `colors.conf` үүсгэнэ. |

#### `engine/renderers/swaync_rofi.py` (1022 мөр)

| Функц | Оролт | Гаралт | Хэрхэн ажилладаг |
| --- | --- | --- | --- |
| `_render_rofi_colors` | `p: Palette`, `a: dict` | `str` | Rofi `colors.rasi` (`@primary`, `@close-bg`, `@mantle-footer`, `@footer-divider` гэх мэт) үүсгэнэ. |
| `_render_rofi_config` | `cfg: dict`, `p: Palette` | `str` | Unified `14px` `APPS` launcher `config.rasi` (literal hex `linear-gradient`, `textbox-icon`, `textbox-title`, `action: "kb-cancel"` бүхий `28x28` `textbox-close`, `[Super+C]`/`[Enter]` footer) үүсгэнэ. |
| `_render_rofi_theme_picker` | `cfg: dict`, `p: Palette` | `str` | `SUPER+CTRL+T` primary өнгө сонгогч `theme-picker.rasi` (ижил unified header/close/footer) үүсгэнэ. |
| `_render_swaync_colors` | `p: Palette`, `a: dict` | `str` | SwayNC `@define-color` өнгөний блок үүсгэнэ. |
| `_render_swaync_config` | байхгүй | `str` | SwayNC 0.12.4 schema-д нийцсэн `config.json` (`ignore-gtk-theme: true`, `notification-body-image-width: 200`, `menubar#header`, `dnd`, 3-баганатай `buttons-grid` `[Wi-Fi, Bluetooth, Clear All]`, `label` `[Super+C] Close`) үүсгэнэ. |
| `_render_swaync_style` | `cfg: dict`, `p: Palette` | `str` | `:root` хувьсагчид + `.widget` reset + flush gradient header + `28x28` close товч + uniform notification card border/hover + flush footer CSS үүсгэнэ. |

#### `engine/renderers/waybar.py` (614 мөр)

| Функц | Оролт | Гаралт | Хэрхэн ажилладаг |
| --- | --- | --- | --- |
| `_render_waybar_colors` | `p: Palette`, `a: dict` | `str` | Waybar GTK3 `@define-color` хувьсагчууд үүсгэнэ. |
| `_render_waybar_config` | `cfg: dict`, `p: Palette` | `str` | `modules-left/center/right`, `cffi/sliding-workspaces` ба `cffi/grouped-taskbar` (`Path.home()`-оос абсолют `.so` зам), `clock.calendar.format` Pango өнгө, `kb-layout` (`3s`), `theme-mode` (`60s`), `power`, `notifications` бүхий JSONC үүсгэнэ. |
| `_render_waybar_style` | `cfg: dict`, `p: Palette` | `str` | `108deg` налуу сегментүүд, гадна талдаа тунгалаг `box-shadow: none` calendar tooltip, crisp `#clock` / `#custom-power` GTK3 CSS үүсгэнэ. |

#### `engine/renderers/apps_and_runtime.py` (965 мөр)

| Функц | Оролт | Гаралт | Хэрхэн ажилладаг |
| --- | --- | --- | --- |
| `_render_powermenu_css` | `cfg`, `p: Palette` | `str` | `powermenu.css` (unified `14px`, flush gradient header, `28x28` `.pm-close`, countdown pill, `.pm-tile`, flush `.pm-footer`) үүсгэнэ. |
| `_render_settings_css` | `cfg`, `p: Palette` | `str` | `settings.css` (Adwaita/GTK4 chrome reset, gradient header, sidebar, card, swatch, button, status CSS) үүсгэнэ. |
| `_render_popover_css` | `cfg`, `p: Palette` | `str` | `popover.css` (unified `14px`, flush header, `28x28` `.pop-close`, `.pop-scroll .pop-row { margin: 0px 12px; }` clipping засвар, keycap footer) үүсгэнэ. |
| `_render_sddm_theme_conf` | `cfg`, `p: Palette` | `str` | `greeter/sddm-enkush/theme.conf` INI файлыг идэвхтэй primary/mode/font/city/layout-оор үүсгэнэ. |
| `_render_runtime_json` | `cfg`, `p: Palette`, `presets_path` | `str` | `runtime-config.json` (бүх section, derived palette, presets, `effective_icon_theme`, `keybind_labels`) үүсгэнэ. |
| `render_icon_overrides` | `cfg: dict`, `target_apps_dir: Path` | `list[Path]` | `app_icon_overrides` map дахь `.desktop` файлуудыг `/usr/share/applications` гэх мэтээс олж зөвхөн `Icon=` мөрийг сольсон Hyprland-only override бичнэ; хасагдсан хуучин generated файлуудыг устгана. |

#### `scripts/hypr-config.py` (361 мөр)
Бүх CLI болон `hypr-settings` C++ програмын backend.

| Функц | Оролт | Гаралт | Хэрхэн ажилладаг |
| --- | --- | --- | --- |
| `_sync_and_render` | `cfg`, `output_root`, `render_only`, `preset_override`, `mode_override` | `list[Path]` | `render_all` дуудаад live үед `$HOME/.local/share/hyprland-enkush/applications` icon override sync хийж `reload_all` ажиллуулна. |
| `_resolve_preset_arg` | `value: str` | `str` | Нэр (`ember_peach`) эсвэл индекс (`1..5`)-аар canonical preset нэр олно. |
| `_parse_kv_pair` | `pair: str` | `tuple[str, str]` | `"KEY=VALUE"` мөрийг эхний `=`-ээр салгаж `(key, value)` буцаана. |
| `_cmd_list` | `user_path: Path`, `as_json: bool` | `int` | `as_json=True` бол `config`, `resolved_palette`, contrast ratio, `presets`, `power_actions` JSON хэвлэнэ; үгүй бол хүнд уншигдах хүснэгт хэвлэнэ. |
| `_make_common_parser` | `add_defaults: bool = True` | `argparse.ArgumentParser` | `--config`, `--output-root`, `--render-only`, `--preset`, `--mode`, `--reset`, `--json` нийтлэг flag-уудыг бүртгэнэ. |
| `build_parser` | байхгүй | `argparse.ArgumentParser` | `set`, `preset`, `mode`, `list`, `reset`, `reset-section`, `render`, `apply-json` subcommand-уудыг үүсгэнэ. |
| `main` | `argv: list[str] \| None` | `int` | Subcommand бүрийг чиглүүлнэ (`apply-json` нь stdin-ээс JSON авч hex/keybind/schema шалгаад хадгалж render+reload хийнэ). |

---

### 2.2 C++ файлууд (6 `.cpp` + 1 `.h`)

#### `apps/common/waybar_cffi_module.h` (37 мөр)
Waybar ABI v2 C struct (`wbcffi_init_info`, `wbcffi_config_entry`) ба заавал export хийх 5 C функцийн (`wbcffi_init`, `wbcffi_deinit`, `wbcffi_update`, `wbcffi_refresh`, `wbcffi_doaction`) declaration.

#### `apps/powermenu/powermenu.cpp` (601 мөр)
GTK4 + `gtk4-layer-shell` 3×2 Power Menu modal (`hypr-powermenu`).

| Функц | Оролт (Input) | Гаралт (Output) | Хэрхэн ажилладаг |
| --- | --- | --- | --- |
| `exe_dir` | байхгүй | `fs::path` | `/proc/self/exe` symlink-ийг `g_file_read_link`-ээр уншиж binary-ийн хавтасыг олно. |
| `pid_file_path` | байхгүй | `fs::path` | `$XDG_RUNTIME_DIR/hypr-powermenu.pid` (fallback `/tmp`) зам буцаана. |
| `write_pid` / `clear_pid` | байхгүй | `void` | Өөрийн PID-г бичнэ; гарахдаа зөвхөн файл дахь PID өөртэй нь таарвал устгана. |
| `has_bin` | `const char* name` | `bool` | `g_find_program_in_path`-ээр команд `PATH`-д байгаа эсэхийг шалгана. |
| `child_setsid_setup` | `gpointer` | `void` | `g_spawn_async` child setup callback — `setsid()` дуудан шинэ session-д салгана. |
| `spawn_detached` | `vector<const char*>` | `void` | `g_spawn_async` (argv array, shell-гүй, stdin/out/err `/dev/null`)-аар команд салгаж асаана. |
| `run_power_action` | `string id` | `void` | `lock` (`hyprlock`/`loginctl`), `logout` (`hyprctl dispatch exit`), `suspend`/`hibernate`/`reboot`/`shutdown` (`systemctl`) үйлдлийг ажиллуулна. |
| `load_runtime_power_config` | `fs::path app_dir` | `RuntimePowerConfig` | `runtime-config.json`-аас `cooldown_seconds` ба `default_action`-г `jsoncpp`-ээр уншина. |
| `update_selection` | `AppState*`, `ptrdiff_t new_idx` | `void` | Индексийг `0..5` хооронд ороож `.selected` CSS class-ийг шилжүүлнэ. |
| `stop_sources` | `AppState*` | `void` | Timer, `SIGTERM`, `SIGINT` GLib source-уудыг цэвэрлэнэ. |
| `cancel_and_quit` | `AppState*` | `void` | Үйлдэл хийхгүйгээр source/PID цэвэрлэж `g_application_quit` дуудна. |
| `execute_and_quit` | `AppState*`, `string action_id` | `void` | Цэвэрлээд quit хийсний дараа `run_power_action` дуудна. |
| `on_tick` | `gpointer user_data` | `gboolean` | Секунд бүр `remaining`-г 1-ээр бууруулж badge/footer шинэчилнэ; `0` болоход автоматаар гүйцэтгэнэ. |
| `on_signal` / `on_close_clicked` / `on_close_request` | GLib/GTK args | `gboolean`/`void` | `SIGTERM`/`SIGINT`/`×`/цонх хаах үед `cancel_and_quit` дуудна. |
| `on_tile_clicked` / `on_tile_hover` | GTK args, `TileClickData*` | `void` | Tile дээр дарахад шууд гүйцэтгэнэ; хулгана дээгүүр ороход selection шинэчилнэ. |
| `on_key_pressed` | GTK key args, `AppState*` | `gboolean` | `Esc`/`Super+C` хаах, `Enter` гүйцэтгэх, сум/`Tab` шилжих, `L`/`E`/`U`/`H`/`R`/`S` шууд ажиллуулах. |
| `load_css` | `fs::path css_path` | `void` | `powermenu.css`-г `USER` приоритетээр GTK display-д ачаална. |
| `on_activate` | `GtkApplication*`, `AppState*` | `void` | `gtk4-layer-shell` (`OVERLAY`, `EXCLUSIVE`), flush header + countdown + `×`, 3×2 grid, `[Super+C]` footer ба timer-г бүтээнэ. |
| `main` | `argc, argv` | `int` | `--help` шалгаж `runtime-config.json` уншаад `GtkApplication` ажиллуулж гарахдаа цэвэрлэнэ. |

#### `apps/popovers/quick_popover.cpp` (1679 мөр)
GTK4 + `gtk4-layer-shell` top-right Wi-Fi / Bluetooth / Audio popover (`hypr-popover`).

| Функц | Оролт (Input) | Гаралт (Output) | Хэрхэн ажилладаг |
| --- | --- | --- | --- |
| `exe_dir`, `pid_file_path`, `write_pid`, `clear_pid`, `has_bin` | zam/ner | `fs::path`/`void`/`bool` | `powermenu.cpp`-тэй ижил үндсэн туслахууд (mode-оор ялгасан pidfile). |
| `trim_copy`, `to_lower`, `title_case`, `split_lines` | `string` | `string`/`vector<string>` | Текст цэвэрлэх, том/жижиг үсэг болгох, мөрөөр салгах. |
| `unescape_nmcli` / `split_nmcli_terse` | `string` | `string`/`vector<string>` | `nmcli -t` гаралтын escaped `\\:` ба `\\\\` тэмдэгтүүдийг зөв задлана (SSID доторх `:` эвдрэхгүй). |
| `sanitize_err` | `raw`, `secret=""`, `limit=110` | `string` | Алдааны текстээс нууц үгийг `***` болгон нууж, сүүлчийн хоосон биш мөрийг `limit` уртаар богиносгоно. |
| `Tracker::stop_all` | байхгүй | `void` | Бүх идэвхтэй `GSubprocess`-г цуцалж (`g_cancellable_cancel` + `g_subprocess_force_exit`) зогсооно. |
| `on_comm_done` / `on_comm_timeout` | GLib async args | `void`/`gboolean` | Worker thread-ийн хувийн `GMainContext` дээр stdout/stderr унших эсвэл timeout болоход процессыг зогсоох callback. |
| `run_cmd` / `run_out` | `args: vector<string>`, `timeout_ms`, `Tracker*` | `CmdResult`/`string` | `g_subprocess_newv` (shell-гүй argv!) + хувийн `GMainContext`/`GMainLoop` ашиглан pipe deadlock-гүй, яг ms timeout-тэй команд ажиллуулна. |
| `child_setsid_setup` / `spawn_detached` | `args`, `err_msg` | `void`/`bool` | `blueman-manager` мэтийн UI програмыг тусдаа session-д асаана. |
| `AppState::spawn_worker` / `join_workers` | `function<void()>` | `void` | Арын `std::thread`-үүдийг бүртгэж, програм хаагдахад аюулгүй join хийнэ (UAF-гүй). |
| `set_status` / `post_status` | `AppState*`, `msg`, `kind` | `void` | `.pop-status` мөрийг `info`/`ok`/`error` загвараар шинэчилнэ (`post_status` нь `g_idle_add`-ээр main thread руу дамжуулна). |
| `clear_body` / `post_refresh` | `AppState*` | `void` | Body доторх хуучин widget-үүдийг цэвэрлэнэ / дахин сэргээхийг main thread дээр захиална. |
| `run_cmd_and_refresh` | `AppState*`, `cmd`, `timeout_ms`, `busy/ok_msg`, `secret` | `void` | Командыг worker thread дээр гүйцэтгэж үр дүнг статусаар харуулсны дараа UI-г refresh хийнэ. |
| `close_clean` | `AppState*` | `void` | Volume timer, сигнал, идэвхтэй subprocess, pidfile цэвэрлэж quit хийнэ. |
| `connect_wifi` / `connect_wifi_with_password` | `AppState*`, `ssid`, `sec`/`password`, `is_saved` | `void` | Хадгалагдаагүй нууц үгтэй сүлжээ бол inline `GtkPasswordEntry` нээнэ; хадгалагдсан эсвэл нууц үг орж ирэхэд `nmcli dev wifi connect` дуудаж нууц үгийг алдаанаас нууна. |
| `render_wifi` / `fetch_wifi` | `AppState*`, `radio`, `nets` | `void` | `nmcli`-ээр радио төлөв, хадгалсан сүлжээ, ойр байгаа 10 сүлжээг авч scroll-clipping зассан жагсаалт + password prompt зурна. |
| `scan_bluetooth` | `AppState*` | `void` | `bluetoothctl --timeout 6 scan on` командыг давхардалгүй (atomic flag) worker дээр ажиллуулна. |
| `bt_connect_flow` | `AppState*`, `mac`, `name`, `paired`, `trusted` | `void` | `pair` -> `trust` -> `connect` дарааллаар холбоно; PIN/passkey agent дутагдвал `blueman-applet`/Manager заавар үзүүлнэ. |
| `render_bluetooth` / `fetch_bluetooth` | `AppState*`, `powered`, `devices` | `void` | `bluetoothctl show/devices/info`-оос 12 хүртэл төхөөрөмжийг ангилж Scan/On/Off/Manager товчтой жагсаалт зурна. |
| `flush_volume` | `gpointer data` | `gboolean` | 60ms debounce дууссаны дараа `wpctl set-volume` командыг worker thread-ээр илгээнэ. |
| `render_audio` / `fetch_audio` | `AppState*`, `vol`, `muted` | `void` | `wpctl get-volume` уншиж Mute/Unmute товч ба `0..150%` (step 5) slider зурна. |
| `async_refresh`, `load_css`, `on_key_pressed`, `on_signal` | GTK/GLib args | `void`/`gboolean` | Горимоос хамааран fetch thread эхлүүлэх, `popover.css` ачаалах, `Esc`/`Super+C`/сигналаар цэвэр хаах. |
| `on_activate` | `GtkApplication*`, `AppState*` | `void` | Баруун дээр (`TOP|RIGHT`) `ON_DEMAND` keyboard-тэй `hypr-popover` layer-shell цонх, unified header/`×`, status, body, `[Super+C]` footer бүтээнэ. |
| `main` | `argc, argv` | `int` | `--mode wifi\|bluetooth\|audio` / `--help` parse хийж app ажиллуулаад гарахдаа worker-уудыг join хийнэ. |

#### `apps/screenshot/freeze_overlay.cpp` (453 мөр)
GTK4 + `gtk4-layer-shell` + Cairo + GdkPixbuf freeze-frame screenshot бүс сонгогч (`hypr-freeze-overlay`).

| Функц | Оролт (Input) | Гаралт (Output) | Хэрхэн ажилладаг |
| --- | --- | --- | --- |
| `exe_dir` | байхгүй | `fs::path` | `/proc/self/exe`-ээс binary-ийн хавтасыг олно. |
| `load_accent_rgb` | `fs::path app_dir` | `array<double, 3>` | `runtime-config.json`-оос primary hex-ийг `0..1` RGB болгож уншина (fallback `#7C3AED`). |
| `current_rect` | `const AppState*` | `Rect` | Drag эхлэл ба одоогийн цэгээс `(x, y, w, h)` тэгш өнцөгт бодно. |
| `finish_app` | `AppState*`, `int code` | `void` | `exit_code` (`0` амжилт, `130` цуцалсан) тогтоож сигнал source цэвэрлээд quit хийнэ. |
| `crop_and_save` | `AppState*`, `const Rect* rect` | `bool` | `rect == nullptr` бол бүтэн `GdkPixbuf`-г PNG хадгална; үгүй бол widget/зурагны харьцаагаар scale хийж `gdk_pixbuf_new_subpixbuf` -> `gdk_pixbuf_save` хийнэ. |
| `on_draw` | `GtkDrawingArea*`, `cairo_t*`, `width`, `height`, `AppState*` | `void` | Чирээгүй үед 22% бүдэгрүүлэлт + заавар pill, чирэх үед сонголтын гадна 4 зурвас 42% бүдэгрүүлэлт + accent хүрээ + `W x H` хэмжээний pill зурна. |
| `on_drag_begin` / `update` / `end` | `GtkGestureDrag*`, `x/y` эсвэл `dx/dy`, `AppState*` | `void` | Зүүн хулгана чирэлтийг мөрдөж `>= 5x5` px бол crop хадгалан `0` кодоор гарна. |
| `on_rclick` | `GtkGestureClick*`, `AppState*` | `void` | Баруун товшилтоор шууд `130` кодоор цуцална (файл үүсгэхгүй). |
| `on_key_pressed` / `on_signal` | GTK/GLib args | `gboolean` | `Esc`/`Super+C`/сигналаар цуцлах (`130`); `Enter`/`F` товчоор бүтэн дэлгэц хадгалах (`0`). |
| `on_activate` | `GtkApplication*`, `AppState*` | `void` | Frozen PNG-г `GdkPixbuf` ба `GtkPicture`-д ачаалж бүх 4 ирмэгт наалдсан `OVERLAY` layer-shell дээр Cairo давхарга, drag/click/key controller нэмнэ. |
| `main` | `argc, argv` | `int` | `--image` ба `--out` аргумент шалгаад app ажиллуулж `state.exit_code` буцаана (`130` default). |

#### `apps/settings/hypr_settings.cpp` (1518 мөр)
6 tab-тай GTK4 Hypr Settings UI (`hypr-settings`). Python `engine/`-ийг `scripts/hypr-config.py`-ээр дуудна.

| Функц | Оролт (Input) | Гаралт (Output) | Хэрхэн ажилладаг |
| --- | --- | --- | --- |
| `exe_dir`, `trim_copy`, `nice_key_label`, `last_nonempty_line`, `has_bin` | string/path | string/path/bool | Зам олох, текст цэвэрлэх, `foo_bar` -> `Foo Bar`, алдааны сүүлчийн мөр авах, binary шалгах туслахууд. |
| `json_to_string` / `parse_json` | `Json::Value` / `string` | `string` / `bool` | `jsoncpp` ашиглан JSON serialize/deserialize хийнэ. |
| `on_comm_done` / `on_comm_timeout` / `run_subprocess` | `args`, `stdin_data=""`, `timeout_ms` | `CmdResult` | `GSubprocess` (shell-гүй argv + stdin pipe + хувийн `GMainContext` timeout)-оор `hypr-config.py` болон `fc-list` дуудна. |
| `list_installed_fonts` | байхгүй | `vector<string>` | `fc-list : family`-ийн гарцыг default фонтуудтай нэгтгэн sorted жагсаалт буцаана. |
| `AppState::spawn_worker` / `join_workers` | `function<void()>` | `void` | CLI дуудлагын арын thread-үүдийг удирдаж цэвэр join хийнэ. |
| `reload_css` / `install_swatch_css` | `AppState*` | `void` | `settings.css`-г дахин ачаална; preset swatch бүрт `.hs-swatch-idx-N` өнгийг `gtk_css_provider_load_from_string`-ээр (`GTK >= 4.12`) суулгана. |
| `set_status` / `set_busy` / `switch_tab` | `AppState*`, msg/bool/tab_id | `void` | Доод статус мөр, Apply/Reset товчны идэвхгүй төлөв, `GtkStack` + sidebar `.active` шилжүүлнэ. |
| `make_card` / `labeled_row` | title/subtitle/widget | `GtkWidget*` | Тохиргооны нэг төрлийн `.hs-card` блок ба зүүн-label/баруун-control мөр үүсгэнэ. |
| `sync_swatches` / `sync_mode_buttons` | `AppState*` | `void` | Сонгогдсон preset (checkmark `\uF00C`) ба Dark/Light товчны идэвхтэй загварыг шинэчилнэ. |
| `attach_{entry,switch,spin_int,scale}_binding` | widget, `AppState*`, section, key | `void` | Widget өөрчлөгдөх бүрд `st->cfg[section][key]`-г шууд шинэчилэх signal callback (user_data cleanup-тэй) холбоно. |
| `update_font_preview` | `AppState*`, `preview` | `void` | Сонгосон фонтын нэр + `ui_font_size`-аар `PangoAttrList` үүсгэн жишээ текстэд хэрэглэнэ. |
| `build_colors_page` | `AppState*` | `GtkWidget*` | Dark/Light mode, GTK sync, swatch-ууд, custom hex, modal/bar opacity тохиргооны tab. |
| `build_typography_page` | `AppState*` | `GtkWidget*` | Суусан фонтын dropdown, fallback фонт, UI/Waybar/Lock фонтын хэмжээ, амьд preview. |
| `build_blur_page` | `AppState*` | `GtkWidget*` | Blur/passes/size/shadow/animations болон tiled/modal gaps/rounding/border тохиргоо. |
| `build_keybinds_page` | `AppState*` | `GtkWidget*` | `cfg["keybinds"]` дахь бүх хослолын entry мөрүүд. |
| `refresh_override_rows` / `build_icons_page` | `AppState*` | `void` / `GtkWidget*` | `icon_theme` болон per-app `.desktop -> icon` override нэмэх/устгах хэсэг. |
| `build_modules_page` | `AppState*` | `GtkWidget*` | Power menu cooldown + default action, weather/kb/wallpaper/monitor_scale/xwayland, default apps. |
| `rebuild_pages` | `AppState*` | `void` | Reset хийсний дараа `GtkStack` доторх 6 хуудсыг бүгдийг нь дахин бүтээнэ. |
| `dispatch_cli_action` | `AppState*`, `args`, `stdin_data`, msgs, `rebuild` | `void` | `apply-json`/`reset`/`reset-section`-г worker thread дээр ажиллуулж буцаасан JSON-оор `cfg` + CSS + (шаардлагатай бол) UI-г шинэчилнэ. |
| `load_initial_state` | `AppState*`, `err_msg` | `bool` | `python3 scripts/hypr-config.py list --json` дуудаж `cfg`, `presets`, `power_actions`-г ачаална. |
| `on_activate` | `GtkApplication*`, `AppState*` | `void` | `940x620` undecorated цонх, draggable `GtkWindowHandle` header, sidebar, 6-tab stack, footer (`Reset to Default`, `Reset Section`, status, `Apply`) бүтээнэ. |
| `main` | `argc, argv` | `int` | `--help` шалгаж `g_set_prgname("hyprland-settings")` тохируулж app ажиллуулаад worker/provider цэвэрлэнэ. |

#### `apps/taskbar/grouped_taskbar.cpp` (707 мөр)
Hyprland socket/socket2 дээр ажилладаг Waybar CFFI ABI v2 grouped taskbar (`libgrouped_taskbar.so`, GTK3).

| Функц | Оролт (Input) | Гаралт (Output) | Хэрхэн ажилладаг |
| --- | --- | --- | --- |
| `to_lower` / `strip_desktop_suffix` | `string` | `string` | Class/ID харьцуулахад жижиг үсэгт шилжүүлж `.desktop` дагавар хасна. |
| `get_hypr_socket_path` | `const char* filename` | `string` | `$XDG_RUNTIME_DIR/hypr/$HYPRLAND_INSTANCE_SIGNATURE/<filename>` зам буцаана. |
| `connect_unix_socket` | `string path` | `int` (fd) | `AF_UNIX` + `SOCK_CLOEXEC` socket нээж холбоно; алдаатай бол `-1`. |
| `hypr_request` | `string payload` | `string` | `.socket.sock`-д JSON хүсэлт (`j/clients`, `dispatch ...`) илгээж бүх хариуг уншина. |
| `parse_json` / `json_str` | `string raw` | `bool` / `string` | `jsoncpp`-ээр exception-гүй parse хийнэ / string escape хийнэ. |
| `delete_click_context` | `gpointer data` | `void` | Товчны `ClickContext` санах ойг чөлөөлнө. |
| `TaskbarModule::build_desktop_cache` | байхгүй | `void` | Нэг удаа `g_app_info_get_all()` уншиж desktop ID, `StartupWMClass`, executable нэр -> icon mapping cache бүтээнэ. |
| `TaskbarModule::create_icon_widget` | `string app_class` | `GtkWidget*` | Scale factor-д тааруулан `gtk_icon_theme_load_icon_for_scale` + `gdk_cairo_surface_create_from_pixbuf` + `gtk_image_new_from_surface` ашиглан бүрсгэргүй (crisp HiDPI) icon үүсгэнэ. |
| `TaskbarModule::refresh_state_locked_swap` | байхгүй | `void` | `j/clients` + `j/activewindow` уншиж, `ignore_list` хасаж, class-аар бүлэглэн mutex дор state swap хийнэ. |
| `TaskbarModule::rebuild_ui` | байхгүй | `void` | Зөвхөн GTK main thread дээр group товчнууд (active/count indicator, click-ээр focus/cycle) дахин зурна. |
| `on_idle_update`, `on_scale_or_realize`, `on_scale_factor_notify`, `schedule_ui_update` | GLib/GTK args | `gboolean`/`void` | Background thread-ээс `g_idle_add`-ээр UI шинэчлэл дуудна; DPI/scale өөрчлөгдөхөд icon дахин зурна. |
| `TaskbarModule::run_event_loop` | байхгүй | `void` | `.socket2.sock` сонсож `openwindow`/`closewindow`/`activewindow`/`movewindow`/`changefloatingmode` гэх мэт үйл явдалд state шинэчилж UI захиална (`EINTR` аюулгүй). |
| `wbcffi_init` / `wbcffi_deinit` / `wbcffi_update` / `wbcffi_refresh` / `wbcffi_doaction` | Waybar ABI v2 args | `void*`/`void` | Module эхлүүлэх (`icon-size`, `icon-theme`, `ignore-list` уншина), event fd хааж thread join хийх, Waybar callback дамжуулах. |

#### `apps/workspaces/sliding_workspaces.cpp` (405 мөр)
Байнга яг 5 дараалсан workspace (`1..5`, `6` үед `2..6`, `8` үед `4..8`) харуулах Waybar CFFI plugin (`libsliding_workspaces.so`, GTK3).

| Функц | Оролт (Input) | Гаралт (Output) | Хэрхэн ажилладаг |
| --- | --- | --- | --- |
| `compute_window` | `int cur` | `pair<int, int>` | `end = max(5, max(1, cur))`, `start = end - 4` томьёогоор харагдах 5 workspace-ийн мужийг бодно. |
| `get_hypr_socket_path` / `connect_unix_socket` / `hypr_request` / `parse_json` | socket/JSON args | зам / fd / string / bool | `grouped_taskbar.cpp`-тэй ижил Hyprland Unix socket IPC ба аюулгүй JSON parse. |
| `WorkspacesModule::refresh_state` | байхгүй | `void` | `j/activeworkspace` + `j/workspaces` уншиж идэвхтэй, цонхтой (`occupied`), `urgent` төлөвүүдийг mutex дор шинэчилнэ. |
| `WorkspacesModule::update_ui` | байхгүй | `void` | 5 товчны тоог болон `.active`/`.occupied`/`.empty`/`.urgent` CSS class-ийг main thread дээр шинэчилнэ. |
| `on_ws_click` / `on_ws_scroll` | GTK event args | `gboolean` | Дарахад тухайн workspace руу, scroll хийхэд `e+1`/`e-1` workspace руу шилжүүлнэ. |
| `on_idle_update` / `schedule_ui_update` / `run_event_loop` | GLib/GTK args | `gboolean`/`void` | `.socket2.sock` үйл явдалд суурилж polling-гүйгээр `g_idle_add` ашиглан шинэчилнэ. |
| `wbcffi_init` / `wbcffi_deinit` / `wbcffi_update` / `wbcffi_refresh` / `wbcffi_doaction` | Waybar ABI v2 args | `void*`/`void` | Waybar-ийн GTK container-т 5 товч суулгах, цэвэр thread join хийж буулгах, ABI v2 callback-ууд. |

---

## 3. `install.sh` скриптийн дэлгэрэнгүй тайлбар (940 мөр)

`install.sh` нь `set -euo pipefail` горимтой, **idempotent** (олон удаа ажиллуулахад аюулгүй), **анхдагчаар `--dry-run`** горимоор ажилладаг (юу ч өөрчлөхгүй). Хэзээ ч баталгаажуулалтгүйгээр `sudo`/`apt`/`systemctl`/`rfkill` ажиллуулдаггүй ба `config/user.toml`, хэрэглэгчийн wallpapers, GNOME `dconf`/`gsettings`-г хэзээ ч дарж бичдэггүй.

### 3.1 CLI Flag-үүд
| Flag | Үйлдэл |
| --- | --- |
| `--dry-run` *(анхдагч)* | Бүх шалгалтыг хэвлэж, `--apply` юу хийхийг харуулна (өөрчлөлт хийхгүй). |
| `--check`, `--check-deps` | Read-only аудит (`[0]`–`[6]` бүлэг, `[OK]`/`[MISSING]`/`[OPT]`/`[WARN]`/`[INFO]` хүснэгт). |
| `--install-deps` | Дутуу required `apt` багцуудыг цуглуулж асуусаны дараа `sudo apt-get update && install -y` хийнэ (`/usr/local/bin/waybar` эхээс compile хийсэн бол apt-оор дарахгүй). |
| `--enable-services` | `NetworkManager.service`, `bluetooth.service`, `rfkill unblock bluetooth`, хэрэглэгчийн `pipewire*`/`wireplumber` сервисүүдийг зөвшөөрөл авсны дараа идэвхжүүлнэ. |
| `--apply` | Дутуу/хуучирсан 2 `.so` plugin + 4 native GTK4 binary-г build хийж, `hypr-config.py render --render-only` ажиллуулан, хуучин `~/.config/{hypr,waybar,rofi,swaync}`-г `~/.config-backup-<ts>` руу нөөцлөн symlink үүсгэж, `~/.local/bin/hypr-{settings,powermenu,config}` wrapper бичээд `$PATH` болон cursor/rfkill шалгана. |
| `--include-kitty` | `--apply`-тай хамт өгөхөд `~/.config/kitty/colors.conf` symlink хийнэ; `kitty.conf` байхгүй үед л repo-ийн `kitty.conf`-г холбоно (одоо байгааг хэзээ ч дарахгүй). |
| `--install-greeter` | Opt-in: `sddm` + 4 `qml6-module-qtquick*` багц шалгаад, асууж зөвшөөрөл авсны дараа `/usr/share/sddm/themes/sddm-enkush` руу хуулж `systemctl enable sddm` сануулга өгнө (GDM-г өөрөө солихгүй). |
| `--extract-wallpapers` | `~/Pictures/wallpapers/*.zip` байвал `unzip -n` (байгаа файлыг дарахгүй) хийнэ. |
| `-h`, `--help` | Бүх flag-ийн товч заавар хэвлэнэ. |

### 3.2 Гол туслах функцүүд ба хэсгүүд
- `add_missing_apt` — `MISSING_APT_PKGS` массивт давхардалгүй багц нэмнэ.
- `has_bin` / `bin_path` — `SAFE_PATH` (`~/.local/bin:/usr/local/bin:$PATH`) дотор команд хайна.
- `pkg_installed` / `pkg_version` — Multi-arch (`:amd64` + `:i386` давхар суусан `mesa-vulkan-drivers`, `libegl1` гэх мэт) багцуудыг зөв илрүүлэхийн тулд `\n` зааглагчтай `dpkg-query -W` ашиглана.
- `check_bin_row` / `check_bin_alt_row` / `check_pkg_row` / `check_pc_row` / `check_service_row` — Binary, fallback binary, apt багц, `pkg-config` dev header, болон system/user systemd сервис шалгаж форматлан хэвлэнэ.
- `plugin_needs_build` — Output файл байхгүй эсвэл `.cpp`/`.h`/`build.sh`-ийн аль нэг нь шинэчлэгдсэн эсэхийг (`-nt`) шалгана.
- `check_cursor_themes` — `~/.local/share/icons`, `~/.icons`, `/usr/share/icons` дахь `cursors/` хавтас болон `~/.icons/default/index.theme`-ийг шалгана.
- `check_deps` — `[0]` Ubuntu Server суурь + `netplan` шалгалт, `[1]` Hyprland/Wayland + `libhyprwire3` ABI сэрэмжлүүлэг, `[2]` Waybar + CFFI/GTK4 build dev + 6 native artifact шинэлэг байдал, `[3]` сүлжээ/BT/аудио/systemd/rfkill, `[4]` фонт (Nerd Font-г apt-д хуурахгүй, гараар татах заавар өгнө) + Papirus + cursor + wallpaper байгаа эсэх, `[5]` GNOME app-ууд, `[6]` GPU (`lspci` Intel+NVIDIA).
- `build_cffi_plugins` — `libgrouped_taskbar.so` болон `libsliding_workspaces.so`-г `apps/*/build.sh`-ээр build хийнэ.
- `build_one_native_app` / `build_native_apps` — Програм бүрээр тус тус `pkg-config` шалгана (жишээ нь `libgdk-pixbuf-2.0-dev` дутуу байлаа гээд `hypr-powermenu`, `hypr-popover`, `hypr-settings`-ийг алгасахгүй).
- `apply_install` — Build -> render -> backup -> symlink -> wrapper бичилт -> `chmod +x` -> `$PATH`/cursor/rfkill шалгалт.

---

## 4. Төслийг 100% ажиллуулахад шаардлагатай бүх програм, сан, хэрэгслүүд

> **Системийн суурь шаардлага:** **Ubuntu 26.04 (`resolute`)** дээр бүх Hyprland/GTK4 багцууд албан ёсны `universe` repo-д бэлэн байдаг (Ubuntu 24.04 LTS дээр PPA эсвэл эх кодоос compile хийх шаардлагатай). Native C++ UI-үүд **GTK >= 4.12** шаардана.

### 4.1 [0] Ubuntu Server суурь сангууд (Headless TTY-ээс асаахад)
| Багц (`apt`) | Яагаад хэрэгтэй | Төсөлд хэрхэн ашиглагддаг |
| --- | --- | --- |
| `dbus-user-session` | Хэрэглэгчийн D-Bus session | Notification, portal, Waybar, GTK sync, `dbus-update-activation-environment` |
| `libpam-systemd` | `XDG_RUNTIME_DIR` ба user systemd | `/run/user/$UID` үүсгэх, socket/pidfile, `pipewire` user сервис |
| `procps` | `pgrep`, `pkill` хэрэгслүүд | `reloader.py`, `smart-close.sh`, `rofi-launcher.sh`, `set-wallpaper.sh`, `setup-portals.sh`, `start-polkit.sh`, `kb-layout.sh` |
| `libglib2.0-bin` | `gsettings` CLI | `reloader.py` Dark/Light солих үед GTK/Flatpak `color-scheme` + `gtk-theme` sync хийхэд |
| `fontconfig` | `fc-list`, `fc-cache` | `hypr_settings.cpp` фонтын жагсаалт унших, `install.sh` фонт шалгах, Nerd Font бүртгэхэд |
| `mesa-vulkan-drivers` | Intel/Mesa Vulkan драйвер | Hyprland/GTK4 (Vulkan renderer) график хурдатгал |
| `libegl1` | EGL Wayland rendering | Hyprland, Kitty, Waybar, GTK4 цонхнууд дэлгэц дээр зурагдахад |
| `wpasupplicant` | Wi-Fi WPA/WPA2/WPA3 backend | `NetworkManager` / `nmcli` / `hypr-popover` Wi-Fi холболт |
| `wireless-regdb` | Wi-Fi суваг/давтамжийн бүсчлэл | 5GHz/орон нутгийн Wi-Fi сүлжээ бүрэн харагдахад |
| `xdg-user-dirs` | `~/Pictures`, `~/Documents` хавтас | Screenshot (`~/Pictures/Screenshots`) болон wallpaper (`~/Pictures/wallpapers`) |
| `xdg-utils` | `xdg-open` гэх мэт | Апп дотроос холбоос/файл нээх стандарт үйлдэл |
| `pciutils` | `lspci` | `install.sh` GPU (Intel+NVIDIA hybrid) илрүүлэхэд |

*(Мөн Ubuntu Server дээр `/etc/netplan/*.yaml` нь анхдагчаар `renderer: networkd` байдаг; `nmcli` ашиглах бол `renderer: NetworkManager` болгож `sudo netplan apply` хийнэ.)*

### 4.2 [1] Core Hyprland ба Wayland Session
| Програм / Багц | Яагаад хэрэгтэй | Төсөлд хэрхэн ашиглагддаг |
| --- | --- | --- |
| `hyprland` (0.53.3+) | Үндсэн Wayland compositor | Tiling цонх, 3 touchpad gesture, named layer/window rules, IPC socket |
| `hyprlock` (0.9.2+) | Дэлгэц түгжигч | `Super+L`, `hypridle`, `powermenu` Lock — 6 slanted RGBA PNG + screenshot blur |
| `hypridle` | Идэвхгүй үеийн эрчим хүчний удирдлага | 300s lock / 420s DPMS off / 900s suspend |
| `hyprpaper` (0.8.3) | Үндсэн wallpaper daemon | `hyprpaper.conf` static `wallpaper {}` блок (`libhyprwire3` ABI зөрвөл `set-wallpaper.sh` автоматаар fallback хийнэ) |
| `awww` + `awww-daemon` *(optional)* | Wallpaper fallback (0.12+) | `hyprpaper` crash/timeout хийх үед `set-wallpaper.sh` автоматаар ашиглана |
| `swaybg` *(optional)* | Нэмэлт wallpaper fallback | `hyprpaper` ба `awww` хоёулаа байхгүй/ажиллахгүй үед |
| `xdg-desktop-portal-hyprland` | Hyprland Wayland portal | Screen share, screenshot зөвшөөрөл, Flatpak/браузер integration |
| `xdg-desktop-portal-gtk` | GTK файл сонгогч / settings portal | Файл хадгалах цонх, dark/light `color-scheme` sync (`setup-portals.sh` тохируулна) |
| `rofi` (2.0.0) | Програм ба өнгө сонгогч | `Super+R` (`config.rasi`), `Super+Ctrl+T` (`theme-picker.rasi`) |
| `sway-notification-center` (`swaync`, `swaync-client`) | Мэдэгдлийн төв (0.12.4) | `Super+N`, `Super+Shift+N` DND, Waybar хонх товч, toast notification |
| `wl-clipboard` (`wl-copy`, `wl-paste`) | Wayland clipboard | `screenshot.sh` зургийг clipboard-д хуулах, ерөнхий copy/paste |
| `cliphist` | Clipboard түүх | Clipboard түүх хадгалах/сэргээх |
| `grim` | Wayland screenshot авагч | `screenshot.sh` бүтэн эсвэл frozen PNG зураг авах |
| `slurp` | Fallback бүс сонгогч | `hypr-freeze-overlay` байхгүй үед бүс сонгох |
| `swappy` | Screenshot засварлагч | `screenshot.sh edit` горимд зургийг тэмдэглэж засах |
| `libnotify-bin` (`notify-send`) | Desktop мэдэгдэл илгээх | Screenshot хадгалсан, primary өнгө сольсон, браузер олдсонгүй мэдэгдэл |
| `playerctl` | Медиа тоглуулагчийн удирдлага | `XF86AudioPlay/Next/Prev` гар товчнууд |
| `imagemagick` (`magick`, *optional*) | Зураг тайрах fallback | `slurp` fallback замд frozen PNG-г crop хийхэд |

### 4.3 [2] Waybar, Runtime ба Native C++ Build хамаарлууд
| Програм / Багц | Яагаад хэрэгтэй | Төсөлд хэрхэн ашиглагддаг |
| --- | --- | --- |
| `waybar` (0.15+ / 0.16.0) | Дээд статус мөр | CFFI ABI v2 plugin ачаалах (`dlopen`), clock/calendar tooltip, weather, audio/BT/Wi-Fi/kb/theme товчнууд |
| `g++`, `pkg-config` | C++17 compiler ба flag олдог хэрэгсэл | Бүх 6 `apps/*/build.sh` скриптэд |
| `libgtk-3-dev` | GTK3 dev header | `libgrouped_taskbar.so` болон `libsliding_workspaces.so` compile хийхэд |
| `libglib2.0-dev` | GLib/GIO dev header | `gio-unix-2.0` (CFFI taskbar) ба `glib-unix.h` (signal handling) |
| `libgtk-4-dev` + `libgtk-4-1` | GTK4 dev & runtime | 4 native C++ програмыг (`powermenu`, `popover`, `freeze-overlay`, `settings`) compile хийх ба ажиллуулах |
| `libgtk4-layer-shell-dev` + `libgtk4-layer-shell0` | Wayland layer-shell dev & runtime | `powermenu`, `popover`, `freeze-overlay`-г OVERLAY давхаргад бэхлэхэд (`LD_PRELOAD`-гүй native link!) |
| `libjsoncpp-dev` | JSON C++ сан (1.9.6) | CFFI socket IPC, `powermenu`/`freeze_overlay` `runtime-config.json`, `hypr-settings` CLI JSON |
| `libgdk-pixbuf-2.0-dev` + `libpng-dev` | Зураг унших/crop/PNG хадгалах | `hypr-freeze-overlay` screenshot-ийг уншиж тайрч хадгалахад |
| `libgtkmm-3.0-dev`, `libcurl4-openssl-dev` *(optional)* | Waybar source build хийхэд | `resolute` repo дахь `0.15.0`-ийн оронд `waybar 0.16.0` эх кодоос compile хийх бол |
| `gir1.2-adw-1` *(optional)* | Libadwaita GI runtime | SwayNC 0.12.4 UI ажиллахад |

### 4.4 [3] Сүлжээ, Bluetooth, Аудио ба Системийн хэрэгслүүд
| Програм / Багц | Яагаад хэрэгтэй | Төсөлд хэрхэн ашиглагддаг |
| --- | --- | --- |
| `network-manager` (`nmcli`, `NetworkManager.service`) | Сүлжээ удирдах daemon/CLI | `hypr-popover --mode wifi`, `lock-status.sh`, Waybar сүлжээ |
| `network-manager-applet` (`nm-applet`) | NM secret agent | `autostart.conf`-аар асч Wi-Fi нууц үгийн agent болон tray-ийн дэмжлэг өгнө |
| `bluez` (`bluetoothctl`, `bluetooth.service`) | Bluetooth stack | `hypr-popover --mode bluetooth` (active scan, `pair -> trust -> connect`) |
| `blueman` (`blueman-applet`, `blueman-manager`) | BlueZ pairing agent & GUI | PIN/passkey хүлээж авах agent (`autostart.conf`) + Manager товч |
| `pipewire`, `pipewire-pulse`, `wireplumber` (`wpctl`) | Орчин үеийн Linux аудио систем | `hypr-popover --mode audio`, `lock-status.sh`, `XF86Audio*` дууны товчнууд |
| `pavucontrol` | Нарийвчилсан аудио тохиргоо | Waybar аудио зүүн товшилт / нэмэлт төхөөрөмж сонголт |
| `brightnessctl` | Дэлгэцийн гэрэлтүүлэг | `XF86MonBrightnessUp/Down`, Waybar backlight |
| `rfkill` | Радио (Wi-Fi/BT) block шалгах/нээх | `install.sh --check` ба `--enable-services` Bluetooth soft-block шалгах |
| `jq` | Shell JSON parser | `common.sh`, `kb-layout.sh`, `set-wallpaper.sh`, `smart-close.sh`, `theme-mode.sh`, `weather.sh` |
| `curl` | HTTP клиент | `weather.sh` (`wttr.in` цаг агаар татах) |
| `python3` (>= 3.11, `tomllib`) | Config engine ба CLI | `scripts/hypr-config.py`, `engine/*`, `hypr-settings`-ийн backend |
| `flock`, `stdbuf`, `timeout`, `setsid` (`coreutils`/`util-linux`) | Shell процесс хяналт | `set-wallpaper.sh` lock/timeout/daemon, `open-popover.sh` detached launch |
| `unzip` *(optional)* | Архив задлах | `install.sh --extract-wallpapers` (`unzip -n`) |

### 4.5 [4] Фонт, Icon, Cursor ба Wallpapers
| Хөрөнгө | Яагаад хэрэгтэй | Хэрхэн суулгах / ашиглах |
| --- | --- | --- |
| **JetBrainsMono Nerd Font** | Бүх UI текст ба monochrome PUA icon-ууд | `apt fonts-jetbrains-mono` **icon-гүй!** GitHub Nerd Fonts releases-ээс `JetBrainsMono.tar.xz` татаж `~/.local/share/fonts/JetBrainsMono/` руу задлаад `fc-cache -fv` хийнэ. |
| **Noto Sans** (`fonts-noto-core`) | Кирилл / Монгол үсгийн fallback | `engine/` бүх CSS/Hyprland/Hyprlock дээр `fallback_font` болж ашиглагдана. |
| **Papirus-Dark / Papirus-Light** (`papirus-icon-theme`) | Dark/Light хосолдог апп icon theme | `effective_icon_theme()` mode солигдох бүрд Rofi ба `grouped-taskbar`-ийн icon-г автоматаар сольдог. |
| **Custom Cursor** (жнь. `Bibata-Modern-Ice`) | Нэгдмэл хулганы дүрс | `~/.icons/` эсвэл `~/.local/share/icons/`-д задална; `install.sh --check` шалгана. |
| **Wallpapers** (`~/Pictures/wallpapers/`) | Дэлгэцийн зураг | `.png`/`.jpg`/`.jpeg`/`.webp` зураг нэмээд `set-wallpaper.sh next` ажиллуулна. Хоосон бол `restore` алдаагүй `exit 0` хийнэ. |

### 4.6 [5] Үндсэн GNOME апп-ууд ба нэмэлт програмууд
| Програм / Багц | Ангилал | Төсөлд хэрхэн ашиглагддаг |
| --- | --- | --- |
| `nautilus` | Заавал (GNOME) | `Super+E`, Waybar file manager товч |
| `gnome-text-editor` *(fallback `gedit`)* | Заавал (GNOME) | Энгийн текст засварлагч |
| `loupe` *(fallback `eog`)* | Заавал (GNOME) | Зураг үзэгч |
| `file-roller` | Заавал (GNOME) | Архив менежер |
| `gnome-system-monitor` | Заавал (GNOME) | График систем хянагч (`open-sysmon.sh` fallback) |
| `policykit-1-gnome` | Заавал (GNOME) | `start-polkit.sh` root нууц үг асуух агент |
| `kitty` (0.45.0) | Заавал | `Super+Q` терминал (`colors.conf` `SIGUSR1` live reload) |
| `gnome-control-center` | Нэмэлт (GNOME) | `Super+S`, Waybar Settings баруун товшилт (`XDG_CURRENT_DESKTOP=GNOME`) |
| `Zen Browser` (native эсвэл Flatpak `app.zen_browser.zen`) | Нэмэлт | `Super+W`, `open-browser.sh` |
| `btop` | Нэмэлт | `open-sysmon.sh` CLI систем хянагч (`htop` fallback-тэй) |
| `satty` | Нэмэлт | Нэмэлт screenshot annotation хэрэгсэл |

### 4.7 [6] Opt-in SDDM Login Greeter (`greeter/sddm-enkush/`)
| Багц (`apt`) | Яагаад хэрэгтэй | Хэрхэн ашиглах |
| --- | --- | --- |
| `sddm` | Display manager | GDM-ийг орлох login дэлгэц (`sudo systemctl enable sddm`) |
| `qml6-module-qtquick` | QtQuick үндсэн элементүүд | `Main.qml` (`Rectangle`, `Canvas`, `Image`, `Timer`, `Text`, `MouseArea`) |
| `qml6-module-qtquick-controls` | QtQuick Controls | `Main.qml` `TextField` (нууц үгийн талбар) |
| `qml6-module-qtquick-layouts` | QtQuick Layouts | `Main.qml` `RowLayout` |
| `qml6-module-qtquick-window` | QtQuick Window | SDDM Qt6 greeter window integration |

*(Аюулгүй байдлын үүднээс `install.sh --install-greeter` нь GDM-г өөрөө унтраадаггүй; `/etc/sddm.conf.d/10-enkush.conf`-д `[Theme] Current=sddm-enkush` бичиж бэлэн болсон хойноо гараар `sudo systemctl enable sddm` ажиллуулна. Буцахдаа `sudo dpkg-reconfigure gdm3`.)*

---

## 5. Шинэ Ubuntu Server дээр ажиллуулах товч дараалал

1. **Суулгах:**
   ```bash
   bash install.sh --check
   bash install.sh --install-deps
   bash install.sh --apply --include-kitty
   bash install.sh --enable-services
   ```
2. **Гараар хийх зүйлс:**
   - **JetBrainsMono Nerd Font** (`JetBrainsMono.tar.xz`) -> `~/.local/share/fonts/JetBrainsMono/` -> `fc-cache -fv`.
   - **`netplan`:** Wi-Fi/Ethernet-г `nmcli`-ээр удирдах бол `/etc/netplan/*.yaml`-д `renderer: NetworkManager` тохируулаад `sudo netplan apply`.
   - **`$PATH`:** `~/.local/bin`-г `~/.profile` / `~/.bashrc`-д нэмнэ (`export PATH="$HOME/.local/bin:$PATH"`).
   - **Wallpapers & Cursor:** `~/Pictures/wallpapers/`-д зураг, `~/.icons/`-д cursor theme хийнэ.
   - *(Сонголтоор)* SDDM greeter суулгаад `bash install.sh --install-greeter`.
