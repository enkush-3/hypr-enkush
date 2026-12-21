// Native C++ GTK4 + gtk4-layer-shell quick popover (Wi-Fi / Bluetooth / Audio).
// Zero shell execution: all subprocesses use GSubprocess argv arrays with bounded timeouts.

#include <glib-unix.h>
#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <csignal>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace {

fs::path exe_dir() {
    char* link = g_file_read_link("/proc/self/exe", nullptr);
    if (!link) {
        return fs::current_path();
    }
    fs::path p(link);
    g_free(link);
    return p.parent_path();
}

fs::path pid_file_path(const std::string& mode) {
    const char* rt = std::getenv("XDG_RUNTIME_DIR");
    return fs::path(rt && *rt ? rt : "/tmp") / ("hypr-popover-" + mode + ".pid");
}

void write_pid(const fs::path& p) {
    try {
        std::ofstream out(p, std::ios::trunc);
        if (out) {
            out << getpid() << '\n';
        }
    } catch (const std::exception&) {
    }
}

void clear_pid(const fs::path& p) {
    try {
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

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string title_case(std::string s) {
    bool cap = true;
    for (char& ch : s) {
        const auto u = static_cast<unsigned char>(ch);
        if (std::isspace(u) || ch == '-' || ch == '_') {
            cap = true;
        } else if (cap) {
            ch = static_cast<char>(std::toupper(u));
            cap = false;
        } else {
            ch = static_cast<char>(std::tolower(u));
        }
    }
    return s;
}

std::vector<std::string> split_lines(const std::string& raw) {
    std::vector<std::string> out;
    std::size_t start = 0;
    while (start <= raw.size()) {
        const std::size_t nl = raw.find('\n', start);
        if (nl == std::string::npos) {
            if (start < raw.size()) {
                std::string ln = raw.substr(start);
                if (!ln.empty() && ln.back() == '\r') {
                    ln.pop_back();
                }
                out.push_back(std::move(ln));
            }
            break;
        }
        std::string ln = raw.substr(start, nl - start);
        if (!ln.empty() && ln.back() == '\r') {
            ln.pop_back();
        }
        out.push_back(std::move(ln));
        start = nl + 1;
    }
    return out;
}

std::string unescape_nmcli(const std::string& field) {
    std::string out;
    out.reserve(field.size());
    for (std::size_t i = 0; i < field.size(); ++i) {
        if (field[i] == '\\' && i + 1 < field.size() && (field[i + 1] == ':' || field[i + 1] == '\\')) {
            out.push_back(field[i + 1]);
            ++i;
        } else {
            out.push_back(field[i]);
        }
    }
    return out;
}

std::vector<std::string> split_nmcli_terse(const std::string& line) {
    std::vector<std::string> parts;
    std::string cur;
    for (std::size_t i = 0; i < line.size(); ++i) {
        if (line[i] == ':' && (cur.empty() || cur.back() != '\\')) {
            parts.push_back(unescape_nmcli(cur));
            cur.clear();
        } else if (line[i] == ':' && !cur.empty() && cur.back() == '\\') {
            // Check whether backslash itself is escaped.
            std::size_t bs = 0;
            for (std::size_t j = cur.size(); j > 0 && cur[j - 1] == '\\'; --j) {
                ++bs;
            }
            if ((bs % 2) == 0) {
                parts.push_back(unescape_nmcli(cur));
                cur.clear();
            } else {
                cur.push_back(':');
            }
        } else {
            cur.push_back(line[i]);
        }
    }
    parts.push_back(unescape_nmcli(cur));
    return parts;
}

std::string sanitize_err(const std::string& raw, const std::string& secret = "", std::size_t limit = 110) {
    std::string cleaned = raw;
    if (!secret.empty()) {
        std::size_t pos = 0;
        while ((pos = cleaned.find(secret, pos)) != std::string::npos) {
            cleaned.replace(pos, secret.size(), "***");
            pos += 3;
        }
    }
    std::string last_line;
    for (const auto& ln : split_lines(cleaned)) {
        const std::string t = trim_copy(ln);
        if (!t.empty()) {
            last_line = t;
        }
    }
    std::string collapsed;
    bool in_ws = false;
    for (char ch : last_line) {
        if (std::isspace(static_cast<unsigned char>(ch))) {
            if (!in_ws) {
                collapsed.push_back(' ');
                in_ws = true;
            }
        } else {
            collapsed.push_back(ch);
            in_ws = false;
        }
    }
    if (collapsed.size() > limit) {
        return collapsed.substr(0, limit - 3) + "...";
    }
    return collapsed;
}

struct CmdResult {
    int rc = 1;
    std::string out;
    std::string err;
};

struct ProcHandle {
    GSubprocess* proc = nullptr;
    GCancellable* cancel = nullptr;
};

struct Tracker {
    std::mutex mu;
    std::atomic<bool> done{false};
    std::set<ProcHandle*> active;

    void stop_all() {
        done.store(true);
        std::lock_guard<std::mutex> lock(mu);
        for (ProcHandle* h : active) {
            if (h->cancel) {
                g_cancellable_cancel(h->cancel);
            }
            if (h->proc) {
                g_subprocess_force_exit(h->proc);
            }
        }
    }
};

struct CommState {
    GMainLoop* loop = nullptr;
    GSubprocess* proc = nullptr;
    GCancellable* cancel = nullptr;
    bool finished = false;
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
    cs->finished = true;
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

CmdResult run_cmd(const std::vector<std::string>& args, int timeout_ms, Tracker* tracker) {
    if (args.empty() || !has_bin(args[0].c_str())) {
        return {127, "", "Command not found: " + (args.empty() ? std::string() : args[0])};
    }
    if (tracker && tracker->done.load()) {
        return {130, "", "Cancelled"};
    }

    std::vector<const char*> argv;
    argv.reserve(args.size() + 1);
    for (const auto& a : args) {
        argv.push_back(a.c_str());
    }
    argv.push_back(nullptr);

    const auto flags = static_cast<GSubprocessFlags>(
        G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE
    );
    GError* err = nullptr;
    GSubprocess* proc = g_subprocess_newv(argv.data(), flags, &err);
    if (!proc) {
        std::string msg = err ? err->message : "Failed to spawn process";
        if (err) {
            g_error_free(err);
        }
        return {1, "", msg};
    }

    GCancellable* cancel = g_cancellable_new();
    ProcHandle handle{proc, cancel};
    if (tracker) {
        std::lock_guard<std::mutex> lock(tracker->mu);
        if (tracker->done.load()) {
            g_cancellable_cancel(cancel);
            g_subprocess_force_exit(proc);
            g_object_unref(cancel);
            g_object_unref(proc);
            return {130, "", "Cancelled"};
        }
        tracker->active.insert(&handle);
    }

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

    g_subprocess_communicate_utf8_async(proc, nullptr, cancel, on_comm_done, &cs);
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
    } else if (g_subprocess_get_if_signaled(proc)) {
        rc = 128 + g_subprocess_get_term_sig(proc);
    }

    if (tracker) {
        std::lock_guard<std::mutex> lock(tracker->mu);
        tracker->active.erase(&handle);
    }
    g_object_unref(cancel);
    g_object_unref(proc);
    return {rc, std::move(cs.out), std::move(cs.err)};
}

std::string run_out(const std::vector<std::string>& args, int timeout_ms, Tracker* tracker) {
    CmdResult r = run_cmd(args, timeout_ms, tracker);
    return r.rc == 0 ? r.out : std::string();
}

void child_setsid_setup(gpointer) {
    setsid();
}

bool spawn_detached(const std::vector<const char*>& args, std::string& err_msg) {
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
        err_msg = err ? err->message : "launch failed";
        if (err) {
            g_error_free(err);
        }
        return false;
    }
    return true;
}

struct WifiNet {
    bool in_use = false;
    std::string ssid;
    std::string signal;
    std::string sec;
    bool is_saved = false;
};

struct BtDevice {
    bool connected = false;
    bool paired = false;
    bool trusted = false;
    std::string mac;
    std::string name;
};

struct AppState {
    std::string mode;
    fs::path css_path;
    fs::path pid_path;
    GtkApplication* app = nullptr;
    GtkWidget* window = nullptr;
    GtkWidget* body_box = nullptr;
    GtkWidget* status_label = nullptr;
    Tracker tracker;
    std::mutex workers_mu;
    std::vector<std::thread> workers;
    std::atomic<bool> bt_scanning{false};
    std::string pending_wifi_ssid;
    guint pending_vol_source = 0;
    double pending_vol_value = 0.0;
    guint sigterm_id = 0;
    guint sigint_id = 0;
    bool done = false;

    void spawn_worker(std::function<void()> fn) {
        if (tracker.done.load()) {
            return;
        }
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

void set_status(AppState* st, const std::string& message, const std::string& kind = "info") {
    if (st->done || !st->status_label) {
        return;
    }
    gtk_widget_remove_css_class(st->status_label, "error");
    gtk_widget_remove_css_class(st->status_label, "ok");
    if (message.empty()) {
        gtk_widget_set_visible(st->status_label, FALSE);
        gtk_label_set_text(GTK_LABEL(st->status_label), "");
        return;
    }
    if (kind == "error" || kind == "ok") {
        gtk_widget_add_css_class(st->status_label, kind.c_str());
    }
    gtk_label_set_text(GTK_LABEL(st->status_label), message.c_str());
    gtk_widget_set_visible(st->status_label, TRUE);
}

struct StatusMsg {
    AppState* st;
    std::string msg;
    std::string kind;
};

void post_status(AppState* st, std::string msg, std::string kind = "info") {
    auto* sm = new StatusMsg{st, std::move(msg), std::move(kind)};
    g_idle_add(
        [](gpointer data) -> gboolean {
            auto* m = static_cast<StatusMsg*>(data);
            try {
                if (!m->st->done) {
                    set_status(m->st, m->msg, m->kind);
                }
            } catch (const std::exception&) {
            }
            delete m;
            return G_SOURCE_REMOVE;
        },
        sm
    );
}

void clear_body(AppState* st) {
    if (!st->body_box) {
        return;
    }
    GtkWidget* child = gtk_widget_get_first_child(st->body_box);
    while (child) {
        GtkWidget* nxt = gtk_widget_get_next_sibling(child);
        gtk_box_remove(GTK_BOX(st->body_box), child);
        child = nxt;
    }
}

void async_refresh(AppState* st);

void post_refresh(AppState* st) {
    g_idle_add(
        [](gpointer data) -> gboolean {
            auto* s = static_cast<AppState*>(data);
            try {
                if (!s->done) {
                    async_refresh(s);
                }
            } catch (const std::exception&) {
            }
            return G_SOURCE_REMOVE;
        },
        st
    );
}

void run_cmd_and_refresh(
    AppState* st,
    std::vector<std::string> cmd,
    int timeout_ms = 10000,
    std::string busy_msg = "",
    std::string ok_msg = "",
    std::string secret = ""
) {
    if (!busy_msg.empty()) {
        set_status(st, busy_msg);
    }
    st->spawn_worker([st, cmd = std::move(cmd), timeout_ms, ok_msg = std::move(ok_msg), secret = std::move(secret)]() {
        CmdResult r = run_cmd(cmd, timeout_ms, &st->tracker);
        if (st->tracker.done.load()) {
            return;
        }
        if (r.rc == 0) {
            if (!ok_msg.empty()) {
                post_status(st, ok_msg, "ok");
            }
        } else {
            std::string detail = sanitize_err(r.err.empty() ? r.out : r.err, secret);
            if (detail.empty()) {
                detail = "exit " + std::to_string(r.rc);
            }
            post_status(st, "Failed: " + detail, "error");
        }
        post_refresh(st);
    });
}

void close_clean(AppState* st) {
    if (st->done) {
        return;
    }
    st->done = true;
    if (st->pending_vol_source != 0) {
        g_source_remove(st->pending_vol_source);
        st->pending_vol_source = 0;
    }
    if (st->sigterm_id != 0) {
        g_source_remove(st->sigterm_id);
        st->sigterm_id = 0;
    }
    if (st->sigint_id != 0) {
        g_source_remove(st->sigint_id);
        st->sigint_id = 0;
    }
    st->tracker.stop_all();
    clear_pid(st->pid_path);
    g_application_quit(G_APPLICATION(st->app));
}

// ------------------------------------------------------------------
// Wi-Fi
// ------------------------------------------------------------------
struct WifiPayload {
    AppState* st;
    std::string radio;
    std::vector<WifiNet> nets;
};

void connect_wifi(AppState* st, const std::string& ssid, const std::string& sec, bool is_saved) {
    const bool needs_pw = !sec.empty() && sec != "--" && !is_saved;
    if (needs_pw) {
        st->pending_wifi_ssid = ssid;
        set_status(st, "Enter passphrase for " + ssid + ".");
        async_refresh(st);
        return;
    }
    st->spawn_worker([st, ssid]() {
        post_status(st, "Connecting to " + ssid + "...");
        CmdResult r = run_cmd({"nmcli", "dev", "wifi", "connect", ssid}, 16000, &st->tracker);
        if (st->tracker.done.load()) {
            return;
        }
        if (r.rc == 0) {
            post_status(st, "Connected to " + ssid + ".", "ok");
            struct ClearPending {
                AppState* st;
            };
            g_idle_add(
                [](gpointer d) -> gboolean {
                    auto* s = static_cast<AppState*>(d);
                    if (!s->done) {
                        s->pending_wifi_ssid.clear();
                    }
                    return G_SOURCE_REMOVE;
                },
                st
            );
        } else {
            std::string combined = to_lower(r.err + "\n" + r.out);
            if (combined.find("secrets were required") != std::string::npos ||
                combined.find("password") != std::string::npos ||
                combined.find("no suitable") != std::string::npos) {
                struct SetPending {
                    AppState* st;
                    std::string ssid;
                };
                auto* sp = new SetPending{st, ssid};
                g_idle_add(
                    [](gpointer d) -> gboolean {
                        auto* p = static_cast<SetPending*>(d);
                        if (!p->st->done) {
                            p->st->pending_wifi_ssid = p->ssid;
                            set_status(p->st, "Passphrase required for " + p->ssid + ".", "error");
                        }
                        delete p;
                        return G_SOURCE_REMOVE;
                    },
                    sp
                );
            } else {
                std::string detail = sanitize_err(r.err.empty() ? r.out : r.err);
                if (detail.empty()) {
                    detail = "exit " + std::to_string(r.rc);
                }
                post_status(st, "Wi-Fi error: " + detail, "error");
            }
        }
        post_refresh(st);
    });
}

void connect_wifi_with_password(AppState* st, const std::string& ssid, const std::string& password) {
    if (password.empty()) {
        set_status(st, "Passphrase cannot be empty.", "error");
        return;
    }
    st->spawn_worker([st, ssid, password]() {
        post_status(st, "Connecting to " + ssid + "...");
        CmdResult r = run_cmd(
            {"nmcli", "dev", "wifi", "connect", ssid, "password", password},
            20000,
            &st->tracker
        );
        if (st->tracker.done.load()) {
            return;
        }
        if (r.rc == 0) {
            g_idle_add(
                [](gpointer d) -> gboolean {
                    auto* s = static_cast<AppState*>(d);
                    if (!s->done) {
                        s->pending_wifi_ssid.clear();
                    }
                    return G_SOURCE_REMOVE;
                },
                st
            );
            post_status(st, "Connected to " + ssid + ".", "ok");
        } else {
            std::string detail = sanitize_err(r.err.empty() ? r.out : r.err, password);
            if (detail.empty()) {
                detail = "exit " + std::to_string(r.rc);
            }
            post_status(st, "Wi-Fi error: " + detail, "error");
        }
        post_refresh(st);
    });
}

struct PwSubmitData {
    AppState* st;
    std::string ssid;
    GtkWidget* entry;
};

void render_wifi(AppState* st, const std::string& radio_state, const std::vector<WifiNet>& nets) {
    if (st->done || !st->body_box) {
        return;
    }
    clear_body(st);

    GtkWidget* ctrl = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(ctrl, "pop-row");
    std::string rlbl = "\U000F05A9  Wi-Fi: " + title_case(radio_state);
    GtkWidget* lbl = gtk_label_new(rlbl.c_str());
    gtk_widget_set_hexpand(lbl, TRUE);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);

    GtkWidget* rescan_btn = gtk_button_new_with_label("Scan");
    gtk_widget_add_css_class(rescan_btn, "pop-action");
    g_signal_connect_data(
        rescan_btn,
        "clicked",
        G_CALLBACK(+[](GtkButton*, gpointer d) {
            try {
                run_cmd_and_refresh(
                    static_cast<AppState*>(d),
                    {"nmcli", "dev", "wifi", "rescan"},
                    12000,
                    "Scanning Wi-Fi networks...",
                    "Wi-Fi scan complete."
                );
            } catch (const std::exception&) {
            }
        }),
        st,
        nullptr,
        G_CONNECT_DEFAULT
    );

    const bool enabled = (radio_state == "enabled");
    GtkWidget* toggle_btn = gtk_button_new_with_label(enabled ? "Disable" : "Enable");
    gtk_widget_add_css_class(toggle_btn, "pop-action");
    struct ToggleWifiData {
        AppState* st;
        bool disable;
    };
    auto* td = new ToggleWifiData{st, enabled};
    g_signal_connect_data(
        toggle_btn,
        "clicked",
        G_CALLBACK(+[](GtkButton*, gpointer d) {
            try {
                auto* t = static_cast<ToggleWifiData*>(d);
                run_cmd_and_refresh(
                    t->st,
                    {"nmcli", "radio", "wifi", t->disable ? "off" : "on"},
                    10000,
                    "Updating Wi-Fi radio..."
                );
            } catch (const std::exception&) {
            }
        }),
        td,
        [](gpointer d, GClosure*) { delete static_cast<ToggleWifiData*>(d); },
        G_CONNECT_DEFAULT
    );

    gtk_box_append(GTK_BOX(ctrl), lbl);
    gtk_box_append(GTK_BOX(ctrl), rescan_btn);
    gtk_box_append(GTK_BOX(ctrl), toggle_btn);
    gtk_box_append(GTK_BOX(st->body_box), ctrl);

    if (!st->pending_wifi_ssid.empty()) {
        const std::string target_ssid = st->pending_wifi_ssid;
        GtkWidget* pw_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
        gtk_widget_add_css_class(pw_box, "pop-row");
        std::string ptxt = "\U000F033E  Password for " + target_ssid;
        GtkWidget* pw_lbl = gtk_label_new(ptxt.c_str());
        gtk_widget_set_halign(pw_lbl, GTK_ALIGN_START);

        GtkWidget* pw_entry = gtk_password_entry_new();
        gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(pw_entry), TRUE);
        gtk_widget_add_css_class(pw_entry, "pop-entry");

        GtkWidget* pw_actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_widget_set_halign(pw_actions, GTK_ALIGN_END);

        GtkWidget* cancel_btn = gtk_button_new_with_label("Cancel");
        gtk_widget_add_css_class(cancel_btn, "pop-action");
        g_signal_connect_data(
            cancel_btn,
            "clicked",
            G_CALLBACK(+[](GtkButton*, gpointer d) {
                try {
                    auto* s = static_cast<AppState*>(d);
                    s->pending_wifi_ssid.clear();
                    set_status(s, "");
                    async_refresh(s);
                } catch (const std::exception&) {
                }
            }),
            st,
            nullptr,
            G_CONNECT_DEFAULT
        );

        GtkWidget* join_btn = gtk_button_new_with_label("Connect");
        gtk_widget_add_css_class(join_btn, "pop-action");
        auto* pd = new PwSubmitData{st, target_ssid, pw_entry};
        g_object_set_data_full(
            G_OBJECT(pw_box),
            "pw-submit-data",
            pd,
            [](gpointer p) { delete static_cast<PwSubmitData*>(p); }
        );
        g_signal_connect(
            join_btn,
            "clicked",
            G_CALLBACK(+[](GtkButton*, gpointer d) {
                try {
                    auto* p = static_cast<PwSubmitData*>(d);
                    const char* txt = gtk_editable_get_text(GTK_EDITABLE(p->entry));
                    connect_wifi_with_password(p->st, p->ssid, txt ? txt : "");
                } catch (const std::exception&) {
                }
            }),
            pd
        );
        g_signal_connect(
            pw_entry,
            "activate",
            G_CALLBACK(+[](GtkPasswordEntry*, gpointer d) {
                try {
                    auto* p = static_cast<PwSubmitData*>(d);
                    const char* txt = gtk_editable_get_text(GTK_EDITABLE(p->entry));
                    connect_wifi_with_password(p->st, p->ssid, txt ? txt : "");
                } catch (const std::exception&) {
                }
            }),
            pd
        );

        gtk_box_append(GTK_BOX(pw_actions), cancel_btn);
        gtk_box_append(GTK_BOX(pw_actions), join_btn);
        gtk_box_append(GTK_BOX(pw_box), pw_lbl);
        gtk_box_append(GTK_BOX(pw_box), pw_entry);
        gtk_box_append(GTK_BOX(pw_box), pw_actions);
        gtk_box_append(GTK_BOX(st->body_box), pw_box);
        gtk_widget_grab_focus(pw_entry);
    }

    if (nets.empty()) {
        GtkWidget* empty = gtk_label_new("No networks listed (click Scan).");
        gtk_widget_add_css_class(empty, "pop-row");
        gtk_box_append(GTK_BOX(st->body_box), empty);
        return;
    }

    GtkWidget* list_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_top(list_box, 4);
    gtk_widget_set_margin_bottom(list_box, 8);

    for (const auto& net : nets) {
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_add_css_class(row, "pop-row");
        const char* glyph = net.in_use
                                ? "\U000F012C"
                                : ((!net.sec.empty() && net.sec != "--") ? "\U000F033E" : "\U000F05A9");
        std::string text = std::string(glyph) + "  " + net.ssid + "  (" + net.signal + "%)";
        GtkWidget* info = gtk_label_new(text.c_str());
        std::string tip = (net.sec.empty() ? "Open" : net.sec) + (net.is_saved ? " (saved)" : "");
        gtk_widget_set_tooltip_text(info, tip.c_str());
        gtk_widget_set_hexpand(info, TRUE);
        gtk_widget_set_halign(info, GTK_ALIGN_START);
        gtk_label_set_ellipsize(GTK_LABEL(info), PANGO_ELLIPSIZE_END);

        GtkWidget* action = gtk_button_new_with_label(net.in_use ? "Connected" : "Connect");
        gtk_widget_add_css_class(action, "pop-action");
        gtk_widget_set_sensitive(action, net.in_use ? FALSE : TRUE);

        struct NetClick {
            AppState* st;
            std::string ssid;
            std::string sec;
            bool saved;
        };
        auto* nc = new NetClick{st, net.ssid, net.sec, net.is_saved};
        g_signal_connect_data(
            action,
            "clicked",
            G_CALLBACK(+[](GtkButton*, gpointer d) {
                try {
                    auto* c = static_cast<NetClick*>(d);
                    connect_wifi(c->st, c->ssid, c->sec, c->saved);
                } catch (const std::exception&) {
                }
            }),
            nc,
            [](gpointer d, GClosure*) { delete static_cast<NetClick*>(d); },
            G_CONNECT_DEFAULT
        );

        gtk_box_append(GTK_BOX(row), info);
        gtk_box_append(GTK_BOX(row), action);
        gtk_box_append(GTK_BOX(list_box), row);
    }

    GtkWidget* scroller = gtk_scrolled_window_new();
    gtk_widget_add_css_class(scroller, "pop-scroll");
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroller), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroller), 320);
    gtk_widget_set_margin_bottom(scroller, 4);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), list_box);
    gtk_box_append(GTK_BOX(st->body_box), scroller);
}

