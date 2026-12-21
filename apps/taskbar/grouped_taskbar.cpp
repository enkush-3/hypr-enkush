// Thread-safe native Waybar CFFI (ABI v2) grouped taskbar for Hyprland 0.53+.
// All GTK widget operations happen strictly on the GTK main thread via g_idle_add.
// IPC thread only reads sockets and publishes immutable state snapshots under mutex.

#include "waybar_cffi_module.h"

#include <gio/gdesktopappinfo.h>
#include <gio/gio.h>
#include <gtk/gtk.h>
#include <json/json.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

extern "C" const size_t wbcffi_version = 2;

namespace {

struct WindowEntry {
  std::string address;
  std::string app_class;
  std::string group_key;
  std::string title;
  int workspace_id = 0;
  std::string workspace_name;
};

struct AppGroup {
  std::string group_key;
  std::string display_class;
  std::vector<WindowEntry> windows;
  bool is_active = false;
  int active_index = -1;
};

std::string to_lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

std::string strip_desktop_suffix(std::string s) {
  const std::string suffix = ".desktop";
  if (s.size() > suffix.size() &&
      to_lower(s.substr(s.size() - suffix.size())) == suffix) {
    s.resize(s.size() - suffix.size());
  }
  return s;
}

std::string get_hypr_socket_path(const char* filename) {
  const char* sig = std::getenv("HYPRLAND_INSTANCE_SIGNATURE");
  if (!sig || !*sig) return {};
  const char* xdg_rt = std::getenv("XDG_RUNTIME_DIR");
  std::string base = (xdg_rt && *xdg_rt) ? xdg_rt : "/tmp";
  return base + "/hypr/" + sig + "/" + filename;
}

int connect_unix_socket(const std::string& path) {
  if (path.empty() || path.size() >= sizeof(sockaddr_un::sun_path)) return -1;
  int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) return -1;
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
  if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
    ::close(fd);
    return -1;
  }
  return fd;
}

std::string hypr_request(const std::string& payload) {
  try {
    std::string path = get_hypr_socket_path(".socket.sock");
    int fd = connect_unix_socket(path);
    if (fd < 0) return {};

    struct timeval tv {};
    tv.tv_sec = 1;
    tv.tv_usec = 0;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    size_t sent = 0;
    while (sent < payload.size()) {
      ssize_t n = ::send(fd, payload.data() + sent, payload.size() - sent, MSG_NOSIGNAL);
      if (n <= 0) {
        ::close(fd);
        return {};
      }
      sent += static_cast<size_t>(n);
    }

    std::string response;
    response.reserve(2048);
    char buf[4096];
    while (true) {
      ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
      if (n > 0) {
        response.append(buf, static_cast<size_t>(n));
        if (response.size() > (2U << 20)) break;  // safety cap 2 MiB
      } else {
        break;
      }
    }
    ::close(fd);
    return response;
  } catch (...) {
    return {};
  }
}

bool parse_json(const std::string& raw, Json::Value& out) {
  if (raw.empty()) return false;
  try {
    Json::CharReaderBuilder builder;
    std::string errs;
    std::istringstream iss(raw);
    return Json::parseFromStream(builder, iss, &out, &errs);
  } catch (...) {
    return false;
  }
}

std::string json_str(const std::string& raw) {
  Json::Value v;
  if (parse_json(raw, v) && v.isString()) return v.asString();
  return raw;
}

struct ClickContext {
  std::string group_key;
  std::vector<std::string> addresses;
  int active_index = -1;
};

void delete_click_context(gpointer data) {
  delete static_cast<ClickContext*>(data);
}

struct TaskbarModule {
  GtkWidget* box = nullptr;
  GtkIconTheme* icon_theme = nullptr;
  int icon_size = 18;
  int last_scale = 1;
  std::string icon_theme_name;
  std::set<std::string> ignore_list;

  std::atomic<bool> running{false};
  std::mutex fd_mu;
  int event_fd = -1;
  std::atomic<bool> idle_queued{false};
  std::atomic<guint> idle_source_id{0};
  std::thread event_thread;

  std::mutex state_mu;
  std::vector<AppGroup> groups;
  std::string active_address;

  // Accessed strictly from GTK main thread.
  std::unordered_map<std::string, std::string> desktop_icon_cache;
  bool desktop_cache_built = false;

