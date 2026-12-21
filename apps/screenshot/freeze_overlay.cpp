// Native C++ GTK4 + gtk4-layer-shell freeze-frame screenshot region selector.
// Displays a pre-captured grim PNG pinned to OVERLAY without freezing the compositor.

#include <cairo/cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib-unix.h>
#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>
#include <json/json.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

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

std::array<double, 3> load_accent_rgb(const fs::path& app_dir) {
    std::array<double, 3> fallback = {0.486, 0.227, 0.929};  // #7C3AED
    std::vector<fs::path> candidates;
    if (const char* home = std::getenv("HOME"); home && *home) {
        candidates.push_back(fs::path(home) / ".config/hypr/runtime-config.json");
    }
    candidates.push_back(app_dir / "../../.config/hypr/runtime-config.json");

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
        if (root.isObject() && root["theme"].isObject() && root["theme"]["palette"].isObject()) {
            const Json::Value& prim = root["theme"]["palette"]["primary"];
            if (prim.isString()) {
                std::string hex = prim.asString();
                if (!hex.empty() && hex[0] == '#') {
                    hex.erase(0, 1);
                }
                if (hex.size() == 6) {
                    char* stop = nullptr;
                    const unsigned long val = std::strtoul(hex.c_str(), &stop, 16);
                    if (stop && *stop == '\0') {
                        return {
                            static_cast<double>((val >> 16) & 0xFF) / 255.0,
                            static_cast<double>((val >> 8) & 0xFF) / 255.0,
                            static_cast<double>(val & 0xFF) / 255.0,
                        };
                    }
                }
            }
        }
        break;
    }
    return fallback;
}

struct Rect {
    double x = 0.0;
    double y = 0.0;
    double w = 0.0;
    double h = 0.0;
};

struct AppState {
    fs::path image_path;
    fs::path out_path;
    std::array<double, 3> accent_rgb{0.486, 0.227, 0.929};
    int exit_code = 130;  // canceled unless capture succeeds
    double start_x = 0.0;
    double start_y = 0.0;
    double cur_x = 0.0;
    double cur_y = 0.0;
    int img_w = 1;
    int img_h = 1;
    bool dragging = false;
    bool done = false;
    GdkPixbuf* pixbuf = nullptr;
    GtkApplication* app = nullptr;
    GtkWidget* win = nullptr;
    GtkWidget* area = nullptr;
    guint sigterm_id = 0;
    guint sigint_id = 0;
};

Rect current_rect(const AppState* st) {
    return {
        std::min(st->start_x, st->cur_x),
        std::min(st->start_y, st->cur_y),
        std::abs(st->cur_x - st->start_x),
        std::abs(st->cur_y - st->start_y),
    };
}

void finish_app(AppState* st, int code) {
    if (st->done) {
        return;
    }
    st->done = true;
    st->exit_code = code;
    if (st->sigterm_id != 0) {
        g_source_remove(st->sigterm_id);
        st->sigterm_id = 0;
    }
    if (st->sigint_id != 0) {
        g_source_remove(st->sigint_id);
        st->sigint_id = 0;
    }
    g_application_quit(G_APPLICATION(st->app));
}

