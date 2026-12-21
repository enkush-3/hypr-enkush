// Native C++ GTK4 Hypr Settings modal.
// Delegates config loading, validation, TOML persistence, rendering, and reloading
// to scripts/hypr-config.py via GSubprocess (argv only) so engine/ stays single-source.

#include <gtk/gtk.h>
#include <json/json.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <exception>
#include <filesystem>
#include <functional>
#include <iostream>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct NavTab {
    const char* id;
    const char* icon;
    const char* label;
    const char* section;
};

constexpr std::array<NavTab, 6> kNavTabs = {{
    {"colors", "\U000F03D8", "Colors & Theme", "theme"},
    {"typography", "Aa", "Typography", "typography"},
    {"blur", "\U000F058C", "Blur & Effects", "appearance"},
    {"keybinds", "\U000F030C", "Keybindings", "keybinds"},
    {"icons", "\U000F003B", "App Icons", "icons"},
    {"modules", "\U000F0493", "Modules", "power_menu"},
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

std::string trim_copy(const std::string& s) {
    std::size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    std::size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

std::string nice_key_label(const std::string& key) {
    std::string out = key;
    bool cap = true;
    for (char& ch : out) {
        if (ch == '_') {
            ch = ' ';
            cap = true;
        } else if (cap) {
            ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            cap = false;
        }
    }
    return out;
}

std::string json_to_string(const Json::Value& v) {
    Json::StreamWriterBuilder writer;
    writer["indentation"] = "";
    return Json::writeString(writer, v);
}

bool parse_json(const std::string& raw, Json::Value& out, std::string& err_msg) {
    Json::CharReaderBuilder builder;
    std::istringstream iss(raw);
    return Json::parseFromStream(builder, iss, &out, &err_msg);
}

std::string last_nonempty_line(const std::string& s) {
    std::string last;
    std::size_t start = 0;
    while (start <= s.size()) {
        std::size_t nl = s.find('\n', start);
        std::string ln = (nl == std::string::npos) ? s.substr(start) : s.substr(start, nl - start);
        std::string t = trim_copy(ln);
        if (!t.empty()) {
            last = t;
        }
        if (nl == std::string::npos) {
            break;
        }
        start = nl + 1;
    }
    return last;
}

bool has_bin(const char* name) {
    char* found = g_find_program_in_path(name);
    if (!found) {
        return false;
    }
    g_free(found);
    return true;
}

struct CmdResult {
    int rc = 1;
    std::string out;
    std::string err;
};

struct CommState {
    GMainLoop* loop = nullptr;
    GSubprocess* proc = nullptr;
    GCancellable* cancel = nullptr;
    bool timed_out = false;
    std::string out;
    std::string err;
};

void on_comm_done(GObject* source, GAsyncResult* res, gpointer user_data) {
    auto* cs = static_cast<CommState*>(user_data);
    char* stdout_buf = nullptr;
    char* stderr_buf = nullptr;
    GError* gerr = nullptr;
    g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), res, &stdout_buf, &stderr_buf, &gerr);
    if (stdout_buf) {
        cs->out = stdout_buf;
        g_free(stdout_buf);
    }
    if (stderr_buf) {
        cs->err = stderr_buf;
        g_free(stderr_buf);
    }
    if (gerr) {
        if (cs->err.empty() && !cs->timed_out) {
            cs->err = gerr->message;
        }
        g_error_free(gerr);
    }
    if (cs->loop) {
        g_main_loop_quit(cs->loop);
    }
}

gboolean on_comm_timeout(gpointer user_data) {
    auto* cs = static_cast<CommState*>(user_data);
    cs->timed_out = true;
    if (cs->cancel) {
        g_cancellable_cancel(cs->cancel);
    }
    if (cs->proc) {
        g_subprocess_force_exit(cs->proc);
    }
    return G_SOURCE_REMOVE;
}

CmdResult run_subprocess(
    const std::vector<std::string>& args,
    const std::string& stdin_data = "",
    int timeout_ms = 15000
) {
    if (args.empty() || !has_bin(args[0].c_str())) {
        return {127, "", "Command not found: " + (args.empty() ? std::string() : args[0])};
    }
    std::vector<const char*> argv;
    argv.reserve(args.size() + 1);
    for (const auto& a : args) {
        argv.push_back(a.c_str());
    }
    argv.push_back(nullptr);

    int flag_bits = G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE;
    if (!stdin_data.empty()) {
        flag_bits |= G_SUBPROCESS_FLAGS_STDIN_PIPE;
    }
    GError* err = nullptr;
    GSubprocess* proc = g_subprocess_newv(argv.data(), static_cast<GSubprocessFlags>(flag_bits), &err);
    if (!proc) {
        std::string msg = err ? err->message : "Failed to spawn process";
        if (err) {
            g_error_free(err);
        }
        return {1, "", msg};
    }

    GCancellable* cancel = g_cancellable_new();
    GMainContext* ctx = g_main_context_new();
    g_main_context_push_thread_default(ctx);
    GMainLoop* loop = g_main_loop_new(ctx, FALSE);

    CommState cs;
    cs.loop = loop;
    cs.proc = proc;
    cs.cancel = cancel;

    GSource* timer = g_timeout_source_new(static_cast<guint>(std::max(100, timeout_ms)));
    g_source_set_callback(timer, on_comm_timeout, &cs, nullptr);
    g_source_attach(timer, ctx);

    g_subprocess_communicate_utf8_async(
        proc,
        stdin_data.empty() ? nullptr : stdin_data.c_str(),
        cancel,
        on_comm_done,
        &cs
    );
    g_main_loop_run(loop);

    g_source_destroy(timer);
    g_source_unref(timer);
    g_main_loop_unref(loop);
    g_main_context_pop_thread_default(ctx);
    g_main_context_unref(ctx);

    int rc = 1;
    if (cs.timed_out) {
        rc = 124;
        cs.err = "Timed out after " + std::to_string(timeout_ms / 1000) + "s";
    } else if (g_subprocess_get_successful(proc)) {
        rc = 0;
    } else if (g_subprocess_get_if_exited(proc)) {
        rc = g_subprocess_get_exit_status(proc);
    }
    g_object_unref(cancel);
    g_object_unref(proc);
    return {rc, std::move(cs.out), std::move(cs.err)};
}

std::vector<std::string> list_installed_fonts() {
    std::set<std::string> fams = {
        "JetBrainsMono Nerd Font",
        "Noto Sans",
        "Inter",
        "DejaVu Sans",
        "monospace",
    };
    if (has_bin("fc-list")) {
        CmdResult r = run_subprocess({"fc-list", ":", "family"}, "", 4000);
        if (r.rc == 0) {
            std::size_t start = 0;
            while (start <= r.out.size()) {
                std::size_t nl = r.out.find('\n', start);
                std::string line = (nl == std::string::npos) ? r.out.substr(start) : r.out.substr(start, nl - start);
                std::size_t p = 0;
                while (p <= line.size()) {
                    std::size_t comma = line.find(',', p);
                    std::string part = trim_copy(
                        comma == std::string::npos ? line.substr(p) : line.substr(p, comma - p)
                    );
                    if (!part.empty()) {
                        fams.insert(part);
                    }
                    if (comma == std::string::npos) {
                        break;
                    }
                    p = comma + 1;
                }
                if (nl == std::string::npos) {
                    break;
                }
                start = nl + 1;
            }
        }
    }
    return {fams.begin(), fams.end()};
}

struct AppState {
    fs::path repo_root;
    fs::path cli_path;
    fs::path css_path;
    Json::Value cfg{Json::objectValue};
    Json::Value presets{Json::arrayValue};
    std::vector<std::string> power_actions;
    std::vector<std::string> installed_fonts;

    GtkApplication* app = nullptr;
    GtkWidget* window = nullptr;
    GtkCssProvider* css_provider = nullptr;
    GtkCssProvider* swatch_provider = nullptr;
    GtkWidget* stack = nullptr;
    GtkWidget* status_label = nullptr;
    GtkWidget* reset_btn = nullptr;
    GtkWidget* sec_reset_btn = nullptr;
    GtkWidget* apply_btn = nullptr;
    GtkWidget* custom_hex_entry = nullptr;
    GtkWidget* override_box = nullptr;

    std::vector<std::pair<std::string, GtkWidget*>> nav_buttons;
    std::vector<std::pair<std::string, GtkWidget*>> swatch_buttons;
    std::vector<std::pair<std::string, GtkWidget*>> mode_buttons;
    std::string active_tab = "colors";
    bool busy = false;
    bool done = false;

    std::mutex workers_mu;
    std::vector<std::thread> workers;

    void spawn_worker(std::function<void()> fn) {
        std::lock_guard<std::mutex> lock(workers_mu);
        workers.emplace_back(std::move(fn));
    }

    void join_workers() {
        std::vector<std::thread> to_join;
        {
            std::lock_guard<std::mutex> lock(workers_mu);
            to_join.swap(workers);
        }
        for (auto& t : to_join) {
            if (t.joinable()) {
                t.join();
            }
        }
    }
};

void reload_css(AppState* st) {
    std::error_code ec;
    if (!fs::is_regular_file(st->css_path, ec)) {
        return;
    }
    if (!st->css_provider) {
        st->css_provider = gtk_css_provider_new();
        GdkDisplay* display = gdk_display_get_default();
        if (display) {
            gtk_style_context_add_provider_for_display(
                display, GTK_STYLE_PROVIDER(st->css_provider), GTK_STYLE_PROVIDER_PRIORITY_USER
            );
        }
    }
    gtk_css_provider_load_from_path(st->css_provider, st->css_path.c_str());
}

void install_swatch_css(AppState* st) {
    if (!st->presets.isArray() || st->presets.empty()) {
        return;
    }
    std::string css;
    for (Json::ArrayIndex i = 0; i < st->presets.size(); ++i) {
        const auto& item = st->presets[i];
        std::string color = item.get("primary", "#7C3AED").asString();
        css += "window.hs-window button.hs-swatch-idx-" + std::to_string(i) +
               " { background-color: " + color + "; background-image: none; }\n";
    }
    if (!st->swatch_provider) {
        st->swatch_provider = gtk_css_provider_new();
        GdkDisplay* display = gdk_display_get_default();
        if (display) {
            gtk_style_context_add_provider_for_display(
                display, GTK_STYLE_PROVIDER(st->swatch_provider), GTK_STYLE_PROVIDER_PRIORITY_USER + 1
            );
        }
    }
    gtk_css_provider_load_from_string(st->swatch_provider, css.c_str());
}

void set_status(AppState* st, const std::string& message, bool error = false) {
    if (!st->status_label) {
        return;
    }
    gtk_label_set_text(GTK_LABEL(st->status_label), message.c_str());
    gtk_widget_remove_css_class(st->status_label, "hs-status-ok");
    gtk_widget_remove_css_class(st->status_label, "hs-status-err");
    gtk_widget_add_css_class(st->status_label, error ? "hs-status-err" : "hs-status-ok");
}

void set_busy(AppState* st, bool busy) {
    st->busy = busy;
    if (st->reset_btn) {
        gtk_widget_set_sensitive(st->reset_btn, busy ? FALSE : TRUE);
    }
    if (st->sec_reset_btn) {
        gtk_widget_set_sensitive(st->sec_reset_btn, busy ? FALSE : TRUE);
    }
    if (st->apply_btn) {
        gtk_widget_set_sensitive(st->apply_btn, busy ? FALSE : TRUE);
    }
}

void switch_tab(AppState* st, const std::string& tab_id) {
    st->active_tab = tab_id;
    if (st->stack) {
        gtk_stack_set_visible_child_name(GTK_STACK(st->stack), tab_id.c_str());
    }
    for (const auto& [tid, btn] : st->nav_buttons) {
        if (tid == tab_id) {
            gtk_widget_add_css_class(btn, "active");
        } else {
            gtk_widget_remove_css_class(btn, "active");
        }
    }
}

GtkWidget* make_card(const char* title, const char* subtitle = nullptr) {
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_add_css_class(box, "hs-card");
    GtkWidget* t_lbl = gtk_label_new(title);
    gtk_widget_add_css_class(t_lbl, "hs-card-title");
    gtk_widget_set_halign(t_lbl, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(box), t_lbl);
    if (subtitle && *subtitle) {
        GtkWidget* s_lbl = gtk_label_new(subtitle);
        gtk_widget_add_css_class(s_lbl, "hs-muted");
        gtk_widget_set_halign(s_lbl, GTK_ALIGN_START);
        gtk_box_append(GTK_BOX(box), s_lbl);
    }
    return box;
}

GtkWidget* labeled_row(const std::string& label_text, GtkWidget* widget) {
    GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget* lbl = gtk_label_new(label_text.c_str());
    gtk_widget_set_hexpand(lbl, TRUE);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(row), lbl);
    gtk_box_append(GTK_BOX(row), widget);
    return row;
}