  void build_desktop_cache() {
    if (desktop_cache_built) return;
    desktop_cache_built = true;
    GList* infos = g_app_info_get_all();
    for (GList* it = infos; it != nullptr; it = it->next) {
      auto* app = G_APP_INFO(it->data);
      GIcon* icon = g_app_info_get_icon(app);
      if (!icon) continue;
      char* icon_str = g_icon_to_string(icon);
      if (!icon_str) continue;
      std::string ic(icon_str);
      g_free(icon_str);

      const char* id = g_app_info_get_id(app);
      if (id && *id) {
        std::string lid = to_lower(id);
        desktop_icon_cache.emplace(lid, ic);
        desktop_icon_cache.emplace(strip_desktop_suffix(lid), ic);
      }
      if (G_IS_DESKTOP_APP_INFO(app)) {
        auto* dapp = G_DESKTOP_APP_INFO(app);
        const char* wm = g_desktop_app_info_get_startup_wm_class(dapp);
        if (wm && *wm) desktop_icon_cache.emplace(to_lower(wm), ic);
        const char* exec = g_app_info_get_executable(app);
        if (exec && *exec) {
          const char* slash = std::strrchr(exec, '/');
          desktop_icon_cache.emplace(to_lower(slash ? slash + 1 : exec), ic);
        }
      }
    }
    g_list_free_full(infos, g_object_unref);
  }

  GtkWidget* create_icon_widget(const std::string& app_class) {
    build_desktop_cache();
    GtkIconTheme* theme = icon_theme ? icon_theme : gtk_icon_theme_get_default();
    std::string key = to_lower(app_class);
    std::vector<std::string> candidates;

    auto it = desktop_icon_cache.find(key);
    if (it != desktop_icon_cache.end()) candidates.push_back(it->second);
    it = desktop_icon_cache.find(strip_desktop_suffix(key));
    if (it != desktop_icon_cache.end()) candidates.push_back(it->second);
    candidates.push_back(app_class);
    candidates.push_back(key);

    auto dot = key.rfind('.');
    if (dot != std::string::npos && dot + 1 < key.size()) {
      std::string tail = key.substr(dot + 1);
      auto it2 = desktop_icon_cache.find(tail);
      if (it2 != desktop_icon_cache.end()) candidates.push_back(it2->second);
      candidates.push_back(tail);
    }

    int scale = box ? std::max(1, gtk_widget_get_scale_factor(box)) : 1;
    GdkWindow* win = box ? gtk_widget_get_window(box) : nullptr;

    for (const auto& cand : candidates) {
      if (cand.empty()) continue;
      if (cand.front() == '/' && g_file_test(cand.c_str(), G_FILE_TEST_IS_REGULAR)) {
        GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_scale(
            cand.c_str(), icon_size * scale, icon_size * scale, TRUE, nullptr);
        if (pb) {
          cairo_surface_t* surf = gdk_cairo_surface_create_from_pixbuf(pb, scale, win);
          g_object_unref(pb);
          if (surf) {
            GtkWidget* img = gtk_image_new_from_surface(surf);
            cairo_surface_destroy(surf);
            return img;
          }
        }
      }
      GdkPixbuf* pb = gtk_icon_theme_load_icon_for_scale(
          theme, cand.c_str(), icon_size, scale,
          static_cast<GtkIconLookupFlags>(GTK_ICON_LOOKUP_FORCE_SIZE), nullptr);
      if (pb) {
        cairo_surface_t* surf = gdk_cairo_surface_create_from_pixbuf(pb, scale, win);
        g_object_unref(pb);
        if (surf) {
          GtkWidget* img = gtk_image_new_from_surface(surf);
          cairo_surface_destroy(surf);
          return img;
        }
      }
    }

    GtkWidget* fallback = gtk_image_new_from_icon_name(
        "application-x-executable", GTK_ICON_SIZE_MENU);
    gtk_image_set_pixel_size(GTK_IMAGE(fallback), icon_size);
    return fallback;
  }