bool crop_and_save(AppState* st, const Rect* rect) {
    if (!st->pixbuf) {
        return false;
    }
    try {
        std::error_code ec;
        if (st->out_path.has_parent_path()) {
            fs::create_directories(st->out_path.parent_path(), ec);
        }
        GError* err = nullptr;
        if (!rect) {
            if (!gdk_pixbuf_save(st->pixbuf, st->out_path.c_str(), "png", &err, nullptr)) {
                std::cerr << "ERROR: failed to save screenshot: " << (err ? err->message : "unknown") << '\n';
                if (err) {
                    g_error_free(err);
                }
                return false;
            }
            return true;
        }
        if (rect->w < 3.0 || rect->h < 3.0 || !st->area) {
            return false;
        }
        const double ww = std::max(1.0, static_cast<double>(gtk_widget_get_width(st->area)));
        const double wh = std::max(1.0, static_cast<double>(gtk_widget_get_height(st->area)));
        const double sx = static_cast<double>(st->img_w) / ww;
        const double sy = static_cast<double>(st->img_h) / wh;
        const int left = std::max(0, std::min(st->img_w - 1, static_cast<int>(std::llround(rect->x * sx))));
        const int top = std::max(0, std::min(st->img_h - 1, static_cast<int>(std::llround(rect->y * sy))));
        const int right = std::max(left + 1, std::min(st->img_w, static_cast<int>(std::llround((rect->x + rect->w) * sx))));
        const int bottom = std::max(top + 1, std::min(st->img_h, static_cast<int>(std::llround((rect->y + rect->h) * sy))));
        const int cw = right - left;
        const int ch = bottom - top;

        GdkPixbuf* sub = gdk_pixbuf_new_subpixbuf(st->pixbuf, left, top, cw, ch);
        if (!sub) {
            return false;
        }
        const gboolean ok = gdk_pixbuf_save(sub, st->out_path.c_str(), "png", &err, nullptr);
        g_object_unref(sub);
        if (!ok) {
            std::cerr << "ERROR: failed to save screenshot: " << (err ? err->message : "unknown") << '\n';
            if (err) {
                g_error_free(err);
            }
            return false;
        }
        return true;
    } catch (const std::exception& exc) {
        std::cerr << "ERROR: failed to save screenshot: " << exc.what() << '\n';
        return false;
    }
}

void on_draw(GtkDrawingArea*, cairo_t* cr, int width, int height, gpointer user_data) {
    try {
        auto* st = static_cast<AppState*>(user_data);
        const double r = st->accent_rgb[0];
        const double g = st->accent_rgb[1];
        const double b = st->accent_rgb[2];

        if (!st->dragging) {
            cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.22);
            cairo_rectangle(cr, 0.0, 0.0, width, height);
            cairo_fill(cr);

            const char* msg = "Drag to select  |  Enter Full  |  Super+C / Esc Cancel";
            cairo_select_font_face(cr, "JetBrainsMono Nerd Font", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
            cairo_set_font_size(cr, 13.0);
            cairo_text_extents_t ext{};
            cairo_text_extents(cr, msg, &ext);
            const double pad_x = 14.0;
            const double pad_y = 8.0;
            const double bx = (width - ext.width) / 2.0 - pad_x;
            const double by = 20.0;
            const double bw = ext.width + pad_x * 2.0;
            const double bh = ext.height + pad_y * 2.0;
            cairo_set_source_rgba(cr, 0.06, 0.07, 0.12, 0.86);
            cairo_rectangle(cr, bx, by, bw, bh);
            cairo_fill(cr);
            cairo_set_source_rgba(cr, r, g, b, 0.95);
            cairo_set_line_width(cr, 1.5);
            cairo_rectangle(cr, bx, by, bw, bh);
            cairo_stroke(cr);
            cairo_set_source_rgba(cr, 0.95, 0.96, 0.98, 1.0);
            cairo_move_to(cr, bx + pad_x, by + pad_y + ext.height - 1.0);
            cairo_show_text(cr, msg);
            return;
        }

        const Rect rect = current_rect(st);
        cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.42);
        cairo_rectangle(cr, 0.0, 0.0, width, rect.y);
        cairo_rectangle(cr, 0.0, rect.y + rect.h, width, height - (rect.y + rect.h));
        cairo_rectangle(cr, 0.0, rect.y, rect.x, rect.h);
        cairo_rectangle(cr, rect.x + rect.w, rect.y, width - (rect.x + rect.w), rect.h);
        cairo_fill(cr);

        cairo_set_source_rgba(cr, r, g, b, 1.0);
        cairo_set_line_width(cr, 2.0);
        cairo_rectangle(cr, rect.x, rect.y, rect.w, rect.h);
        cairo_stroke(cr);

        if (st->area && rect.w >= 10.0 && rect.h >= 10.0) {
            const double ww = std::max(1.0, static_cast<double>(gtk_widget_get_width(st->area)));
            const double wh = std::max(1.0, static_cast<double>(gtk_widget_get_height(st->area)));
            const int pw = static_cast<int>(std::llround(rect.w * (static_cast<double>(st->img_w) / ww)));
            const int ph = static_cast<int>(std::llround(rect.h * (static_cast<double>(st->img_h) / wh)));
            std::string label = std::to_string(pw) + " x " + std::to_string(ph);
            cairo_select_font_face(cr, "JetBrainsMono Nerd Font", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
            cairo_set_font_size(cr, 12.0);
            cairo_text_extents_t ext{};
            cairo_text_extents(cr, label.c_str(), &ext);
            const double lx = rect.x;
            const double ly = rect.y >= 28.0 ? rect.y - 24.0 : rect.y + 6.0;
            cairo_set_source_rgba(cr, 0.06, 0.07, 0.12, 0.88);
            cairo_rectangle(cr, lx, ly, ext.width + 12.0, 20.0);
            cairo_fill(cr);
            cairo_set_source_rgba(cr, 0.95, 0.96, 0.98, 1.0);
            cairo_move_to(cr, lx + 6.0, ly + 14.0);
            cairo_show_text(cr, label.c_str());
        }
    } catch (const std::exception&) {
    }
}

