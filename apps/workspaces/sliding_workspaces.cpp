// Thread-safe event-driven Waybar CFFI (ABI v2) sliding 5-workspace strip.
// Always shows strictly 5 consecutive workspaces:
//   end = max(5, cur), start = end - 4
//   e.g. 1..5 -> 1 2 3 4 5, 6 -> 2 3 4 5 6, 8 -> 4 5 6 7 8, 10 -> 6 7 8 9 10.

#include "waybar_cffi_module.h"

#include <gtk/gtk.h>
#include <json/json.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>

extern "C" const size_t wbcffi_version = 2;

namespace {

std::pair<int, int> compute_window(int cur) {
  int c = std::max(1, cur);
  int end = std::max(5, c);
  int start = end - 4;
  return {start, end};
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
    char buf[4096];
    while (true) {
      ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
      if (n > 0) {
        response.append(buf, static_cast<size_t>(n));
        if (response.size() > (1U << 20)) break;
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

struct WorkspacesModule {
  GtkWidget* box = nullptr;
  GtkWidget* buttons[5] = {nullptr, nullptr, nullptr, nullptr, nullptr};
  int button_ws_id[5] = {1, 2, 3, 4, 5};

  std::atomic<bool> running{false};
  std::mutex fd_mu;
  int event_fd = -1;
  std::atomic<bool> idle_queued{false};
  std::atomic<guint> idle_source_id{0};
  std::thread event_thread;

  std::mutex state_mu;
  int current_ws = 1;
  std::set<int> occupied;
  int urgent_ws = -1;

  void refresh_state() {
    int cur = 1;
    std::set<int> occ;
    int urg = -1;

    Json::Value aw;
    if (parse_json(hypr_request("j/activeworkspace"), aw) && aw.isObject()) {
      if (aw.isMember("id") && aw["id"].isInt()) cur = std::max(1, aw["id"].asInt());
    }
    Json::Value ws_list;
    if (parse_json(hypr_request("j/workspaces"), ws_list) && ws_list.isArray()) {
      for (const auto& w : ws_list) {
        if (!w.isObject()) continue;
        int id = (w.isMember("id") && w["id"].isInt()) ? w["id"].asInt() : 0;
        int win_cnt = (w.isMember("windows") && w["windows"].isInt()) ? w["windows"].asInt() : 0;
        if (id >= 1 && win_cnt > 0) occ.insert(id);
      }
    }

    std::lock_guard<std::mutex> lock(state_mu);
    current_ws = cur;
    occupied = std::move(occ);
    if (urg >= 1) urgent_ws = urg;
    if (urgent_ws == cur) urgent_ws = -1;
  }

  void update_ui() {
    if (!box || !running.load()) return;
    int cur = 1;
    std::set<int> occ;
    int urg = -1;
    {
      std::lock_guard<std::mutex> lock(state_mu);
      cur = current_ws;
      occ = occupied;
      urg = urgent_ws;
    }

    auto [start, end] = compute_window(cur);
    (void)end;
    for (int i = 0; i < 5; ++i) {
      int ws_id = start + i;
      button_ws_id[i] = ws_id;
      GtkWidget* btn = buttons[i];
      if (!btn) continue;
      gtk_button_set_label(GTK_BUTTON(btn), std::to_string(ws_id).c_str());
      GtkStyleContext* sc = gtk_widget_get_style_context(btn);
      gtk_style_context_remove_class(sc, "active");
      gtk_style_context_remove_class(sc, "occupied");
      gtk_style_context_remove_class(sc, "empty");
      gtk_style_context_remove_class(sc, "urgent");

      if (ws_id == cur) {
        gtk_style_context_add_class(sc, "active");
      } else if (occ.count(ws_id) > 0) {
        gtk_style_context_add_class(sc, "occupied");
      } else {
        gtk_style_context_add_class(sc, "empty");
      }
      if (ws_id == urg && ws_id != cur) {
        gtk_style_context_add_class(sc, "urgent");
      }
    }
  }

  static gboolean on_ws_click(GtkWidget* widget, GdkEventButton* event, gpointer user_data) {
    auto* mod = static_cast<WorkspacesModule*>(user_data);
    if (!mod || event->button != 1) return FALSE;
    int slot = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(widget), "ws-slot"));
    if (slot >= 0 && slot < 5) {
      hypr_request("dispatch workspace " + std::to_string(mod->button_ws_id[slot]));
    }
    return TRUE;
  }

  static gboolean on_ws_scroll(GtkWidget* /*widget*/, GdkEventScroll* event, gpointer /*user_data*/) {
    if (event->direction == GDK_SCROLL_UP) {
      hypr_request("dispatch workspace e+1");
      return TRUE;
    }
    if (event->direction == GDK_SCROLL_DOWN) {
      hypr_request("dispatch workspace e-1");
      return TRUE;
    }
    if (event->direction == GDK_SCROLL_SMOOTH) {
      if (event->delta_y < 0) {
        hypr_request("dispatch workspace e+1");
        return TRUE;
      }
      if (event->delta_y > 0) {
        hypr_request("dispatch workspace e-1");
        return TRUE;
      }
    }
    return FALSE;
  }

  static gboolean on_idle_update(gpointer user_data) {
    auto* mod = static_cast<WorkspacesModule*>(user_data);
    if (!mod) return G_SOURCE_REMOVE;
    mod->idle_source_id.store(0);
    mod->idle_queued.store(false);
    if (!mod->running.load()) return G_SOURCE_REMOVE;
    try {
      mod->update_ui();
    } catch (...) {
    }
    return G_SOURCE_REMOVE;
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
            if (line.rfind("workspace>>", 0) == 0 ||
                line.rfind("workspacev2>>", 0) == 0 ||
                line.rfind("createworkspace>>", 0) == 0 ||
                line.rfind("destroyworkspace>>", 0) == 0 ||
                line.rfind("movewindow>>", 0) == 0 ||
                line.rfind("openwindow>>", 0) == 0 ||
                line.rfind("closewindow>>", 0) == 0 ||
                line.rfind("urgent>>", 0) == 0) {
              dirty = true;
            }
          }
          if (dirty && running.load()) {
            refresh_state();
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
                             const wbcffi_config_entry* /*config_entries*/,
                             size_t /*config_entries_len*/) {
  try {
    if (!init_info || !init_info->get_root_widget) return nullptr;
    GtkContainer* root = init_info->get_root_widget(init_info->obj);
    if (!root) return nullptr;

    auto* mod = new WorkspacesModule();
    mod->box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_name(mod->box, "workspaces");
    gtk_style_context_add_class(gtk_widget_get_style_context(mod->box), "workspaces");
    gtk_widget_add_events(mod->box, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
    g_signal_connect(mod->box, "scroll-event", G_CALLBACK(WorkspacesModule::on_ws_scroll), mod);

    for (int i = 0; i < 5; ++i) {
      GtkWidget* btn = gtk_button_new_with_label(std::to_string(i + 1).c_str());
      gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
      gtk_widget_set_can_focus(btn, FALSE);
      g_object_set_data(G_OBJECT(btn), "ws-slot", GINT_TO_POINTER(i));
      gtk_widget_add_events(btn, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
      g_signal_connect(btn, "button-press-event", G_CALLBACK(WorkspacesModule::on_ws_click), mod);
      g_signal_connect(btn, "scroll-event", G_CALLBACK(WorkspacesModule::on_ws_scroll), mod);
      mod->buttons[i] = btn;
      gtk_box_pack_start(GTK_BOX(mod->box), btn, FALSE, FALSE, 0);
    }

    gtk_container_add(root, mod->box);
    gtk_widget_show_all(mod->box);

    mod->running.store(true);
    mod->refresh_state();
    mod->update_ui();
    try {
      mod->event_thread = std::thread([mod]() { mod->run_event_loop(); });
    } catch (...) {
      mod->running.store(false);
      g_signal_handlers_disconnect_by_data(mod->box, mod);
      for (int i = 0; i < 5; ++i) {
        if (mod->buttons[i]) g_signal_handlers_disconnect_by_data(mod->buttons[i], mod);
      }
      delete mod;
      return nullptr;
    }
    return mod;
  } catch (...) {
    return nullptr;
  }
}

extern "C" void wbcffi_deinit(void* instance) {
  auto* mod = static_cast<WorkspacesModule*>(instance);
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

    if (mod->box) {
      g_signal_handlers_disconnect_by_data(mod->box, mod);
    }
    for (int i = 0; i < 5; ++i) {
      if (mod->buttons[i]) g_signal_handlers_disconnect_by_data(mod->buttons[i], mod);
    }
    delete mod;
  } catch (...) {
  }
}

extern "C" void wbcffi_update(void* instance) {
  auto* mod = static_cast<WorkspacesModule*>(instance);
  if (!mod || !mod->running.load()) return;
  try {
    mod->update_ui();
  } catch (...) {
  }
}

extern "C" void wbcffi_refresh(void* instance, int /*signal*/) {
  auto* mod = static_cast<WorkspacesModule*>(instance);
  if (!mod || !mod->running.load()) return;
  try {
    mod->refresh_state();
    mod->update_ui();
  } catch (...) {
  }
}

extern "C" void wbcffi_doaction(void* /*instance*/, const char* /*action_name*/) {}