  void refresh_state_locked_swap() {
    std::string clients_raw = hypr_request("j/clients");
    std::string active_raw = hypr_request("j/activewindow");

    Json::Value active_json;
    std::string active_addr;
    if (parse_json(active_raw, active_json) && active_json.isObject()) {
      if (active_json.isMember("address") && active_json["address"].isString()) {
        active_addr = active_json["address"].asString();
      }
    }

    Json::Value clients_json;
    std::vector<AppGroup> next_groups;
    std::map<std::string, size_t> group_pos;

    if (parse_json(clients_raw, clients_json) && clients_json.isArray()) {
      std::vector<WindowEntry> entries;
      entries.reserve(clients_json.size());
      for (const auto& c : clients_json) {
        if (!c.isObject()) continue;
        bool mapped = !c.isMember("mapped") || !c["mapped"].isBool() || c["mapped"].asBool();
        bool hidden = c.isMember("hidden") && c["hidden"].isBool() && c["hidden"].asBool();
        if (!mapped || hidden) continue;

        std::string cls;
        if (c.isMember("class") && c["class"].isString()) cls = c["class"].asString();
        if (cls.empty() && c.isMember("initialClass") && c["initialClass"].isString()) {
          cls = c["initialClass"].asString();
        }
        if (cls.empty()) continue;

        std::string gkey = to_lower(cls);
        if (ignore_list.count(gkey) > 0) continue;

        WindowEntry we;
        if (c.isMember("address") && c["address"].isString()) we.address = c["address"].asString();
        we.app_class = cls;
        we.group_key = gkey;
        we.title = (c.isMember("title") && c["title"].isString()) ? c["title"].asString() : cls;
        if (c.isMember("workspace") && c["workspace"].isObject()) {
          const auto& ws = c["workspace"];
          if (ws.isMember("id") && ws["id"].isInt()) we.workspace_id = ws["id"].asInt();
          if (ws.isMember("name") && ws["name"].isString()) we.workspace_name = ws["name"].asString();
        }
        if (!we.address.empty()) entries.push_back(std::move(we));
      }

      std::sort(entries.begin(), entries.end(),
                [](const WindowEntry& a, const WindowEntry& b) {
                  if (a.workspace_id != b.workspace_id) return a.workspace_id < b.workspace_id;
                  return a.address < b.address;
                });

      for (auto& we : entries) {
        auto it = group_pos.find(we.group_key);
        if (it == group_pos.end()) {
          size_t idx = next_groups.size();
          group_pos[we.group_key] = idx;
          AppGroup grp;
          grp.group_key = we.group_key;
          grp.display_class = we.app_class;
          next_groups.push_back(std::move(grp));
          it = group_pos.find(we.group_key);
        }
        AppGroup& grp = next_groups[it->second];
        if (!active_addr.empty() && we.address == active_addr) {
          grp.is_active = true;
          grp.active_index = static_cast<int>(grp.windows.size());
        }
        grp.windows.push_back(std::move(we));
      }

      std::sort(next_groups.begin(), next_groups.end(),
                [](const AppGroup& a, const AppGroup& b) {
                  int wa = a.windows.empty() ? 999 : a.windows.front().workspace_id;
                  int wb = b.windows.empty() ? 999 : b.windows.front().workspace_id;
                  if (wa != wb) return wa < wb;
                  return a.group_key < b.group_key;
                });
    }

    std::lock_guard<std::mutex> lock(state_mu);
    active_address = std::move(active_addr);
    groups = std::move(next_groups);
  }

  static gboolean on_button_press(GtkWidget* widget, GdkEventButton* event,
                                  gpointer /*user_data*/) {
    auto* ctx = static_cast<ClickContext*>(g_object_get_data(G_OBJECT(widget), "click-ctx"));
    if (!ctx || ctx->addresses.empty()) return FALSE;

    if (event->button == 1) {
      const int n = static_cast<int>(ctx->addresses.size());
      int target_idx = (ctx->active_index >= 0) ? ((ctx->active_index + 1) % n) : 0;
      hypr_request("dispatch focuswindow address:" + ctx->addresses[target_idx]);
      return TRUE;
    }

    if (event->button == 2) {
      int idx = ctx->active_index >= 0 ? ctx->active_index : 0;
      hypr_request("dispatch closewindow address:" + ctx->addresses[idx]);
      return TRUE;
    }
    return FALSE;
  }