void fetch_wifi(AppState* st) {
    std::string radio = trim_copy(run_out({"nmcli", "radio", "wifi"}, 4000, &st->tracker));
    if (radio.empty()) {
        radio = "unknown";
    }
    std::string saved_raw = run_out({"nmcli", "-t", "-f", "NAME,TYPE", "connection", "show"}, 4000, &st->tracker);
    std::set<std::string> saved_ssids;
    for (const auto& line : split_lines(saved_raw)) {
        auto parts = split_nmcli_terse(line);
        if (parts.size() >= 2 && parts[1].find("wireless") != std::string::npos) {
            saved_ssids.insert(parts[0]);
        }
    }

    std::string raw = run_out(
        {"nmcli", "-t", "-f", "IN-USE,SSID,SIGNAL,SECURITY", "dev", "wifi", "list", "--rescan", "no"},
        4000,
        &st->tracker
    );
    std::vector<WifiNet> nets;
    std::set<std::string> seen;
    for (const auto& line : split_lines(raw)) {
        auto parts = split_nmcli_terse(line);
        if (parts.size() < 4) {
            continue;
        }
        std::string ssid = trim_copy(parts[1]);
        if (ssid.empty() || !seen.insert(ssid).second) {
            continue;
        }
        std::string sec = trim_copy(parts[3]);
        nets.push_back({parts[0] == "*", ssid, parts[2], sec, saved_ssids.count(ssid) > 0});
    }
    auto sig_val = [](const std::string& s) {
        if (s.empty() || !std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c); })) {
            return 0;
        }
        return std::atoi(s.c_str());
    };
    std::sort(nets.begin(), nets.end(), [&](const WifiNet& a, const WifiNet& b) {
        if (a.in_use != b.in_use) {
            return a.in_use;
        }
        return sig_val(a.signal) > sig_val(b.signal);
    });
    if (nets.size() > 10) {
        nets.resize(10);
    }
    if (st->tracker.done.load()) {
        return;
    }
    auto* payload = new WifiPayload{st, std::move(radio), std::move(nets)};
    g_idle_add(
        [](gpointer d) -> gboolean {
            auto* p = static_cast<WifiPayload*>(d);
            try {
                render_wifi(p->st, p->radio, p->nets);
            } catch (const std::exception&) {
            }
            delete p;
            return G_SOURCE_REMOVE;
        },
        payload
    );
}

