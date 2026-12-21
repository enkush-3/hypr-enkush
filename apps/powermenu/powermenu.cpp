// Native C++ GTK4 + gtk4-layer-shell Power Menu modal with live countdown.
// Reads runtime-config.json (rendered by engine/) so defaults stay single-source.

#include <glib-unix.h>
#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>
#include <json/json.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct ActionSpec {
    const char* id;
    const char* label;
    const char* key;
    const char* icon;
    bool danger;
};

constexpr std::array<ActionSpec, 6> kActions = {{
    {"lock", "LOCK", "L", "\U000F033E", false},
    {"logout", "LOGOUT", "E", "\U000F0343", false},
    {"suspend", "SUSPEND", "U", "\U000F04B2", false},
    {"hibernate", "HIBERNATE", "H", "\U000F02CA", false},
    {"reboot", "REBOOT", "R", "\U000F0709", false},
    {"shutdown", "SHUTDOWN", "S", "\U000F0425", true},
}};

fs::path exe_dir() {
    char* link = g_file_read_link("/proc/self/exe", nullptr);
    if (!link) {
        return fs::current_path();
    }
    fs::path p(link);
    g_free(link);
    return p.parent_path();
}

fs::path pid_file_path() {
    const char* rt = std::getenv("XDG_RUNTIME_DIR");
    return fs::path(rt && *rt ? rt : "/tmp") / "hypr-powermenu.pid";
}

void write_pid() {
    try {
        std::ofstream out(pid_file_path(), std::ios::trunc);
        if (out) {
            out << getpid() << '\n';
        }
    } catch (const std::exception&) {
    }
}

void clear_pid() {
    try {
        const fs::path p = pid_file_path();
        if (!fs::exists(p)) {
            return;
        }
        std::ifstream in(p);
        std::string line;
        std::getline(in, line);
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) {
            line.pop_back();
        }
        if (line == std::to_string(getpid())) {
            std::error_code ec;
            fs::remove(p, ec);
        }
    } catch (const std::exception&) {
    }
}

bool has_bin(const char* name) {
    char* found = g_find_program_in_path(name);
    if (!found) {
        return false;
    }
    g_free(found);
    return true;
}

void child_setsid_setup(gpointer) {
    setsid();
}

void spawn_detached(const std::vector<const char*>& args) {
    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (const char* a : args) {
        argv.push_back(const_cast<char*>(a));
    }
    argv.push_back(nullptr);

    GError* err = nullptr;
    const auto flags = static_cast<GSpawnFlags>(
        G_SPAWN_SEARCH_PATH |
        G_SPAWN_STDIN_FROM_DEV_NULL |
        G_SPAWN_STDOUT_TO_DEV_NULL |
        G_SPAWN_STDERR_TO_DEV_NULL
    );
    if (!g_spawn_async(nullptr, argv.data(), nullptr, flags, child_setsid_setup, nullptr, nullptr, &err)) {
        if (err) {
            std::cerr << "ERROR: failed to launch " << args[0] << ": " << err->message << '\n';
            g_error_free(err);
        }
    }
}

void run_power_action(const std::string& id) {
    if (id == "lock") {
        if (has_bin("hyprlock")) {
            spawn_detached({"hyprlock"});
        } else if (has_bin("loginctl")) {
            spawn_detached({"loginctl", "lock-session"});
        }
    } else if (id == "logout") {
        if (has_bin("hyprctl")) {
            spawn_detached({"hyprctl", "dispatch", "exit"});
        }
    } else if (id == "suspend") {
        if (has_bin("systemctl")) {
            spawn_detached({"systemctl", "suspend"});
        }
    } else if (id == "hibernate") {
        if (has_bin("systemctl")) {
            spawn_detached({"systemctl", "hibernate"});
        }
    } else if (id == "reboot") {
        if (has_bin("systemctl")) {
            spawn_detached({"systemctl", "reboot"});
        }
    } else if (id == "shutdown") {
        if (has_bin("systemctl")) {
            spawn_detached({"systemctl", "poweroff"});
        }
    }
}

struct RuntimePowerConfig {
    int cooldown_seconds = 15;
    std::string default_action = "lock";
};