void sync_swatches(AppState* st) {
    std::string active = st->cfg["theme"]["primary_preset"].asString();
    bool has_custom = !trim_copy(st->cfg["theme"]["custom_primary_hex"].asString()).empty();
    for (const auto& [name, btn] : st->swatch_buttons) {
        if (!has_custom && name == active) {
            gtk_widget_add_css_class(btn, "selected");
            gtk_button_set_label(GTK_BUTTON(btn), "\uF00C");
        } else {
            gtk_widget_remove_css_class(btn, "selected");
            gtk_button_set_label(GTK_BUTTON(btn), "");
        }
    }
}

void sync_mode_buttons(AppState* st) {
    std::string cur = st->cfg["theme"]["mode"].asString();
    std::transform(cur.begin(), cur.end(), cur.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    for (const auto& [m, btn] : st->mode_buttons) {
        if (m == cur) {
            gtk_widget_add_css_class(btn, "active");
        } else {
            gtk_widget_remove_css_class(btn, "active");
        }
    }
}

void attach_entry_binding(GtkWidget* entry, AppState* st, const char* section, std::string key) {
    struct Bind {
        AppState* st;
        const char* section;
        std::string key;
    };
    auto* b = new Bind{st, section, std::move(key)};
    g_signal_connect_data(
        entry,
        "changed",
        G_CALLBACK(+[](GtkEditable* ed, gpointer d) {
            try {
                auto* b = static_cast<Bind*>(d);
                const char* txt = gtk_editable_get_text(ed);
                b->st->cfg[b->section][b->key] = trim_copy(txt ? txt : "");
            } catch (const std::exception&) {
            }
        }),
        b,
        [](gpointer d, GClosure*) { delete static_cast<Bind*>(d); },
        G_CONNECT_DEFAULT
    );
}

void attach_switch_binding(GtkWidget* sw, AppState* st, const char* section, const char* key) {
    struct Bind {
        AppState* st;
        const char* section;
        const char* key;
    };
    auto* b = new Bind{st, section, key};
    g_signal_connect_data(
        sw,
        "notify::active",
        G_CALLBACK(+[](GObject* obj, GParamSpec*, gpointer d) {
            try {
                auto* b = static_cast<Bind*>(d);
                b->st->cfg[b->section][b->key] = gtk_switch_get_active(GTK_SWITCH(obj)) ? true : false;
            } catch (const std::exception&) {
            }
        }),
        b,
        [](gpointer d, GClosure*) { delete static_cast<Bind*>(d); },
        G_CONNECT_DEFAULT
    );
}

void attach_spin_int_binding(
    GtkWidget* spin,
    AppState* st,
    const char* section,
    const char* key,
    GtkWidget* preview = nullptr
) {
    struct Bind {
        AppState* st;
        const char* section;
        const char* key;
        GtkWidget* preview;
    };
    auto* b = new Bind{st, section, key, preview};
    g_signal_connect_data(
        spin,
        "value-changed",
        G_CALLBACK(+[](GtkSpinButton* sp, gpointer d) {
            try {
                auto* b = static_cast<Bind*>(d);
                b->st->cfg[b->section][b->key] = static_cast<int>(gtk_spin_button_get_value(sp));
                if (b->preview) {
                    std::string fam = b->st->cfg["typography"]["font_family"].asString();
                    int sz = b->st->cfg["typography"]["ui_font_size"].asInt();
                    std::string desc_s = fam + " " + std::to_string(sz);
                    PangoFontDescription* desc = pango_font_description_from_string(desc_s.c_str());
                    PangoAttrList* attrs = pango_attr_list_new();
                    pango_attr_list_insert(attrs, pango_attr_font_desc_new(desc));
                    gtk_label_set_attributes(GTK_LABEL(b->preview), attrs);
                    pango_attr_list_unref(attrs);
                    pango_font_description_free(desc);
                }
            } catch (const std::exception&) {
            }
        }),
        b,
        [](gpointer d, GClosure*) { delete static_cast<Bind*>(d); },
        G_CONNECT_DEFAULT
    );
}

void attach_scale_binding(
    GtkWidget* scale,
    AppState* st,
    const char* section,
    const char* key,
    bool is_int
) {
    struct Bind {
        AppState* st;
        const char* section;
        const char* key;
        bool is_int;
    };
    auto* b = new Bind{st, section, key, is_int};
    g_signal_connect_data(
        scale,
        "value-changed",
        G_CALLBACK(+[](GtkRange* rg, gpointer d) {
            try {
                auto* b = static_cast<Bind*>(d);
                double val = gtk_range_get_value(rg);
                if (b->is_int) {
                    b->st->cfg[b->section][b->key] = static_cast<int>(std::llround(val));
                } else {
                    b->st->cfg[b->section][b->key] = std::round(val * 100.0) / 100.0;
                }
            } catch (const std::exception&) {
            }
        }),
        b,
        [](gpointer d, GClosure*) { delete static_cast<Bind*>(d); },
        G_CONNECT_DEFAULT
    );
}

void update_font_preview(AppState* st, GtkWidget* preview) {
    std::string fam = st->cfg["typography"]["font_family"].asString();
    int sz = st->cfg["typography"]["ui_font_size"].asInt();
    std::string desc_s = fam + " " + std::to_string(sz);
    PangoFontDescription* desc = pango_font_description_from_string(desc_s.c_str());
    PangoAttrList* attrs = pango_attr_list_new();
    pango_attr_list_insert(attrs, pango_attr_font_desc_new(desc));
    gtk_label_set_attributes(GTK_LABEL(preview), attrs);
    pango_attr_list_unref(attrs);
    pango_font_description_free(desc);
}

GtkWidget* build_colors_page(AppState* st) {
    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);

    GtkWidget* mode_card = make_card("Appearance Mode", "Toggle Dark or Light mode (also on Waybar next to the color icon)");
    GtkWidget* mode_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    st->mode_buttons.clear();
    struct ModeOpt {
        const char* id;
        const char* label;
    };
    const std::array<ModeOpt, 2> mode_opts = {{
        {"dark", "\U000F0594  Dark"},
        {"light", "\U000F0599  Light"},
    }};
    for (const auto& opt : mode_opts) {
        GtkWidget* mbtn = gtk_button_new_with_label(opt.label);
        gtk_widget_add_css_class(mbtn, "hs-mode-btn");
        struct ModeClick {
            AppState* st;
            const char* id;
        };
        auto* mc = new ModeClick{st, opt.id};
        g_signal_connect_data(
            mbtn,
            "clicked",
            G_CALLBACK(+[](GtkButton*, gpointer d) {
                try {
                    auto* c = static_cast<ModeClick*>(d);
                    c->st->cfg["theme"]["mode"] = c->id;
                    sync_mode_buttons(c->st);
                    set_status(c->st, std::string("Selected ") + c->id + " mode (click Apply)");
                } catch (const std::exception&) {
                }
            }),
            mc,
            [](gpointer d, GClosure*) { delete static_cast<ModeClick*>(d); },
            G_CONNECT_DEFAULT
        );
        st->mode_buttons.emplace_back(opt.id, mbtn);
        gtk_box_append(GTK_BOX(mode_box), mbtn);
    }
    gtk_box_append(GTK_BOX(mode_card), labeled_row("Mode", mode_box));
    sync_mode_buttons(st);

    GtkWidget* sync_sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(sync_sw), st->cfg["theme"].get("sync_gtk_apps", true).asBool() ? TRUE : FALSE);
    attach_switch_binding(sync_sw, st, "theme", "sync_gtk_apps");
    gtk_box_append(GTK_BOX(mode_card), labeled_row("Sync GTK / Browser apps", sync_sw));
    gtk_box_append(GTK_BOX(page), mode_card);

    GtkWidget* card = make_card("Primary Color", "Select system-wide accent preset");
    GtkWidget* swatch_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    st->swatch_buttons.clear();
    for (Json::ArrayIndex i = 0; i < st->presets.size(); ++i) {
        const auto& item = st->presets[i];
        std::string pname = item["name"].asString();
        std::string plabel = item["label"].asString();
        std::string phex = item["primary"].asString();
        bool is_def = item.get("is_default", false).asBool();

        GtkWidget* col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        gtk_widget_set_halign(col, GTK_ALIGN_CENTER);
        GtkWidget* badge = gtk_label_new(is_def ? "Default" : " ");
        if (is_def) {
            gtk_widget_add_css_class(badge, "hs-swatch-badge");
        }
        gtk_box_append(GTK_BOX(col), badge);

        GtkWidget* btn = gtk_button_new();
        gtk_widget_add_css_class(btn, "hs-swatch");
        std::string cls = "hs-swatch-idx-" + std::to_string(i);
        gtk_widget_add_css_class(btn, cls.c_str());
        std::string tip = plabel + " (" + phex + ")";
        gtk_widget_set_tooltip_text(btn, tip.c_str());

        struct SwatchClick {
            AppState* st;
            std::string name;
        };
        auto* sc = new SwatchClick{st, pname};
        g_signal_connect_data(
            btn,
            "clicked",
            G_CALLBACK(+[](GtkButton*, gpointer d) {
                try {
                    auto* c = static_cast<SwatchClick*>(d);
                    c->st->cfg["theme"]["primary_preset"] = c->name;
                    c->st->cfg["theme"]["custom_primary_hex"] = "";
                    if (c->st->custom_hex_entry) {
                        gtk_editable_set_text(GTK_EDITABLE(c->st->custom_hex_entry), "");
                    }
                    sync_swatches(c->st);
                    set_status(c->st, "Selected preset: " + c->name + " (click Apply)");
                } catch (const std::exception&) {
                }
            }),
            sc,
            [](gpointer d, GClosure*) { delete static_cast<SwatchClick*>(d); },
            G_CONNECT_DEFAULT
        );

        st->swatch_buttons.emplace_back(pname, btn);
        gtk_box_append(GTK_BOX(col), btn);
        gtk_box_append(GTK_BOX(swatch_row), col);
    }
    gtk_box_append(GTK_BOX(card), swatch_row);
    sync_swatches(st);

    GtkWidget* custom_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(custom_entry), "#7C3AED (optional override)");
    gtk_editable_set_text(GTK_EDITABLE(custom_entry), st->cfg["theme"]["custom_primary_hex"].asString().c_str());
    g_signal_connect_data(
        custom_entry,
        "changed",
        G_CALLBACK(+[](GtkEditable* ed, gpointer d) {
            try {
                auto* s = static_cast<AppState*>(d);
                const char* txt = gtk_editable_get_text(ed);
                s->cfg["theme"]["custom_primary_hex"] = trim_copy(txt ? txt : "");
                sync_swatches(s);
            } catch (const std::exception&) {
            }
        }),
        st,
        nullptr,
        G_CONNECT_DEFAULT
    );
    st->custom_hex_entry = custom_entry;
    gtk_box_append(GTK_BOX(card), labeled_row("Custom Primary Hex", custom_entry));
    gtk_box_append(GTK_BOX(page), card);

    GtkWidget* op_card = make_card("Surface Opacity", "Controls translucent modals and top bar");
    GtkWidget* modal_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.4, 1.0, 0.02);
    gtk_widget_set_hexpand(modal_scale, TRUE);
    gtk_scale_set_draw_value(GTK_SCALE(modal_scale), TRUE);
    gtk_range_set_value(GTK_RANGE(modal_scale), st->cfg["appearance"]["modal_opacity"].asDouble());
    attach_scale_binding(modal_scale, st, "appearance", "modal_opacity", false);
    gtk_box_append(GTK_BOX(op_card), labeled_row("Modal Opacity", modal_scale));

    GtkWidget* bar_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.4, 1.0, 0.02);
    gtk_widget_set_hexpand(bar_scale, TRUE);
    gtk_scale_set_draw_value(GTK_SCALE(bar_scale), TRUE);
    gtk_range_set_value(GTK_RANGE(bar_scale), st->cfg["appearance"]["bar_opacity"].asDouble());
    attach_scale_binding(bar_scale, st, "appearance", "bar_opacity", false);
    gtk_box_append(GTK_BOX(op_card), labeled_row("Waybar Opacity", bar_scale));
    gtk_box_append(GTK_BOX(page), op_card);

    return page;
}