// ------------------------------------------------------------------
// Bluetooth
// ------------------------------------------------------------------
struct BtPayload {
    AppState* st;
    bool powered;
    std::vector<BtDevice> devices;
};

void scan_bluetooth(AppState* st) {
    if (st->bt_scanning.exchange(true)) {
        return;
    }
    set_status(st, "Scanning Bluetooth (6s)...");
    async_refresh(st);
    st->spawn_worker([st]() {
        CmdResult r = run_cmd({"bluetoothctl", "--timeout", "6", "scan", "on"}, 9000, &st->tracker);
        st->bt_scanning.store(false);
        if (st->tracker.done.load()) {
            return;
        }
        if (r.rc == 0) {
            post_status(st, "Bluetooth scan finished.", "ok");
        } else {
            std::string detail = sanitize_err(r.err.empty() ? r.out : r.err);
            if (detail.empty()) {
                detail = "exit " + std::to_string(r.rc);
            }
            post_status(st, "Scan error: " + detail, "error");
        }
        post_refresh(st);
    });
}

void bt_connect_flow(AppState* st, const std::string& mac, const std::string& name, bool paired, bool trusted) {
    st->spawn_worker([st, mac, name, paired, trusted]() mutable {
        if (!paired) {
            post_status(st, "Pairing with " + name + "...");
            CmdResult r = run_cmd({"bluetoothctl", "pair", mac}, 18000, &st->tracker);
            if (st->tracker.done.load()) {
                return;
            }
            if (r.rc != 0 &&
                r.out.find("AlreadyExists") == std::string::npos &&
                r.err.find("AlreadyExists") == std::string::npos) {
                std::string combined = to_lower(r.err + "\n" + r.out);
                if (combined.find("authentication") != std::string::npos ||
                    combined.find("no agent") != std::string::npos ||
                    combined.find("pin") != std::string::npos ||
                    combined.find("passkey") != std::string::npos ||
                    combined.find("rejected") != std::string::npos) {
                    post_status(
                        st,
                        "Pairing needs passkey/agent — ensure blueman-applet is running or click Manager.",
                        "error"
                    );
                } else {
                    std::string detail = sanitize_err(r.err.empty() ? r.out : r.err);
                    if (detail.empty()) {
                        detail = "exit " + std::to_string(r.rc);
                    }
                    post_status(st, "Pair failed: " + detail, "error");
                }
                post_refresh(st);
                return;
            }
            trusted = false;
        }
        if (!trusted) {
            CmdResult r = run_cmd({"bluetoothctl", "trust", mac}, 6000, &st->tracker);
            if (st->tracker.done.load()) {
                return;
            }
            if (r.rc != 0) {
                std::string detail = sanitize_err(r.err.empty() ? r.out : r.err);
                if (detail.empty()) {
                    detail = "exit " + std::to_string(r.rc);
                }
                post_status(st, "Trust failed: " + detail, "error");
            }
        }
        post_status(st, "Connecting to " + name + "...");
        CmdResult r = run_cmd({"bluetoothctl", "connect", mac}, 15000, &st->tracker);
        if (st->tracker.done.load()) {
            return;
        }
        if (r.rc == 0) {
            post_status(st, "Connected to " + name + ".", "ok");
        } else {
            std::string detail = sanitize_err(r.err.empty() ? r.out : r.err);
            if (detail.empty()) {
                detail = "exit " + std::to_string(r.rc);
            }
            post_status(st, "Connect failed: " + detail, "error");
        }
        post_refresh(st);
    });
}