void on_drag_begin(GtkGestureDrag*, double x, double y, gpointer user_data) {
    auto* st = static_cast<AppState*>(user_data);
    st->start_x = st->cur_x = x;
    st->start_y = st->cur_y = y;
    st->dragging = true;
    if (st->area) {
        gtk_widget_queue_draw(st->area);
    }
}

void on_drag_update(GtkGestureDrag*, double dx, double dy, gpointer user_data) {
    auto* st = static_cast<AppState*>(user_data);
    st->cur_x = st->start_x + dx;
    st->cur_y = st->start_y + dy;
    if (st->area) {
        gtk_widget_queue_draw(st->area);
    }
}

void on_drag_end(GtkGestureDrag*, double dx, double dy, gpointer user_data) {
    auto* st = static_cast<AppState*>(user_data);
    st->cur_x = st->start_x + dx;
    st->cur_y = st->start_y + dy;
    const Rect rect = current_rect(st);
    st->dragging = false;
    if (rect.w >= 5.0 && rect.h >= 5.0 && crop_and_save(st, &rect)) {
        finish_app(st, 0);
    } else if (st->area) {
        gtk_widget_queue_draw(st->area);
    }
}

void on_rclick(GtkGestureClick*, int, double, double, gpointer user_data) {
    finish_app(static_cast<AppState*>(user_data), 130);
}

gboolean on_key_pressed(GtkEventControllerKey*, guint keyval, guint, GdkModifierType state, gpointer user_data) {
    try {
        auto* st = static_cast<AppState*>(user_data);
        const bool super_held = (state & GDK_SUPER_MASK) != 0;
        if (keyval == GDK_KEY_Escape || (super_held && (keyval == GDK_KEY_c || keyval == GDK_KEY_C))) {
            finish_app(st, 130);
            return TRUE;
        }
        if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter ||
            keyval == GDK_KEY_f || keyval == GDK_KEY_F) {
            finish_app(st, crop_and_save(st, nullptr) ? 0 : 1);
            return TRUE;
        }
    } catch (const std::exception&) {
    }
    return FALSE;
}

gboolean on_signal(gpointer user_data) {
    finish_app(static_cast<AppState*>(user_data), 130);
    return G_SOURCE_REMOVE;
}