RuntimePowerConfig load_runtime_power_config(const fs::path& app_dir) {
    RuntimePowerConfig out;
    std::vector<fs::path> candidates;
    candidates.push_back(app_dir / "../../.config/hypr/runtime-config.json");
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
        candidates.push_back(fs::path(xdg) / "hypr/runtime-config.json");
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        candidates.push_back(fs::path(home) / ".config/hypr/runtime-config.json");
    }

    for (const auto& path : candidates) {
        std::error_code ec;
        if (!fs::is_regular_file(path, ec)) {
            continue;
        }
        std::ifstream in(path);
        if (!in) {
            continue;
        }
        Json::Value root;
        Json::CharReaderBuilder builder;
        std::string errs;
        if (!Json::parseFromStream(builder, in, &root, &errs)) {
            continue;
        }
        if (root.isObject() && root.isMember("power_menu") && root["power_menu"].isObject()) {
            const Json::Value& pm = root["power_menu"];
            if (pm.isMember("cooldown_seconds") && pm["cooldown_seconds"].isInt()) {
                out.cooldown_seconds = std::max(1, pm["cooldown_seconds"].asInt());
            }
            if (pm.isMember("default_action") && pm["default_action"].isString()) {
                out.default_action = pm["default_action"].asString();
                std::transform(
                    out.default_action.begin(),
                    out.default_action.end(),
                    out.default_action.begin(),
                    [](unsigned char c) { return static_cast<char>(std::tolower(c)); }
                );
            }
        }
        break;
    }
    return out;
}

struct AppState {
    GtkApplication* app = nullptr;
    GtkWidget* window = nullptr;
    std::array<GtkWidget*, kActions.size()> buttons{};
    GtkWidget* badge_label = nullptr;
    GtkWidget* footer_timer_label = nullptr;
    fs::path css_path;
    int remaining = 15;
    std::size_t selected_idx = 0;
    guint timer_id = 0;
    guint sigterm_id = 0;
    guint sigint_id = 0;
    bool done = false;
};

void update_selection(AppState* st, std::ptrdiff_t new_idx) {
    const auto n = static_cast<std::ptrdiff_t>(kActions.size());
    std::ptrdiff_t wrapped = new_idx % n;
    if (wrapped < 0) {
        wrapped += n;
    }
    st->selected_idx = static_cast<std::size_t>(wrapped);
    for (std::size_t i = 0; i < kActions.size(); ++i) {
        if (!st->buttons[i]) {
            continue;
        }
        if (i == st->selected_idx) {
            gtk_widget_add_css_class(st->buttons[i], "selected");
        } else {
            gtk_widget_remove_css_class(st->buttons[i], "selected");
        }
    }
}

void stop_sources(AppState* st) {
    if (st->timer_id != 0) {
        g_source_remove(st->timer_id);
        st->timer_id = 0;
    }
    if (st->sigterm_id != 0) {
        g_source_remove(st->sigterm_id);
        st->sigterm_id = 0;
    }
    if (st->sigint_id != 0) {
        g_source_remove(st->sigint_id);
        st->sigint_id = 0;
    }
}

void cancel_and_quit(AppState* st) {
    if (st->done) {
        return;
    }
    st->done = true;
    stop_sources(st);
    clear_pid();
    g_application_quit(G_APPLICATION(st->app));
}

void execute_and_quit(AppState* st, const std::string& action_id) {
    if (st->done) {
        return;
    }
    st->done = true;
    stop_sources(st);
    clear_pid();
    g_application_quit(G_APPLICATION(st->app));
    run_power_action(action_id);
}

gboolean on_tick(gpointer user_data) {
    try {
        auto* st = static_cast<AppState*>(user_data);
        if (st->done) {
            st->timer_id = 0;
            return G_SOURCE_REMOVE;
        }
        st->remaining -= 1;
        if (st->remaining <= 0) {
            st->timer_id = 0;
            execute_and_quit(st, kActions[st->selected_idx].id);
            return G_SOURCE_REMOVE;
        }
        if (st->badge_label) {
            std::string btxt = std::to_string(st->remaining) + "s";
            gtk_label_set_text(GTK_LABEL(st->badge_label), btxt.c_str());
        }
        if (st->footer_timer_label) {
            std::string ftxt = std::string("\U000F051B Auto-run in ") + std::to_string(st->remaining) + "s";
            gtk_label_set_text(GTK_LABEL(st->footer_timer_label), ftxt.c_str());
        }
        return G_SOURCE_CONTINUE;
    } catch (const std::exception&) {
        return G_SOURCE_REMOVE;
    }
}