  static gboolean on_scroll(GtkWidget* widget, GdkEventScroll* event,
                            gpointer /*user_data*/) {
    auto* ctx = static_cast<ClickContext*>(g_object_get_data(G_OBJECT(widget), "click-ctx"));
    if (!ctx || ctx->addresses.size() < 2) return FALSE;
    const int n = static_cast<int>(ctx->addresses.size());
    int cur = ctx->active_index >= 0 ? ctx->active_index : 0;
    int target = cur;
    if (event->direction == GDK_SCROLL_UP) {
      target = (cur - 1 + n) % n;
    } else if (event->direction == GDK_SCROLL_DOWN) {
      target = (cur + 1) % n;
    } else if (event->direction == GDK_SCROLL_SMOOTH) {
      if (event->delta_y > 0) target = (cur + 1) % n;
      else if (event->delta_y < 0) target = (cur - 1 + n) % n;
      else return FALSE;
    } else {
      return FALSE;
    }
    hypr_request("dispatch focuswindow address:" + ctx->addresses[target]);
    return TRUE;
  }

  void rebuild_ui() {
    if (!box || !GTK_IS_CONTAINER(box) || !running.load()) return;

    std::vector<AppGroup> snapshot;
    {
      std::lock_guard<std::mutex> lock(state_mu);
      snapshot = groups;
    }

    GList* children = gtk_container_get_children(GTK_CONTAINER(box));
    for (GList* it = children; it != nullptr; it = it->next) {
      GtkWidget* child = GTK_WIDGET(it->data);
      g_signal_handlers_disconnect_by_func(child, reinterpret_cast<gpointer>(on_button_press), nullptr);
      g_signal_handlers_disconnect_by_func(child, reinterpret_cast<gpointer>(on_scroll), nullptr);
      gtk_widget_destroy(child);
    }
    g_list_free(children);

    for (const auto& grp : snapshot) {
      auto* ctx = new ClickContext();
      ctx->group_key = grp.group_key;
      ctx->active_index = grp.active_index;
      for (const auto& w : grp.windows) ctx->addresses.push_back(w.address);

      GtkWidget* btn = gtk_button_new();
      gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
      gtk_widget_set_can_focus(btn, FALSE);
      GtkStyleContext* sc = gtk_widget_get_style_context(btn);
      gtk_style_context_add_class(sc, "task-btn");
      if (grp.is_active) gtk_style_context_add_class(sc, "active");

      GtkWidget* overlay = gtk_overlay_new();
      GtkWidget* icon = create_icon_widget(grp.display_class);
      gtk_widget_set_halign(icon, GTK_ALIGN_CENTER);
      gtk_widget_set_valign(icon, GTK_ALIGN_CENTER);
      if (grp.windows.size() > 1) {
        gtk_widget_set_margin_end(icon, 5);
        gtk_widget_set_margin_bottom(icon, 2);
      }
      gtk_container_add(GTK_CONTAINER(overlay), icon);

      if (grp.windows.size() > 1) {
        std::string badge_txt = std::to_string(grp.windows.size());
        GtkWidget* badge = gtk_label_new(badge_txt.c_str());
        gtk_style_context_add_class(gtk_widget_get_style_context(badge), "task-count");
        gtk_widget_set_halign(badge, GTK_ALIGN_END);
        gtk_widget_set_valign(badge, GTK_ALIGN_END);
        gtk_widget_set_margin_end(badge, 1);
        gtk_widget_set_margin_bottom(badge, 1);
        gtk_overlay_add_overlay(GTK_OVERLAY(overlay), badge);
        gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(overlay), badge, TRUE);
      }

      gtk_container_add(GTK_CONTAINER(btn), overlay);

      std::ostringstream tip;
      tip << grp.display_class;
      if (grp.windows.size() > 1) tip << " (" << grp.windows.size() << ")";
      for (size_t i = 0; i < grp.windows.size(); ++i) {
        const auto& w = grp.windows[i];
        std::string ws_lbl = w.workspace_name.empty() ? std::to_string(w.workspace_id) : w.workspace_name;
        std::string ttl = w.title.size() > 48 ? w.title.substr(0, 45) + "..." : w.title;
        tip << "\n" << (static_cast<int>(i) == grp.active_index ? "* " : "  ")
            << "[" << ws_lbl << "] " << ttl;
      }
      tip << (grp.windows.size() > 1
                  ? "\nClick: cycle next window | Middle-click: close"
                  : "\nClick: focus | Middle-click: close");
      gtk_widget_set_tooltip_text(btn, tip.str().c_str());

      g_object_set_data_full(G_OBJECT(btn), "click-ctx", ctx, delete_click_context);
      gtk_widget_add_events(btn, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
      g_signal_connect(btn, "button-press-event", G_CALLBACK(on_button_press), nullptr);
      g_signal_connect(btn, "scroll-event", G_CALLBACK(on_scroll), nullptr);

      gtk_box_pack_start(GTK_BOX(box), btn, FALSE, FALSE, 0);
    }

    gtk_widget_show_all(box);
  }