GtkWidget* build_typography_page(AppState* st) {
    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    GtkWidget* card = make_card("Typography", "Font family and sizing across bar, UI, and lock screen");

    std::vector<std::string> fonts = st->installed_fonts;
    std::string cur_font = st->cfg["typography"]["font_family"].asString();
    auto it = std::find(fonts.begin(), fonts.end(), cur_font);
    guint sel_idx = 0;
    if (it == fonts.end()) {
        fonts.insert(fonts.begin(), cur_font);
    } else {
        sel_idx = static_cast<guint>(std::distance(fonts.begin(), it));
    }

    GtkStringList* model = gtk_string_list_new(nullptr);
    for (const auto& f : fonts) {
        gtk_string_list_append(model, f.c_str());
    }
    GtkWidget* dropdown = gtk_drop_down_new(G_LIST_MODEL(model), nullptr);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(dropdown), sel_idx);

    GtkWidget* preview = gtk_label_new("The quick brown fox jumps over the lazy dog.");
    gtk_widget_add_css_class(preview, "hs-preview-box");
    gtk_widget_set_halign(preview, GTK_ALIGN_FILL);
    gtk_label_set_xalign(GTK_LABEL(preview), 0.0f);

    struct FontBind {
        AppState* st;
        std::vector<std::string> fonts;
        GtkWidget* preview;
    };
    auto* fb = new FontBind{st, fonts, preview};
    g_signal_connect_data(
        dropdown,
        "notify::selected",
        G_CALLBACK(+[](GObject* obj, GParamSpec*, gpointer d) {
            try {
                auto* b = static_cast<FontBind*>(d);
                guint idx = gtk_drop_down_get_selected(GTK_DROP_DOWN(obj));
                if (idx < b->fonts.size()) {
                    b->st->cfg["typography"]["font_family"] = b->fonts[idx];
                    update_font_preview(b->st, b->preview);
                }
            } catch (const std::exception&) {
            }
        }),
        fb,
        [](gpointer d, GClosure*) { delete static_cast<FontBind*>(d); },
        G_CONNECT_DEFAULT
    );
    gtk_box_append(GTK_BOX(card), labeled_row("Font Family", dropdown));

    GtkWidget* fb_entry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(fb_entry), st->cfg["typography"]["fallback_font"].asString().c_str());
    attach_entry_binding(fb_entry, st, "typography", "fallback_font");
    gtk_box_append(GTK_BOX(card), labeled_row("Fallback Font (Cyrillic/MN)", fb_entry));

    struct SpinSpec {
        const char* key;
        const char* label;
        double lo;
        double hi;
    };
    const std::array<SpinSpec, 3> spins = {{
        {"ui_font_size", "UI Font Size", 8.0, 24.0},
        {"bar_font_size", "Waybar Font Size", 9.0, 20.0},
        {"lock_clock_size", "Lock Clock Size", 36.0, 140.0},
    }};
    for (const auto& s : spins) {
        GtkWidget* sp = gtk_spin_button_new_with_range(s.lo, s.hi, 1.0);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(sp), st->cfg["typography"][s.key].asDouble());
        attach_spin_int_binding(sp, st, "typography", s.key, preview);
        gtk_box_append(GTK_BOX(card), labeled_row(s.label, sp));
    }

    gtk_box_append(GTK_BOX(card), preview);
    update_font_preview(st, preview);
    gtk_box_append(GTK_BOX(page), card);
    return page;
}