void render_bluetooth(AppState* st, bool powered, const std::vector<BtDevice>& devices) {
    if (st->done || !st->body_box) {
        return;
    }
    clear_body(st);

    GtkWidget* ctrl = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_add_css_class(ctrl, "pop-row");
    std::string hdr = std::string("\U000F00AF  Bluetooth: ") + (powered ? "On" : "Off");
    GtkWidget* lbl = gtk_label_new(hdr.c_str());
    gtk_widget_set_hexpand(lbl, TRUE);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);

    const bool scanning = st->bt_scanning.load();
    GtkWidget* scan_btn = gtk_button_new_with_label(scanning ? "Scanning..." : "Scan");
    gtk_widget_add_css_class(scan_btn, "pop-action");
    gtk_widget_set_sensitive(scan_btn, (powered && !scanning) ? TRUE : FALSE);
    g_signal_connect_data(
        scan_btn,
        "clicked",
        G_CALLBACK(+[](GtkButton*, gpointer d) {
            try {
                scan_bluetooth(static_cast<AppState*>(d));
            } catch (const std::exception&) {
            }
        }),
        st,
        nullptr,
        G_CONNECT_DEFAULT
    );

    GtkWidget* pwr_btn = gtk_button_new_with_label(powered ? "Off" : "On");
    gtk_widget_add_css_class(pwr_btn, "pop-action");
    struct PwrData {
        AppState* st;
        bool powered;
    };
    auto* pd = new PwrData{st, powered};
    g_signal_connect_data(
        pwr_btn,
        "clicked",
        G_CALLBACK(+[](GtkButton*, gpointer d) {
            try {
                auto* p = static_cast<PwrData*>(d);
                run_cmd_and_refresh(
                    p->st,
                    {"bluetoothctl", "power", p->powered ? "off" : "on"},
                    10000,
                    "Updating Bluetooth power..."
                );
            } catch (const std::exception&) {
            }
        }),
        pd,
        [](gpointer d, GClosure*) { delete static_cast<PwrData*>(d); },
        G_CONNECT_DEFAULT
    );

    gtk_box_append(GTK_BOX(ctrl), lbl);
    gtk_box_append(GTK_BOX(ctrl), scan_btn);
    gtk_box_append(GTK_BOX(ctrl), pwr_btn);

    if (has_bin("blueman-manager")) {
        GtkWidget* mgr_btn = gtk_button_new_with_label("Manager");
        gtk_widget_add_css_class(mgr_btn, "pop-action");
        gtk_widget_set_tooltip_text(mgr_btn, "Open blueman-manager for advanced pairing/PIN prompts");
        g_signal_connect_data(
            mgr_btn,
            "clicked",
            G_CALLBACK(+[](GtkButton*, gpointer d) {
                try {
                    std::string emsg;
                    if (!spawn_detached({"blueman-manager"}, emsg)) {
                        set_status(static_cast<AppState*>(d), "Launch error: " + emsg, "error");
                    }
                } catch (const std::exception&) {
                }
            }),
            st,
            nullptr,
            G_CONNECT_DEFAULT
        );
        gtk_box_append(GTK_BOX(ctrl), mgr_btn);
    }
    gtk_box_append(GTK_BOX(st->body_box), ctrl);

    if (devices.empty()) {
        GtkWidget* empty = gtk_label_new("No Bluetooth devices yet (click Scan).");
        gtk_widget_add_css_class(empty, "pop-row");
        gtk_box_append(GTK_BOX(st->body_box), empty);
        return;
    }

    GtkWidget* list_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_top(list_box, 4);
    gtk_widget_set_margin_bottom(list_box, 8);

    for (const auto& dev : devices) {
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_add_css_class(row, "pop-row");
        GtkWidget* info_col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        gtk_widget_set_hexpand(info_col, TRUE);

        const char* glyph = dev.connected ? "\U000F012C" : (dev.paired ? "\U000F00B1" : "\U000F00AF");
        std::string dtxt = std::string(glyph) + "  " + dev.name;
        GtkWidget* lbl_d = gtk_label_new(dtxt.c_str());
        gtk_widget_set_halign(lbl_d, GTK_ALIGN_START);
        gtk_label_set_ellipsize(GTK_LABEL(lbl_d), PANGO_ELLIPSIZE_END);

        std::string state_txt = dev.connected ? "Connected" : (dev.paired ? "Paired" : "New device");
        std::string meta_txt = state_txt + "  (" + dev.mac + ")";
        GtkWidget* meta = gtk_label_new(meta_txt.c_str());
        gtk_widget_add_css_class(meta, "pop-meta");
        gtk_widget_set_halign(meta, GTK_ALIGN_START);
        gtk_box_append(GTK_BOX(info_col), lbl_d);
        gtk_box_append(GTK_BOX(info_col), meta);

        GtkWidget* act = gtk_button_new_with_label(
            dev.connected ? "Disconnect" : (dev.paired ? "Connect" : "Pair")
        );
        gtk_widget_add_css_class(act, "pop-action");

        struct BtClick {
            AppState* st;
            BtDevice dev;
        };
        auto* bc = new BtClick{st, dev};
        g_signal_connect_data(
            act,
            "clicked",
            G_CALLBACK(+[](GtkButton*, gpointer d) {
                try {
                    auto* c = static_cast<BtClick*>(d);
                    if (c->dev.connected) {
                        run_cmd_and_refresh(
                            c->st,
                            {"bluetoothctl", "disconnect", c->dev.mac},
                            10000,
                            "Disconnecting " + c->dev.name + "...",
                            "Disconnected " + c->dev.name + "."
                        );
                    } else {
                        bt_connect_flow(c->st, c->dev.mac, c->dev.name, c->dev.paired, c->dev.trusted);
                    }
                } catch (const std::exception&) {
                }
            }),
            bc,
            [](gpointer d, GClosure*) { delete static_cast<BtClick*>(d); },
            G_CONNECT_DEFAULT
        );

        gtk_box_append(GTK_BOX(row), info_col);
        gtk_box_append(GTK_BOX(row), act);
        gtk_box_append(GTK_BOX(list_box), row);
    }

    GtkWidget* scroller = gtk_scrolled_window_new();
    gtk_widget_add_css_class(scroller, "pop-scroll");
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroller), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroller), 320);
    gtk_widget_set_margin_bottom(scroller, 4);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), list_box);
    gtk_box_append(GTK_BOX(st->body_box), scroller);
}