void on_activate(GtkApplication* app, gpointer user_data) {
    try {
        auto* st = static_cast<AppState*>(user_data);
        if (st->win) {
            return;
        }
        GError* err = nullptr;
        st->pixbuf = gdk_pixbuf_new_from_file(st->image_path.c_str(), &err);
        if (!st->pixbuf) {
            std::cerr << "ERROR: failed to open frozen screenshot " << st->image_path << ": "
                      << (err ? err->message : "unknown") << '\n';
            if (err) {
                g_error_free(err);
            }
            finish_app(st, 1);
            return;
        }
        st->img_w = std::max(1, gdk_pixbuf_get_width(st->pixbuf));
        st->img_h = std::max(1, gdk_pixbuf_get_height(st->pixbuf));

        GtkWidget* win = gtk_application_window_new(app);
        gtk_window_set_title(GTK_WINDOW(win), "Screenshot Freeze");
        gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
        gtk_widget_set_cursor_from_name(win, "crosshair");

        if (gtk_layer_is_supported()) {
            gtk_layer_init_for_window(GTK_WINDOW(win));
            gtk_layer_set_layer(GTK_WINDOW(win), GTK_LAYER_SHELL_LAYER_OVERLAY);
            gtk_layer_set_namespace(GTK_WINDOW(win), "hypr-screenshot-freeze");
            gtk_layer_set_exclusive_zone(GTK_WINDOW(win), -1);
            gtk_layer_set_anchor(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_TOP, TRUE);
            gtk_layer_set_anchor(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
            gtk_layer_set_anchor(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
            gtk_layer_set_anchor(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
            gtk_layer_set_keyboard_mode(GTK_WINDOW(win), GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);
        } else {
            gtk_window_fullscreen(GTK_WINDOW(win));
        }

        GtkWidget* overlay = gtk_overlay_new();
        GtkWidget* picture = gtk_picture_new_for_filename(st->image_path.c_str());
        gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_FILL);
        gtk_picture_set_can_shrink(GTK_PICTURE(picture), TRUE);
        gtk_overlay_set_child(GTK_OVERLAY(overlay), picture);

        GtkWidget* area = gtk_drawing_area_new();
        gtk_widget_set_hexpand(area, TRUE);
        gtk_widget_set_vexpand(area, TRUE);
        gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), on_draw, st, nullptr);
        gtk_overlay_add_overlay(GTK_OVERLAY(overlay), area);
        st->area = area;

        GtkGesture* drag = gtk_gesture_drag_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag), 1);
        g_signal_connect(drag, "drag-begin", G_CALLBACK(on_drag_begin), st);
        g_signal_connect(drag, "drag-update", G_CALLBACK(on_drag_update), st);
        g_signal_connect(drag, "drag-end", G_CALLBACK(on_drag_end), st);
        gtk_widget_add_controller(area, GTK_EVENT_CONTROLLER(drag));

        GtkGesture* rclick = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rclick), 3);
        g_signal_connect(rclick, "pressed", G_CALLBACK(on_rclick), st);
        gtk_widget_add_controller(area, GTK_EVENT_CONTROLLER(rclick));

        GtkEventController* key_ctrl = gtk_event_controller_key_new();
        g_signal_connect(key_ctrl, "key-pressed", G_CALLBACK(on_key_pressed), st);
        gtk_widget_add_controller(win, key_ctrl);

        st->sigterm_id = g_unix_signal_add(SIGTERM, on_signal, st);
        st->sigint_id = g_unix_signal_add(SIGINT, on_signal, st);

        g_signal_connect_data(
            win,
            "close-request",
            G_CALLBACK(+[](GtkWindow*, gpointer d) -> gboolean {
                finish_app(static_cast<AppState*>(d), 130);
                return TRUE;
            }),
            st,
            nullptr,
            G_CONNECT_DEFAULT
        );

        gtk_window_set_child(GTK_WINDOW(win), overlay);
        st->win = win;
        gtk_window_present(GTK_WINDOW(win));
    } catch (const std::exception& exc) {
        std::cerr << "ERROR: freeze_overlay activate failed: " << exc.what() << '\n';
    }
}

}  // namespace

int main(int argc, char** argv) {
    AppState state;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            std::cout << "Usage: hypr-freeze-overlay --image <path> --out <path>\n";
            return 0;
        }
        if (std::strcmp(argv[i], "--image") == 0 && i + 1 < argc) {
            state.image_path = argv[++i];
        } else if (std::strncmp(argv[i], "--image=", 8) == 0) {
            state.image_path = argv[i] + 8;
        } else if (std::strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
            state.out_path = argv[++i];
        } else if (std::strncmp(argv[i], "--out=", 6) == 0) {
            state.out_path = argv[i] + 6;
        } else {
            std::cerr << "Unknown argument: " << argv[i] << '\n';
            return 2;
        }
    }
    if (state.image_path.empty() || state.out_path.empty()) {
        std::cerr << "Usage: hypr-freeze-overlay --image <path> --out <path>\n";
        return 2;
    }

    state.accent_rgb = load_accent_rgb(exe_dir());
    GtkApplication* app = gtk_application_new("org.enkush.screenshotfreeze", G_APPLICATION_DEFAULT_FLAGS);
    state.app = app;
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), &state);
    g_application_run(G_APPLICATION(app), 0, nullptr);
    if (state.pixbuf) {
        g_object_unref(state.pixbuf);
        state.pixbuf = nullptr;
    }
    g_object_unref(app);
    return state.exit_code;
}