GtkWidget* build_blur_page(AppState* st) {
    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    const Json::Value& a = st->cfg["appearance"];

    GtkWidget* blur_card = make_card("Blur & Effects", "Tuned lightweight for hybrid Intel/NVIDIA MX450");
    GtkWidget* blur_sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(blur_sw), a["blur_enabled"].asBool() ? TRUE : FALSE);
    attach_switch_binding(blur_sw, st, "appearance", "blur_enabled");
    gtk_box_append(GTK_BOX(blur_card), labeled_row("Blur Enabled", blur_sw));

    GtkWidget* passes_sc = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 1.0, 4.0, 1.0);
    gtk_scale_set_digits(GTK_SCALE(passes_sc), 0);
    gtk_widget_set_hexpand(passes_sc, TRUE);
    gtk_scale_set_draw_value(GTK_SCALE(passes_sc), TRUE);
    gtk_range_set_value(GTK_RANGE(passes_sc), a["blur_passes"].asDouble());
    attach_scale_binding(passes_sc, st, "appearance", "blur_passes", true);
    gtk_box_append(GTK_BOX(blur_card), labeled_row("Passes (1-4)", passes_sc));

    GtkWidget* size_sc = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 1.0, 12.0, 1.0);
    gtk_scale_set_digits(GTK_SCALE(size_sc), 0);
    gtk_widget_set_hexpand(size_sc, TRUE);
    gtk_scale_set_draw_value(GTK_SCALE(size_sc), TRUE);
    gtk_range_set_value(GTK_RANGE(size_sc), a["blur_size"].asDouble());
    attach_scale_binding(size_sc, st, "appearance", "blur_size", true);
    gtk_box_append(GTK_BOX(blur_card), labeled_row("Size (1-12)", size_sc));

    GtkWidget* shadow_sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(shadow_sw), a["shadow_enabled"].asBool() ? TRUE : FALSE);
    attach_switch_binding(shadow_sw, st, "appearance", "shadow_enabled");
    gtk_box_append(GTK_BOX(blur_card), labeled_row("Shadows Enabled", shadow_sw));

    GtkWidget* anim_sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(anim_sw), a["animations_enabled"].asBool() ? TRUE : FALSE);
    attach_switch_binding(anim_sw, st, "appearance", "animations_enabled");
    gtk_box_append(GTK_BOX(blur_card), labeled_row("Animations Enabled", anim_sw));
    gtk_box_append(GTK_BOX(page), blur_card);

    GtkWidget* geom_card = make_card("Tiled Window & Modal Geometry", "Tiled defaults stay sharp (0/0/0/1); modals stay rounded");
    struct GeomSpec {
        const char* key;
        const char* label;
        double hi;
    };
    const std::array<GeomSpec, 6> geoms = {{
        {"gaps_in", "Tiled Gaps In", 40.0},
        {"gaps_out", "Tiled Gaps Out", 60.0},
        {"rounding", "Tiled Rounding", 32.0},
        {"border_size", "Tiled Border Size", 8.0},
        {"modal_rounding", "Modal Rounding", 32.0},
        {"modal_border_size", "Modal Border Size", 8.0},
    }};
    for (const auto& g : geoms) {
        GtkWidget* sp = gtk_spin_button_new_with_range(0.0, g.hi, 1.0);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(sp), a[g.key].asDouble());
        attach_spin_int_binding(sp, st, "appearance", g.key);
        gtk_box_append(GTK_BOX(geom_card), labeled_row(g.label, sp));
    }
    GtkWidget* mb_sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(mb_sw), a["modal_blur_enabled"].asBool() ? TRUE : FALSE);
    attach_switch_binding(mb_sw, st, "appearance", "modal_blur_enabled");
    gtk_box_append(GTK_BOX(geom_card), labeled_row("Modal Blur Enabled", mb_sw));
    gtk_box_append(GTK_BOX(page), geom_card);
    return page;
}