void fetch_bluetooth(AppState* st) {
    std::string show_out = run_out({"bluetoothctl", "show"}, 3000, &st->tracker);
    bool powered = show_out.find("Powered: yes") != std::string::npos;
    std::string raw = run_out({"bluetoothctl", "devices"}, 3000, &st->tracker);
    std::vector<BtDevice> devices;
    for (const auto& line : split_lines(raw)) {
        if (line.rfind("Device ", 0) != 0) {
            continue;
        }
        std::size_t sp2 = line.find(' ', 7);
        if (sp2 == std::string::npos) {
            continue;
        }
        std::string mac = trim_copy(line.substr(7, sp2 - 7));
        std::string name = trim_copy(line.substr(sp2 + 1));
        std::string info_out = run_out({"bluetoothctl", "info", mac}, 2000, &st->tracker);
        bool connected = info_out.find("Connected: yes") != std::string::npos;
        bool paired = info_out.find("Paired: yes") != std::string::npos;
        bool trusted = info_out.find("Trusted: yes") != std::string::npos;
        devices.push_back({connected, paired, trusted, mac, name});
    }
    std::sort(devices.begin(), devices.end(), [](const BtDevice& a, const BtDevice& b) {
        if (a.connected != b.connected) {
            return a.connected;
        }
        if (a.paired != b.paired) {
            return a.paired;
        }
        return to_lower(a.name) < to_lower(b.name);
    });
    if (devices.size() > 12) {
        devices.resize(12);
    }
    if (st->tracker.done.load()) {
        return;
    }
    auto* payload = new BtPayload{st, powered, std::move(devices)};
    g_idle_add(
        [](gpointer d) -> gboolean {
            auto* p = static_cast<BtPayload*>(d);
            try {
                render_bluetooth(p->st, p->powered, p->devices);
            } catch (const std::exception&) {
            }
            delete p;
            return G_SOURCE_REMOVE;
        },
        payload
    );
}