  static gboolean on_idle_update(gpointer user_data) {
    auto* mod = static_cast<TaskbarModule*>(user_data);
    if (!mod) return G_SOURCE_REMOVE;
    mod->idle_source_id.store(0);
    mod->idle_queued.store(false);
    if (!mod->running.load()) return G_SOURCE_REMOVE;
    try {
      mod->rebuild_ui();
    } catch (...) {
    }
    return G_SOURCE_REMOVE;
  }

  static void on_scale_or_realize(GtkWidget* widget, gpointer user_data) {
    auto* mod = static_cast<TaskbarModule*>(user_data);
    if (!mod || !mod->running.load() || !widget) return;
    int new_scale = std::max(1, gtk_widget_get_scale_factor(widget));
    if (new_scale != mod->last_scale) {
      mod->last_scale = new_scale;
      mod->schedule_ui_update();
    }
  }

  static void on_scale_factor_notify(GObject* obj, GParamSpec* /*pspec*/, gpointer user_data) {
    on_scale_or_realize(GTK_WIDGET(obj), user_data);
  }

  void schedule_ui_update() {
    if (!running.load()) return;
    bool expected = false;
    if (idle_queued.compare_exchange_strong(expected, true)) {
      guint id = g_idle_add(on_idle_update, this);
      idle_source_id.store(id);
    }
  }

  void run_event_loop() {
    std::string path = get_hypr_socket_path(".socket2.sock");
    char buf[4096];
    std::string pending;

    while (running.load()) {
      try {
        int fd = connect_unix_socket(path);
        if (fd < 0) {
          ::usleep(500000);
          continue;
        }
        {
          std::lock_guard<std::mutex> lock(fd_mu);
          if (!running.load()) {
            ::close(fd);
            break;
          }
          event_fd = fd;
        }
        pending.clear();

        while (running.load()) {
          ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
          if (n < 0 && errno == EINTR) continue;
          if (n <= 0) break;
          pending.append(buf, static_cast<size_t>(n));
          if (pending.size() > 65536) pending.clear();
          bool dirty = false;
          size_t pos = 0;
          while ((pos = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, pos);
            pending.erase(0, pos + 1);
            if (line.rfind("openwindow>>", 0) == 0 ||
                line.rfind("closewindow>>", 0) == 0 ||
                line.rfind("activewindow>>", 0) == 0 ||
                line.rfind("activewindowv2>>", 0) == 0 ||
                line.rfind("movewindow>>", 0) == 0 ||
                line.rfind("movewindowv2>>", 0) == 0 ||
                line.rfind("windowtitle>>", 0) == 0 ||
                line.rfind("windowtitlev2>>", 0) == 0 ||
                line.rfind("workspace>>", 0) == 0 ||
                line.rfind("workspacev2>>", 0) == 0 ||
                line.rfind("changefloatingmode>>", 0) == 0) {
              dirty = true;
            }
          }
          if (dirty && running.load()) {
            refresh_state_locked_swap();
            schedule_ui_update();
          }
        }

        {
          std::lock_guard<std::mutex> lock(fd_mu);
          if (event_fd == fd) event_fd = -1;
        }
        ::close(fd);
        if (running.load()) ::usleep(250000);
      } catch (...) {
        if (running.load()) ::usleep(300000);
      }
    }
  }
};

}  // namespace