GtkWidget* build_keybinds_page(AppState* st) {
    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    GtkWidget* card = make_card(
        "Shortcuts",
        "Format: MODS, KEY (validated for zero collisions). Dark/Light mode is Waybar-icon-only."
    );
    const Json::Value& kbs = st->cfg["keybinds"];
    for (const auto& key : kbs.getMemberNames()) {
        GtkWidget* entry = gtk_entry_new();
        gtk_editable_set_text(GTK_EDITABLE(entry), kbs[key].asString().c_str());
        gtk_editable_set_width_chars(GTK_EDITABLE(entry), 22);
        attach_entry_binding(entry, st, "keybinds", key);
        gtk_box_append(GTK_BOX(card), labeled_row(nice_key_label(key), entry));
    }
    gtk_box_append(GTK_BOX(page), card);
    return page;
}

void refresh_override_rows(AppState* st) {
    if (!st->override_box) {
        return;
    }
    GtkWidget* child = gtk_widget_get_first_child(st->override_box);
    while (child) {
        GtkWidget* nxt = gtk_widget_get_next_sibling(child);
        gtk_box_remove(GTK_BOX(st->override_box), child);
        child = nxt;
    }
    const Json::Value& ov = st->cfg["icons"]["app_icon_overrides"];
    if (!ov.isObject() || ov.empty()) {
        GtkWidget* lbl = gtk_label_new("No custom overrides configured (auto-pairs Papirus-Dark / Papirus-Light).");
        gtk_widget_add_css_class(lbl, "hs-muted");
        gtk_widget_set_halign(lbl, GTK_ALIGN_START);
        gtk_box_append(GTK_BOX(st->override_box), lbl);
        return;
    }
    for (const auto& app_id : ov.getMemberNames()) {
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        std::string text = app_id + "  ->  " + ov[app_id].asString();
        GtkWidget* lbl = gtk_label_new(text.c_str());
        gtk_widget_set_hexpand(lbl, TRUE);
        gtk_widget_set_halign(lbl, GTK_ALIGN_START);

        GtkWidget* rm_btn = gtk_button_new_with_label("Remove");
        gtk_widget_add_css_class(rm_btn, "hs-btn-secondary");
        struct RmData {
            AppState* st;
            std::string app_id;
        };
        auto* rd = new RmData{st, app_id};
        g_signal_connect_data(
            rm_btn,
            "clicked",
            G_CALLBACK(+[](GtkButton*, gpointer d) {
                try {
                    auto* r = static_cast<RmData*>(d);
                    r->st->cfg["icons"]["app_icon_overrides"].removeMember(r->app_id);
                    refresh_override_rows(r->st);
                } catch (const std::exception&) {
                }
            }),
            rd,
            [](gpointer d, GClosure*) { delete static_cast<RmData*>(d); },
            G_CONNECT_DEFAULT
        );
        gtk_box_append(GTK_BOX(row), lbl);
        gtk_box_append(GTK_BOX(row), rm_btn);
        gtk_box_append(GTK_BOX(st->override_box), row);
    }
}