// ------------------------------------------------------------------
// Audio
// ------------------------------------------------------------------
struct AudioPayload {
    AppState* st;
    int vol;
    bool muted;
};

struct VolLabelData {
    AppState* st;
    GtkWidget* lbl;
};

gboolean flush_volume(gpointer data) {
    auto* st = static_cast<AppState*>(data);
    st->pending_vol_source = 0;
    if (st->done) {
        return G_SOURCE_REMOVE;
    }
    const double val = st->pending_vol_value;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f", val / 100.0);
    std::string frac(buf);
    st->spawn_worker([st, frac]() {
        run_cmd({"wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", frac}, 2000, &st->tracker);
    });
    return G_SOURCE_REMOVE;
}

void render_audio(AppState* st, int vol, bool muted) {
    if (st->done || !st->body_box) {
        return;
    }
    clear_body(st);

    GtkWidget* row = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(row, "pop-row");
    GtkWidget* top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);

    const char* icon = muted ? "\U000F0581" : "\U000F057E";
    std::string ltxt = std::string(icon) + "  Output Volume: " + std::to_string(vol) + "%" +
                       (muted ? " (Muted)" : "");
    GtkWidget* lbl = gtk_label_new(ltxt.c_str());
    gtk_widget_set_hexpand(lbl, TRUE);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);

    GtkWidget* mute_btn = gtk_button_new_with_label(muted ? "Unmute" : "Mute");
    gtk_widget_add_css_class(mute_btn, "pop-action");
    g_signal_connect_data(
        mute_btn,
        "clicked",
        G_CALLBACK(+[](GtkButton*, gpointer d) {
            try {
                run_cmd_and_refresh(
                    static_cast<AppState*>(d),
                    {"wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", "toggle"}
                );
            } catch (const std::exception&) {
            }
        }),
        st,
        nullptr,
        G_CONNECT_DEFAULT
    );

    gtk_box_append(GTK_BOX(top), lbl);
    gtk_box_append(GTK_BOX(top), mute_btn);
    gtk_box_append(GTK_BOX(row), top);

    GtkWidget* scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.0, 150.0, 5.0);
    gtk_range_set_value(GTK_RANGE(scale), static_cast<double>(vol));
    auto* vd = new VolLabelData{st, lbl};
    g_signal_connect_data(
        scale,
        "value-changed",
        G_CALLBACK(+[](GtkRange* range, gpointer d) {
            try {
                auto* v = static_cast<VolLabelData*>(d);
                if (v->st->done) {
                    return;
                }
                const double val = gtk_range_get_value(range);
                std::string txt = std::string("\U000F057E  Output Volume: ") +
                                  std::to_string(static_cast<int>(val)) + "%";
                gtk_label_set_text(GTK_LABEL(v->lbl), txt.c_str());
                v->st->pending_vol_value = val;
                if (v->st->pending_vol_source != 0) {
                    g_source_remove(v->st->pending_vol_source);
                }
                v->st->pending_vol_source = g_timeout_add(60, flush_volume, v->st);
            } catch (const std::exception&) {
            }
        }),
        vd,
        [](gpointer d, GClosure*) { delete static_cast<VolLabelData*>(d); },
        G_CONNECT_DEFAULT
    );

    gtk_box_append(GTK_BOX(row), scale);
    gtk_box_append(GTK_BOX(st->body_box), row);
}