gboolean on_signal(gpointer user_data) {
    try {
        auto* st = static_cast<AppState*>(user_data);
        cancel_and_quit(st);
    } catch (const std::exception&) {
    }
    return G_SOURCE_REMOVE;
}

void on_close_clicked(GtkButton*, gpointer user_data) {
    try {
        cancel_and_quit(static_cast<AppState*>(user_data));
    } catch (const std::exception&) {
    }
}

gboolean on_close_request(GtkWindow*, gpointer user_data) {
    try {
        cancel_and_quit(static_cast<AppState*>(user_data));
    } catch (const std::exception&) {
    }
    return TRUE;
}

struct TileClickData {
    AppState* state;
    std::size_t idx;
};

void on_tile_clicked(GtkButton*, gpointer user_data) {
    try {
        auto* d = static_cast<TileClickData*>(user_data);
        execute_and_quit(d->state, kActions[d->idx].id);
    } catch (const std::exception&) {
    }
}

void on_tile_hover(GtkEventControllerMotion*, double, double, gpointer user_data) {
    try {
        auto* d = static_cast<TileClickData*>(user_data);
        update_selection(d->state, static_cast<std::ptrdiff_t>(d->idx));
    } catch (const std::exception&) {
    }
}

gboolean on_key_pressed(
    GtkEventControllerKey*,
    guint keyval,
    guint,
    GdkModifierType state,
    gpointer user_data
) {
    try {
        auto* st = static_cast<AppState*>(user_data);
        const bool super_held = (state & GDK_SUPER_MASK) != 0;
        const bool ctrl_held = (state & GDK_CONTROL_MASK) != 0;
        const bool alt_held = (state & GDK_ALT_MASK) != 0;

        if (keyval == GDK_KEY_Escape || (super_held && (keyval == GDK_KEY_c || keyval == GDK_KEY_C))) {
            cancel_and_quit(st);
            return TRUE;
        }
        if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
            execute_and_quit(st, kActions[st->selected_idx].id);
            return TRUE;
        }
        if (keyval == GDK_KEY_Left) {
            update_selection(st, static_cast<std::ptrdiff_t>(st->selected_idx) - 1);
            return TRUE;
        }
        if (keyval == GDK_KEY_Right || keyval == GDK_KEY_Tab) {
            update_selection(st, static_cast<std::ptrdiff_t>(st->selected_idx) + 1);
            return TRUE;
        }
        if (keyval == GDK_KEY_Up) {
            update_selection(st, static_cast<std::ptrdiff_t>(st->selected_idx) - 3);
            return TRUE;
        }
        if (keyval == GDK_KEY_Down) {
            update_selection(st, static_cast<std::ptrdiff_t>(st->selected_idx) + 3);
            return TRUE;
        }

        if (!super_held && !ctrl_held && !alt_held) {
            const gunichar uc = gdk_keyval_to_unicode(keyval);
            if (uc > 0 && uc < 128) {
                const char low = static_cast<char>(std::tolower(static_cast<unsigned char>(uc)));
                for (const auto& spec : kActions) {
                    if (std::tolower(static_cast<unsigned char>(spec.key[0])) == low) {
                        execute_and_quit(st, spec.id);
                        return TRUE;
                    }
                }
            }
        }
    } catch (const std::exception&) {
    }
    return FALSE;
}

void load_css(const fs::path& css_path) {
    std::error_code ec;
    if (!fs::is_regular_file(css_path, ec)) {
        return;
    }
    GtkCssProvider* provider = gtk_css_provider_new();
    gtk_css_provider_load_from_path(provider, css_path.c_str());
    GdkDisplay* display = gdk_display_get_default();
    if (display) {
        gtk_style_context_add_provider_for_display(
            display, GTK_STYLE_PROVIDER(provider), GTK_STYLE_PROVIDER_PRIORITY_USER
        );
    }
    g_object_unref(provider);
}