GtkWidget* build_icons_page(AppState* st) {
    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    GtkWidget* card = make_card(
        "App Icons (Hyprland-only)",
        "Scoped to $XDG_DATA_HOME/hyprland-enkush/applications — auto-pairs Papirus-Dark / Papirus-Light."
    );
    GtkWidget* theme_entry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(theme_entry), st->cfg["icons"]["icon_theme"].asString().c_str());
    attach_entry_binding(theme_entry, st, "icons", "icon_theme");
    gtk_box_append(GTK_BOX(card), labeled_row("Icon Theme", theme_entry));
    gtk_box_append(GTK_BOX(page), card);

    GtkWidget* ov_card = make_card("Per-App Icon Overrides", "Map .desktop ID or WM class to an icon name or absolute path");
    GtkWidget* add_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* key_e = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(key_e), "app.zen_browser.zen.desktop");
    gtk_widget_set_hexpand(key_e, TRUE);
    GtkWidget* val_e = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(val_e), "zen-browser or /path/icon.svg");
    gtk_widget_set_hexpand(val_e, TRUE);
    GtkWidget* add_btn = gtk_button_new_with_label("Add");
    gtk_widget_add_css_class(add_btn, "hs-btn-secondary");

    struct AddOvData {
        AppState* st;
        GtkWidget* key_e;
        GtkWidget* val_e;
    };
    auto* ad = new AddOvData{st, key_e, val_e};
    g_signal_connect_data(
        add_btn,
        "clicked",
        G_CALLBACK(+[](GtkButton*, gpointer d) {
            try {
                auto* a = static_cast<AddOvData*>(d);
                std::string k = trim_copy(gtk_editable_get_text(GTK_EDITABLE(a->key_e)));
                std::string v = trim_copy(gtk_editable_get_text(GTK_EDITABLE(a->val_e)));
                if (!k.empty() && !v.empty()) {
                    a->st->cfg["icons"]["app_icon_overrides"][k] = v;
                    gtk_editable_set_text(GTK_EDITABLE(a->key_e), "");
                    gtk_editable_set_text(GTK_EDITABLE(a->val_e), "");
                    refresh_override_rows(a->st);
                }
            } catch (const std::exception&) {
            }
        }),
        ad,
        [](gpointer d, GClosure*) { delete static_cast<AddOvData*>(d); },
        G_CONNECT_DEFAULT
    );

    gtk_box_append(GTK_BOX(add_row), key_e);
    gtk_box_append(GTK_BOX(add_row), val_e);
    gtk_box_append(GTK_BOX(add_row), add_btn);
    gtk_box_append(GTK_BOX(ov_card), add_row);

    st->override_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_box_append(GTK_BOX(ov_card), st->override_box);
    refresh_override_rows(st);
    gtk_box_append(GTK_BOX(page), ov_card);
    return page;
}

GtkWidget* build_modules_page(AppState* st) {
    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);

    GtkWidget* pm_card = make_card("Power Menu", "Countdown and default highlighted action");
    GtkWidget* cd_spin = gtk_spin_button_new_with_range(5.0, 60.0, 1.0);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(cd_spin), st->cfg["power_menu"]["cooldown_seconds"].asDouble());
    attach_spin_int_binding(cd_spin, st, "power_menu", "cooldown_seconds");
    gtk_box_append(GTK_BOX(pm_card), labeled_row("Cooldown Seconds (5-60)", cd_spin));

    GtkStringList* act_list = gtk_string_list_new(nullptr);
    std::string cur_act = st->cfg["power_menu"]["default_action"].asString();
    guint act_sel = 0;
    for (std::size_t i = 0; i < st->power_actions.size(); ++i) {
        gtk_string_list_append(act_list, st->power_actions[i].c_str());
        if (st->power_actions[i] == cur_act) {
            act_sel = static_cast<guint>(i);
        }
    }
    GtkWidget* act_dd = gtk_drop_down_new(G_LIST_MODEL(act_list), nullptr);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(act_dd), act_sel);
    g_signal_connect_data(
        act_dd,
        "notify::selected",
        G_CALLBACK(+[](GObject* obj, GParamSpec*, gpointer d) {
            try {
                auto* s = static_cast<AppState*>(d);
                guint idx = gtk_drop_down_get_selected(GTK_DROP_DOWN(obj));
                if (idx < s->power_actions.size()) {
                    s->cfg["power_menu"]["default_action"] = s->power_actions[idx];
                }
            } catch (const std::exception&) {
            }
        }),
        st,
        nullptr,
        G_CONNECT_DEFAULT
    );
    gtk_box_append(GTK_BOX(pm_card), labeled_row("Default Action", act_dd));
    gtk_box_append(GTK_BOX(page), pm_card);

    GtkWidget* w_card = make_card("Widgets & Display", "Weather city, keyboard layouts, wallpapers, and monitor scale");
    const std::array<std::pair<const char*, const char*>, 4> w_fields = {{
        {"weather_city", "Weather City"},
        {"kb_layouts", "Keyboard Layouts"},
        {"kb_xkb_toggle", "XKB Toggle Option"},
        {"wallpaper_dir", "Wallpaper Directory"},
    }};
    for (const auto& [key, label] : w_fields) {
        GtkWidget* ent = gtk_entry_new();
        gtk_editable_set_text(GTK_EDITABLE(ent), st->cfg["widgets"][key].asString().c_str());
        gtk_editable_set_width_chars(GTK_EDITABLE(ent), 24);
        attach_entry_binding(ent, st, "widgets", key);
        gtk_box_append(GTK_BOX(w_card), labeled_row(label, ent));
    }

    GtkWidget* scale_spin = gtk_spin_button_new_with_range(0.5, 3.0, 0.05);
    gtk_spin_button_set_digits(GTK_SPIN_BUTTON(scale_spin), 5);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(scale_spin), st->cfg["appearance"]["monitor_scale"].asDouble());
    g_signal_connect_data(
        scale_spin,
        "value-changed",
        G_CALLBACK(+[](GtkSpinButton* sp, gpointer d) {
            try {
                auto* s = static_cast<AppState*>(d);
                double val = gtk_spin_button_get_value(sp);
                s->cfg["appearance"]["monitor_scale"] = std::round(val * 100000.0) / 100000.0;
            } catch (const std::exception&) {
            }
        }),
        st,
        nullptr,
        G_CONNECT_DEFAULT
    );
    gtk_box_append(GTK_BOX(w_card), labeled_row("Monitor Scale", scale_spin));

    GtkWidget* xwl_sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(xwl_sw), st->cfg["appearance"]["xwayland_force_zero_scaling"].asBool() ? TRUE : FALSE);
    attach_switch_binding(xwl_sw, st, "appearance", "xwayland_force_zero_scaling");
    gtk_box_append(GTK_BOX(w_card), labeled_row("XWayland Force Zero Scaling", xwl_sw));
    gtk_box_append(GTK_BOX(page), w_card);

    GtkWidget* apps_card = make_card("Default Applications", "Commands launched by shortcuts and Waybar");
    const Json::Value& apps = st->cfg["apps"];
    for (const auto& key : apps.getMemberNames()) {
        GtkWidget* ent = gtk_entry_new();
        gtk_editable_set_text(GTK_EDITABLE(ent), apps[key].asString().c_str());
        gtk_editable_set_width_chars(GTK_EDITABLE(ent), 28);
        attach_entry_binding(ent, st, "apps", key);
        gtk_box_append(GTK_BOX(apps_card), labeled_row(nice_key_label(key), ent));
    }
    gtk_box_append(GTK_BOX(page), apps_card);
    return page;
}