void fetch_audio(AppState* st) {
    std::string out = trim_copy(run_out({"wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@"}, 4000, &st->tracker));
    bool muted = out.find("MUTED") != std::string::npos;
    int vol = 0;
    std::size_t pos = 0;
    while (pos < out.size()) {
        while (pos < out.size() && std::isspace(static_cast<unsigned char>(out[pos]))) {
            ++pos;
        }
        std::size_t end = pos;
        while (end < out.size() && !std::isspace(static_cast<unsigned char>(out[end]))) {
            ++end;
        }
        if (end > pos) {
            std::string tok = out.substr(pos, end - pos);
            char* stop = nullptr;
            double v = std::strtod(tok.c_str(), &stop);
            if (stop && *stop == '\0') {
                vol = static_cast<int>(std::llround(v * 100.0));
                break;
            }
        }
        pos = end;
    }
    if (st->tracker.done.load()) {
        return;
    }
    auto* payload = new AudioPayload{st, vol, muted};
    g_idle_add(
        [](gpointer d) -> gboolean {
            auto* p = static_cast<AudioPayload*>(d);
            try {
                render_audio(p->st, p->vol, p->muted);
            } catch (const std::exception&) {
            }
            delete p;
            return G_SOURCE_REMOVE;
        },
        payload
    );
}