extern "C" void* wbcffi_init(const wbcffi_init_info* init_info,
                             const wbcffi_config_entry* config_entries,
                             size_t config_entries_len) {
  try {
    if (!init_info || !init_info->get_root_widget) return nullptr;
    auto* mod = new TaskbarModule();

    for (size_t i = 0; i < config_entries_len; ++i) {
      if (!config_entries[i].key || !config_entries[i].value) continue;
      std::string k = config_entries[i].key;
      std::string v = config_entries[i].value;
      if (k == "icon-size") {
        Json::Value jv;
        if (parse_json(v, jv) && jv.isInt()) {
          mod->icon_size = std::max(12, std::min(48, jv.asInt()));
        }
      } else if (k == "icon-theme") {
        mod->icon_theme_name = json_str(v);
      } else if (k == "ignore-list") {
        Json::Value jv;
        if (parse_json(v, jv) && jv.isArray()) {
          for (const auto& item : jv) {
            if (item.isString()) mod->ignore_list.insert(to_lower(item.asString()));
          }
        }
      }
    }

    if (!mod->icon_theme_name.empty()) {
      mod->icon_theme = gtk_icon_theme_new();
      gtk_icon_theme_set_custom_theme(mod->icon_theme, mod->icon_theme_name.c_str());
    }

    GtkContainer* root = init_info->get_root_widget(init_info->obj);
    if (!root) {
      if (mod->icon_theme) g_object_unref(mod->icon_theme);
      delete mod;
      return nullptr;
    }

    mod->box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_widget_set_name(mod->box, "grouped-taskbar");
    gtk_style_context_add_class(gtk_widget_get_style_context(mod->box), "grouped-taskbar");
    gtk_container_add(root, mod->box);
    mod->last_scale = std::max(1, gtk_widget_get_scale_factor(mod->box));
    g_signal_connect(mod->box, "realize", G_CALLBACK(TaskbarModule::on_scale_or_realize), mod);
    g_signal_connect(mod->box, "notify::scale-factor",
                     G_CALLBACK(TaskbarModule::on_scale_factor_notify), mod);

    mod->running.store(true);
    mod->refresh_state_locked_swap();
    mod->rebuild_ui();
    try {
      mod->event_thread = std::thread([mod]() { mod->run_event_loop(); });
    } catch (...) {
      mod->running.store(false);
      g_signal_handlers_disconnect_by_data(mod->box, mod);
      if (mod->icon_theme) g_object_unref(mod->icon_theme);
      delete mod;
      return nullptr;
    }
    return mod;
  } catch (...) {
    return nullptr;
  }
}

extern "C" void wbcffi_deinit(void* instance) {
  auto* mod = static_cast<TaskbarModule*>(instance);
  if (!mod) return;
  try {
    mod->running.store(false);
    {
      std::lock_guard<std::mutex> lock(mod->fd_mu);
      if (mod->event_fd >= 0) ::shutdown(mod->event_fd, SHUT_RDWR);
    }
    if (mod->event_thread.joinable()) mod->event_thread.join();

    guint idle_id = mod->idle_source_id.exchange(0);
    if (idle_id != 0) g_source_remove(idle_id);

    if (mod->box && GTK_IS_CONTAINER(mod->box)) {
      g_signal_handlers_disconnect_by_data(mod->box, mod);
      GList* children = gtk_container_get_children(GTK_CONTAINER(mod->box));
      for (GList* it = children; it != nullptr; it = it->next) {
        GtkWidget* child = GTK_WIDGET(it->data);
        g_signal_handlers_disconnect_by_func(
            child, reinterpret_cast<gpointer>(TaskbarModule::on_button_press), nullptr);
        g_signal_handlers_disconnect_by_func(
            child, reinterpret_cast<gpointer>(TaskbarModule::on_scroll), nullptr);
      }
      g_list_free(children);
    }
    if (mod->icon_theme) {
      g_object_unref(mod->icon_theme);
      mod->icon_theme = nullptr;
    }
    delete mod;
  } catch (...) {
  }
}

extern "C" void wbcffi_update(void* instance) {
  auto* mod = static_cast<TaskbarModule*>(instance);
  if (!mod || !mod->running.load()) return;
  try {
    mod->rebuild_ui();
  } catch (...) {
  }
}

extern "C" void wbcffi_refresh(void* instance, int /*signal*/) {
  auto* mod = static_cast<TaskbarModule*>(instance);
  if (!mod || !mod->running.load()) return;
  try {
    mod->refresh_state_locked_swap();
    mod->rebuild_ui();
  } catch (...) {
  }
}

extern "C" void wbcffi_doaction(void* /*instance*/, const char* /*action_name*/) {}