void rebuild_pages(AppState* st) {
    if (!st->stack) {
        return;
    }
    GtkWidget* child = gtk_widget_get_first_child(st->stack);
    while (child) {
        GtkWidget* nxt = gtk_widget_get_next_sibling(child);
        gtk_stack_remove(GTK_STACK(st->stack), child);
        child = nxt;
    }
    auto add_page = [&](const char* id, GtkWidget* content) {
        GtkWidget* sc = gtk_scrolled_window_new();
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sc), content);
        gtk_stack_add_named(GTK_STACK(st->stack), sc, id);
    };
    add_page("colors", build_colors_page(st));
    add_page("typography", build_typography_page(st));
    add_page("blur", build_blur_page(st));
    add_page("keybinds", build_keybinds_page(st));
    add_page("icons", build_icons_page(st));
    add_page("modules", build_modules_page(st));
    switch_tab(st, st->active_tab);
}

struct CliJobResult {
    AppState* st;
    bool ok;
    bool rebuild;
    std::string status_msg;
    Json::Value new_cfg;
};

void dispatch_cli_action(
    AppState* st,
    std::vector<std::string> args,
    std::string stdin_data,
    std::string busy_msg,
    std::string ok_msg,
    bool rebuild
) {
    if (st->busy) {
        return;
    }
    set_busy(st, true);
    set_status(st, busy_msg);
    st->spawn_worker([st, args = std::move(args), stdin_data = std::move(stdin_data), ok_msg = std::move(ok_msg), rebuild]() {
        CmdResult r = run_subprocess(args, stdin_data, 30000);
        auto* jr = new CliJobResult{st, false, rebuild, "", Json::Value(Json::objectValue)};
        if (r.rc == 0) {
            Json::Value root;
            std::string perr;
            if (parse_json(r.out, root, perr) && root.isObject() && root["config"].isObject()) {
                jr->ok = true;
                jr->new_cfg = root["config"];
                jr->status_msg = ok_msg;
            } else {
                jr->status_msg = "Invalid response from hypr-config.py: " + perr;
            }
        } else {
            std::string detail = last_nonempty_line(r.err.empty() ? r.out : r.err);
            jr->status_msg = detail.empty() ? ("Command failed (exit " + std::to_string(r.rc) + ")") : detail;
        }
        g_idle_add(
            [](gpointer d) -> gboolean {
                auto* res = static_cast<CliJobResult*>(d);
                try {
                    if (!res->st->done) {
                        set_busy(res->st, false);
                        if (res->ok) {
                            res->st->cfg = res->new_cfg;
                            reload_css(res->st);
                            if (res->rebuild) {
                                rebuild_pages(res->st);
                            }
                            set_status(res->st, res->status_msg, false);
                        } else {
                            set_status(res->st, res->status_msg, true);
                        }
                    }
                } catch (const std::exception& exc) {
                    set_busy(res->st, false);
                    set_status(res->st, std::string("Error: ") + exc.what(), true);
                }
                delete res;
                return G_SOURCE_REMOVE;
            },
            jr
        );
    });
}

bool load_initial_state(AppState* st, std::string& err_msg) {
    CmdResult r = run_subprocess({"python3", st->cli_path.string(), "list", "--json"}, "", 10000);
    if (r.rc != 0) {
        err_msg = last_nonempty_line(r.err.empty() ? r.out : r.err);
        if (err_msg.empty()) {
            err_msg = "Failed to load configuration from hypr-config.py";
        }
        return false;
    }
    Json::Value root;
    std::string perr;
    if (!parse_json(r.out, root, perr) || !root.isObject() || !root["config"].isObject()) {
        err_msg = "Failed to parse JSON from hypr-config.py: " + perr;
        return false;
    }
    st->cfg = root["config"];
    if (root["presets"].isArray()) {
        st->presets = root["presets"];
    }
    st->power_actions.clear();
    if (root["power_actions"].isArray()) {
        for (const auto& v : root["power_actions"]) {
            if (v.isString()) {
                st->power_actions.push_back(v.asString());
            }
        }
    }
    if (st->power_actions.empty()) {
        st->power_actions = {"lock", "logout", "suspend", "hibernate", "reboot", "shutdown"};
    }
    return true;
}