void on_activate(GtkApplication* app, gpointer user_data) {
    try {
        auto* st = static_cast<AppState*>(user_data);
        if (st->window) {
            gtk_window_present(GTK_WINDOW(st->window));
            return;
        }

        write_pid();
        load_css(st->css_path);

        GtkWidget* win = gtk_application_window_new(app);
        gtk_window_set_title(GTK_WINDOW(win), "Power Menu");
        gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
        gtk_window_set_resizable(GTK_WINDOW(win), FALSE);
        gtk_widget_add_css_class(win, "pm-window");

        if (gtk_layer_is_supported()) {
            gtk_layer_init_for_window(GTK_WINDOW(win));
            gtk_layer_set_layer(GTK_WINDOW(win), GTK_LAYER_SHELL_LAYER_OVERLAY);
            gtk_layer_set_namespace(GTK_WINDOW(win), "hypr-powermenu");
            gtk_layer_set_keyboard_mode(GTK_WINDOW(win), GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);
        }

        GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_add_css_class(card, "pm-card");

        GtkWidget* header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_add_css_class(header, "pm-header-wrap");

        GtkWidget* title = gtk_label_new("\U000F0425  POWER MENU");
        gtk_widget_add_css_class(title, "pm-header-title");
        gtk_widget_set_halign(title, GTK_ALIGN_START);
        gtk_widget_set_valign(title, GTK_ALIGN_CENTER);
        gtk_widget_set_hexpand(title, TRUE);

        std::string badge_txt = std::to_string(st->remaining) + "s";
        GtkWidget* badge = gtk_label_new(badge_txt.c_str());
        gtk_widget_add_css_class(badge, "pm-countdown-badge");
        gtk_widget_set_halign(badge, GTK_ALIGN_END);
        gtk_widget_set_valign(badge, GTK_ALIGN_CENTER);
        st->badge_label = badge;

        GtkWidget* close_btn = gtk_button_new_with_label("\U000F0156");
        gtk_widget_add_css_class(close_btn, "pm-close");
        gtk_widget_set_valign(close_btn, GTK_ALIGN_CENTER);
        gtk_widget_set_tooltip_text(close_btn, "Close (Super+C / Esc)");
        g_signal_connect(close_btn, "clicked", G_CALLBACK(on_close_clicked), st);

        gtk_box_append(GTK_BOX(header), title);
        gtk_box_append(GTK_BOX(header), badge);
        gtk_box_append(GTK_BOX(header), close_btn);
        gtk_box_append(GTK_BOX(card), header);

        GtkWidget* grid = gtk_grid_new();
        gtk_widget_add_css_class(grid, "pm-grid");
        gtk_grid_set_row_spacing(GTK_GRID(grid), 14);
        gtk_grid_set_column_spacing(GTK_GRID(grid), 14);
        gtk_grid_set_row_homogeneous(GTK_GRID(grid), TRUE);
        gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);

        for (std::size_t i = 0; i < kActions.size(); ++i) {
            const auto& spec = kActions[i];
            GtkWidget* btn = gtk_button_new();
            gtk_widget_add_css_class(btn, "pm-tile");
            if (spec.danger) {
                gtk_widget_add_css_class(btn, "danger");
            }
            if (i == st->selected_idx) {
                gtk_widget_add_css_class(btn, "selected");
            }
            gtk_widget_set_can_focus(btn, TRUE);

            GtkWidget* overlay = gtk_overlay_new();
            GtkWidget* center_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
            gtk_widget_set_valign(center_box, GTK_ALIGN_CENTER);
            gtk_widget_set_halign(center_box, GTK_ALIGN_CENTER);

            GtkWidget* icon_lbl = gtk_label_new(spec.icon);
            gtk_widget_add_css_class(icon_lbl, "pm-icon");
            GtkWidget* text_lbl = gtk_label_new(spec.label);
            gtk_widget_add_css_class(text_lbl, "pm-label");
            gtk_box_append(GTK_BOX(center_box), icon_lbl);
            gtk_box_append(GTK_BOX(center_box), text_lbl);
            gtk_overlay_set_child(GTK_OVERLAY(overlay), center_box);

            GtkWidget* keycap = gtk_label_new(spec.key);
            gtk_widget_add_css_class(keycap, "pm-keycap");
            gtk_widget_set_halign(keycap, GTK_ALIGN_END);
            gtk_widget_set_valign(keycap, GTK_ALIGN_START);
            gtk_overlay_add_overlay(GTK_OVERLAY(overlay), keycap);

            gtk_button_set_child(GTK_BUTTON(btn), overlay);

            auto* click_data = new TileClickData{st, i};
            g_object_set_data_full(
                G_OBJECT(btn),
                "tile-click-data",
                click_data,
                [](gpointer p) { delete static_cast<TileClickData*>(p); }
            );
            GtkEventController* hover = gtk_event_controller_motion_new();
            g_signal_connect(hover, "enter", G_CALLBACK(on_tile_hover), click_data);
            gtk_widget_add_controller(btn, hover);
            g_signal_connect(btn, "clicked", G_CALLBACK(on_tile_clicked), click_data);

            st->buttons[i] = btn;
            gtk_grid_attach(GTK_GRID(grid), btn, static_cast<int>(i % 3), static_cast<int>(i / 3), 1, 1);
        }
        gtk_box_append(GTK_BOX(card), grid);

        GtkWidget* footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_add_css_class(footer, "pm-footer");

        GtkWidget* key_lbl = gtk_label_new("Super+C");
        gtk_widget_add_css_class(key_lbl, "pm-footer-key");
        GtkWidget* close_lbl = gtk_label_new("Close");
        gtk_widget_add_css_class(close_lbl, "pm-footer-muted");
        gtk_widget_set_hexpand(close_lbl, TRUE);
        gtk_widget_set_halign(close_lbl, GTK_ALIGN_START);

        std::string ftxt = std::string("\U000F051B Auto-run in ") + std::to_string(st->remaining) + "s";
        GtkWidget* timer_lbl = gtk_label_new(ftxt.c_str());
        gtk_widget_add_css_class(timer_lbl, "pm-footer-muted");
        st->footer_timer_label = timer_lbl;

        gtk_box_append(GTK_BOX(footer), key_lbl);
        gtk_box_append(GTK_BOX(footer), close_lbl);
        gtk_box_append(GTK_BOX(footer), timer_lbl);
        gtk_box_append(GTK_BOX(card), footer);

        gtk_window_set_child(GTK_WINDOW(win), card);

        GtkEventController* key_ctrl = gtk_event_controller_key_new();
        g_signal_connect(key_ctrl, "key-pressed", G_CALLBACK(on_key_pressed), st);
        gtk_widget_add_controller(win, key_ctrl);
        g_signal_connect(win, "close-request", G_CALLBACK(on_close_request), st);

        st->sigterm_id = g_unix_signal_add(SIGTERM, on_signal, st);
        st->sigint_id = g_unix_signal_add(SIGINT, on_signal, st);

        st->window = win;
        gtk_window_present(GTK_WINDOW(win));
        st->timer_id = g_timeout_add_seconds(1, on_tick, st);
    } catch (const std::exception& exc) {
        std::cerr << "ERROR: powermenu activate failed: " << exc.what() << '\n';
    }
}

}  // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            std::cout << "Usage: hypr-powermenu [--help]\n";
            return 0;
        }
    }

    const fs::path app_dir = exe_dir();
    const RuntimePowerConfig pm_cfg = load_runtime_power_config(app_dir);

    AppState state;
    state.css_path = app_dir / "powermenu.css";
    state.remaining = pm_cfg.cooldown_seconds;
    for (std::size_t i = 0; i < kActions.size(); ++i) {
        if (pm_cfg.default_action == kActions[i].id) {
            state.selected_idx = i;
            break;
        }
    }

    GtkApplication* app = gtk_application_new("org.enkush.powermenu", G_APPLICATION_DEFAULT_FLAGS);
    state.app = app;
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), &state);
    const int status = g_application_run(G_APPLICATION(app), 0, nullptr);
    stop_sources(&state);
    clear_pid();
    g_object_unref(app);
    return status;
}