void async_refresh(AppState* st) {
    if (st->done) {
        return;
    }
    if (st->mode == "wifi") {
        st->spawn_worker([st]() { fetch_wifi(st); });
    } else if (st->mode == "bluetooth") {
        st->spawn_worker([st]() { fetch_bluetooth(st); });
    } else {
        st->spawn_worker([st]() { fetch_audio(st); });
    }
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

gboolean on_key_pressed(GtkEventControllerKey*, guint keyval, guint, GdkModifierType state, gpointer d) {
    try {
        const bool super_held = (state & GDK_SUPER_MASK) != 0;
        if (keyval == GDK_KEY_Escape || (super_held && (keyval == GDK_KEY_c || keyval == GDK_KEY_C))) {
            close_clean(static_cast<AppState*>(d));
            return TRUE;
        }
    } catch (const std::exception&) {
    }
    return FALSE;
}

gboolean on_signal(gpointer d) {
    try {
        close_clean(static_cast<AppState*>(d));
    } catch (const std::exception&) {
    }
    return G_SOURCE_REMOVE;
}

void on_activate(GtkApplication* app, gpointer user_data) {
    try {
        auto* st = static_cast<AppState*>(user_data);
        if (st->window) {
            gtk_window_present(GTK_WINDOW(st->window));
            return;
        }

        write_pid(st->pid_path);
        load_css(st->css_path);

        GtkWidget* win = gtk_application_window_new(app);
        std::string wtitle = "Quick Popover — " + title_case(st->mode);
        gtk_window_set_title(GTK_WINDOW(win), wtitle.c_str());
        gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
        gtk_window_set_resizable(GTK_WINDOW(win), FALSE);
        gtk_window_set_default_size(GTK_WINDOW(win), 360, -1);
        gtk_widget_add_css_class(win, "pop-window");

        if (gtk_layer_is_supported()) {
            gtk_layer_init_for_window(GTK_WINDOW(win));
            gtk_layer_set_layer(GTK_WINDOW(win), GTK_LAYER_SHELL_LAYER_OVERLAY);
            gtk_layer_set_namespace(GTK_WINDOW(win), "hypr-popover");
            gtk_layer_set_anchor(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_TOP, TRUE);
            gtk_layer_set_anchor(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
            gtk_layer_set_anchor(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_BOTTOM, FALSE);
            gtk_layer_set_anchor(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_LEFT, FALSE);
            gtk_layer_set_margin(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_TOP, 8);
            gtk_layer_set_margin(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_RIGHT, 10);
            gtk_layer_set_keyboard_mode(GTK_WINDOW(win), GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);
        }

        GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_add_css_class(card, "pop-card");

        std::string htext;
        if (st->mode == "wifi") {
            htext = "\U000F05A9  WI-FI";
        } else if (st->mode == "bluetooth") {
            htext = "\U000F00AF  BLUETOOTH";
        } else {
            htext = "\U000F057E  AUDIO";
        }

        GtkWidget* header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_add_css_class(header, "pop-header");
        GtkWidget* hlbl = gtk_label_new(htext.c_str());
        gtk_widget_add_css_class(hlbl, "pop-header-title");
        gtk_widget_set_hexpand(hlbl, TRUE);
        gtk_widget_set_halign(hlbl, GTK_ALIGN_START);
        gtk_widget_set_valign(hlbl, GTK_ALIGN_CENTER);

        GtkWidget* close_btn = gtk_button_new_with_label("\U000F0156");
        gtk_widget_add_css_class(close_btn, "pop-close");
        gtk_widget_set_valign(close_btn, GTK_ALIGN_CENTER);
        gtk_widget_set_tooltip_text(close_btn, "Close (Super+C / Esc)");
        g_signal_connect_data(
            close_btn,
            "clicked",
            G_CALLBACK(+[](GtkButton*, gpointer d) {
                try {
                    close_clean(static_cast<AppState*>(d));
                } catch (const std::exception&) {
                }
            }),
            st,
            nullptr,
            G_CONNECT_DEFAULT
        );

        gtk_box_append(GTK_BOX(header), hlbl);
        gtk_box_append(GTK_BOX(header), close_btn);
        gtk_box_append(GTK_BOX(card), header);

        GtkWidget* status_lbl = gtk_label_new("");
        gtk_widget_add_css_class(status_lbl, "pop-status");
        gtk_label_set_wrap(GTK_LABEL(status_lbl), TRUE);
        gtk_widget_set_halign(status_lbl, GTK_ALIGN_FILL);
        gtk_label_set_xalign(GTK_LABEL(status_lbl), 0.0f);
        gtk_widget_set_visible(status_lbl, FALSE);
        st->status_label = status_lbl;
        gtk_box_append(GTK_BOX(card), status_lbl);

        GtkWidget* body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
        gtk_widget_set_margin_top(body, 8);
        gtk_widget_set_margin_bottom(body, 12);
        GtkWidget* loading = gtk_label_new("Loading...");
        gtk_widget_add_css_class(loading, "pop-row");
        gtk_box_append(GTK_BOX(body), loading);
        st->body_box = body;
        gtk_box_append(GTK_BOX(card), body);

        GtkWidget* footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_add_css_class(footer, "pop-footer");
        GtkWidget* key_lbl = gtk_label_new("Super+C");
        gtk_widget_add_css_class(key_lbl, "pop-footer-key");
        GtkWidget* close_lbl = gtk_label_new("Close");
        gtk_widget_add_css_class(close_lbl, "pop-footer-muted");
        gtk_widget_set_hexpand(close_lbl, TRUE);
        gtk_widget_set_halign(close_lbl, GTK_ALIGN_START);
        gtk_box_append(GTK_BOX(footer), key_lbl);
        gtk_box_append(GTK_BOX(footer), close_lbl);
        gtk_box_append(GTK_BOX(card), footer);

        gtk_window_set_child(GTK_WINDOW(win), card);

        GtkEventController* key_ctrl = gtk_event_controller_key_new();
        g_signal_connect(key_ctrl, "key-pressed", G_CALLBACK(on_key_pressed), st);
        gtk_widget_add_controller(win, key_ctrl);
        g_signal_connect_data(
            win,
            "close-request",
            G_CALLBACK(+[](GtkWindow*, gpointer d) -> gboolean {
                try {
                    close_clean(static_cast<AppState*>(d));
                } catch (const std::exception&) {
                }
                return TRUE;
            }),
            st,
            nullptr,
            G_CONNECT_DEFAULT
        );

        st->sigterm_id = g_unix_signal_add(SIGTERM, on_signal, st);
        st->sigint_id = g_unix_signal_add(SIGINT, on_signal, st);

        st->window = win;
        gtk_window_present(GTK_WINDOW(win));
        async_refresh(st);
    } catch (const std::exception& exc) {
        std::cerr << "ERROR: quick_popover activate failed: " << exc.what() << '\n';
    }
}

}  // namespace

int main(int argc, char** argv) {
    std::string mode = "wifi";
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            std::cout << "Usage: hypr-popover [--mode wifi|bluetooth|audio]\n";
            return 0;
        }
        if (std::strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
            mode = argv[++i];
        } else if (std::strncmp(argv[i], "--mode=", 7) == 0) {
            mode = argv[i] + 7;
        } else {
            std::cerr << "Unknown argument: " << argv[i] << '\n';
            return 2;
        }
    }
    if (mode != "wifi" && mode != "bluetooth" && mode != "audio") {
        std::cerr << "Invalid mode '" << mode << "' (expected wifi, bluetooth, or audio)\n";
        return 2;
    }

    AppState state;
    state.mode = mode;
    state.css_path = exe_dir() / "popover.css";
    state.pid_path = pid_file_path(mode);

    std::string app_id = "org.enkush.quickpopover." + mode;
    GtkApplication* app = gtk_application_new(app_id.c_str(), G_APPLICATION_DEFAULT_FLAGS);
    state.app = app;
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), &state);
    const int status = g_application_run(G_APPLICATION(app), 0, nullptr);
    state.done = true;
    state.tracker.stop_all();
    state.join_workers();
    clear_pid(state.pid_path);
    g_object_unref(app);
    return status;
}