void on_activate(GtkApplication* app, gpointer user_data) {
    try {
        auto* st = static_cast<AppState*>(user_data);
        if (st->window) {
            gtk_window_present(GTK_WINDOW(st->window));
            return;
        }

        std::string init_err;
        if (!load_initial_state(st, init_err)) {
            std::cerr << "ERROR: " << init_err << '\n';
            g_application_quit(G_APPLICATION(app));
            return;
        }
        st->installed_fonts = list_installed_fonts();
        reload_css(st);
        install_swatch_css(st);

        GtkWidget* win = gtk_application_window_new(app);
        gtk_window_set_title(GTK_WINDOW(win), "Hypr Settings");
        gtk_window_set_default_size(GTK_WINDOW(win), 940, 620);
        gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
        gtk_widget_add_css_class(win, "hs-window");

        GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

        GtkWidget* handle = gtk_window_handle_new();
        GtkWidget* header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_widget_add_css_class(header, "hs-header");
        GtkWidget* title = gtk_label_new("\uF013  HYPR SETTINGS");
        gtk_widget_add_css_class(title, "hs-header-title");
        gtk_widget_set_hexpand(title, TRUE);
        gtk_widget_set_halign(title, GTK_ALIGN_START);
        GtkWidget* badge = gtk_label_new("Super+C");
        gtk_widget_add_css_class(badge, "hs-kbd-badge");
        GtkWidget* close_btn = gtk_button_new_with_label("Close  \U000F0156");
        gtk_widget_add_css_class(close_btn, "hs-close-btn");
        g_signal_connect_data(
            close_btn,
            "clicked",
            G_CALLBACK(+[](GtkButton*, gpointer d) {
                auto* s = static_cast<AppState*>(d);
                s->done = true;
                g_application_quit(G_APPLICATION(s->app));
            }),
            st,
            nullptr,
            G_CONNECT_DEFAULT
        );
        gtk_box_append(GTK_BOX(header), title);
        gtk_box_append(GTK_BOX(header), badge);
        gtk_box_append(GTK_BOX(header), close_btn);
        gtk_window_handle_set_child(GTK_WINDOW_HANDLE(handle), header);
        gtk_box_append(GTK_BOX(root), handle);

        GtkWidget* body = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_set_vexpand(body, TRUE);

        GtkWidget* sidebar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        gtk_widget_add_css_class(sidebar, "hs-sidebar");
        st->nav_buttons.clear();
        for (const auto& tab : kNavTabs) {
            std::string btn_txt = std::string(tab.icon) + "   " + tab.label;
            GtkWidget* btn = gtk_button_new_with_label(btn_txt.c_str());
            gtk_widget_add_css_class(btn, "hs-nav-btn");
            GtkWidget* child_lbl = gtk_button_get_child(GTK_BUTTON(btn));
            if (child_lbl && GTK_IS_LABEL(child_lbl)) {
                gtk_widget_set_halign(child_lbl, GTK_ALIGN_START);
            }
            struct NavClick {
                AppState* st;
                const char* id;
            };
            auto* nc = new NavClick{st, tab.id};
            g_signal_connect_data(
                btn,
                "clicked",
                G_CALLBACK(+[](GtkButton*, gpointer d) {
                    auto* c = static_cast<NavClick*>(d);
                    switch_tab(c->st, c->id);
                }),
                nc,
                [](gpointer d, GClosure*) { delete static_cast<NavClick*>(d); },
                G_CONNECT_DEFAULT
            );
            st->nav_buttons.emplace_back(tab.id, btn);
            gtk_box_append(GTK_BOX(sidebar), btn);
        }
        gtk_box_append(GTK_BOX(body), sidebar);

        GtkWidget* stack = gtk_stack_new();
        gtk_widget_add_css_class(stack, "hs-content");
        gtk_widget_set_hexpand(stack, TRUE);
        gtk_widget_set_vexpand(stack, TRUE);
        st->stack = stack;
        rebuild_pages(st);
        gtk_box_append(GTK_BOX(body), stack);
        gtk_box_append(GTK_BOX(root), body);

        GtkWidget* footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_widget_add_css_class(footer, "hs-footer");

        GtkWidget* reset_btn = gtk_button_new_with_label("Reset to Default");
        gtk_widget_add_css_class(reset_btn, "hs-btn-secondary");
        st->reset_btn = reset_btn;
        g_signal_connect_data(
            reset_btn,
            "clicked",
            G_CALLBACK(+[](GtkButton*, gpointer d) {
                try {
                    auto* s = static_cast<AppState*>(d);
                    dispatch_cli_action(
                        s,
                        {"python3", s->cli_path.string(), "reset", "--json"},
                        "",
                        "Resetting all defaults...",
                        "All settings reset to factory defaults.",
                        true
                    );
                } catch (const std::exception&) {
                }
            }),
            st,
            nullptr,
            G_CONNECT_DEFAULT
        );

        GtkWidget* sec_reset_btn = gtk_button_new_with_label("Reset Section");
        gtk_widget_add_css_class(sec_reset_btn, "hs-btn-secondary");
        st->sec_reset_btn = sec_reset_btn;
        g_signal_connect_data(
            sec_reset_btn,
            "clicked",
            G_CALLBACK(+[](GtkButton*, gpointer d) {
                try {
                    auto* s = static_cast<AppState*>(d);
                    std::string sec = "theme";
                    for (const auto& t : kNavTabs) {
                        if (s->active_tab == t.id) {
                            sec = t.section;
                            break;
                        }
                    }
                    dispatch_cli_action(
                        s,
                        {"python3", s->cli_path.string(), "reset-section", sec, "--json"},
                        "",
                        "Resetting section '" + sec + "'...",
                        "Section '" + sec + "' reset to default.",
                        true
                    );
                } catch (const std::exception&) {
                }
            }),
            st,
            nullptr,
            G_CONNECT_DEFAULT
        );

        GtkWidget* status = gtk_label_new("Ready");
        gtk_widget_add_css_class(status, "hs-muted");
        gtk_widget_set_hexpand(status, TRUE);
        gtk_widget_set_halign(status, GTK_ALIGN_CENTER);
        st->status_label = status;

        GtkWidget* apply_btn = gtk_button_new_with_label("Apply");
        gtk_widget_add_css_class(apply_btn, "hs-btn-primary");
        st->apply_btn = apply_btn;
        g_signal_connect_data(
            apply_btn,
            "clicked",
            G_CALLBACK(+[](GtkButton*, gpointer d) {
                try {
                    auto* s = static_cast<AppState*>(d);
                    std::string payload = json_to_string(s->cfg);
                    dispatch_cli_action(
                        s,
                        {"python3", s->cli_path.string(), "apply-json", "--json"},
                        payload,
                        "Applying & reloading...",
                        "Applied & reloaded cleanly.",
                        false
                    );
                } catch (const std::exception&) {
                }
            }),
            st,
            nullptr,
            G_CONNECT_DEFAULT
        );

        gtk_box_append(GTK_BOX(footer), reset_btn);
        gtk_box_append(GTK_BOX(footer), sec_reset_btn);
        gtk_box_append(GTK_BOX(footer), status);
        gtk_box_append(GTK_BOX(footer), apply_btn);
        gtk_box_append(GTK_BOX(root), footer);

        gtk_window_set_child(GTK_WINDOW(win), root);
        GtkEventController* key_ctrl = gtk_event_controller_key_new();
        g_signal_connect_data(
            key_ctrl,
            "key-pressed",
            G_CALLBACK(+[](GtkEventControllerKey*, guint keyval, guint, GdkModifierType state, gpointer d) -> gboolean {
                const bool super_held = (state & GDK_SUPER_MASK) != 0;
                if (keyval == GDK_KEY_Escape || (super_held && (keyval == GDK_KEY_c || keyval == GDK_KEY_C))) {
                    auto* s = static_cast<AppState*>(d);
                    s->done = true;
                    g_application_quit(G_APPLICATION(s->app));
                    return TRUE;
                }
                return FALSE;
            }),
            st,
            nullptr,
            G_CONNECT_DEFAULT
        );
        gtk_widget_add_controller(win, key_ctrl);

        g_signal_connect_data(
            win,
            "close-request",
            G_CALLBACK(+[](GtkWindow*, gpointer d) -> gboolean {
                auto* s = static_cast<AppState*>(d);
                s->done = true;
                g_application_quit(G_APPLICATION(s->app));
                return TRUE;
            }),
            st,
            nullptr,
            G_CONNECT_DEFAULT
        );

        st->window = win;
        gtk_window_present(GTK_WINDOW(win));
    } catch (const std::exception& exc) {
        std::cerr << "ERROR: hypr_settings activate failed: " << exc.what() << '\n';
    }
}

}  // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            std::cout << "Usage: hypr-settings [--help]\n";
            return 0;
        }
    }

    g_set_prgname("hyprland-settings");
    const fs::path app_dir = exe_dir();
    AppState state;
    state.repo_root = (app_dir / "../..").lexically_normal();
    state.cli_path = state.repo_root / "scripts/hypr-config.py";
    state.css_path = app_dir / "settings.css";

    GtkApplication* app = gtk_application_new("org.enkush.hyprsettings", G_APPLICATION_DEFAULT_FLAGS);
    state.app = app;
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), &state);
    const int status = g_application_run(G_APPLICATION(app), 0, nullptr);
    state.done = true;
    state.join_workers();
    if (state.css_provider) {
        g_object_unref(state.css_provider);
    }
    if (state.swatch_provider) {
        g_object_unref(state.swatch_provider);
    }
    g_object_unref(app);
    return status;
}
