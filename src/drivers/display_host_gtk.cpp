// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2027 Markus Sunela
// The host window in GTK 3 (--screen gtk): host_panel_layout() in a homogeneous
// GtkGrid, the screen and the drawn widgets painted with cairo, the other
// buttons GtkButtons.
#ifdef HOST_SCREEN_GTK
#include "drivers/display_host.h"
#include <gtk/gtk.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr int w = Screen::width, h = Screen::height;

class CairoPainter : public HostPainter {
public:
    explicit CairoPainter(cairo_t* cr) : cr(cr) {}
    void circle(double x, double y, double r, HostColour fill) override {
        cairo_new_path(cr);
        cairo_arc(cr, x, y, r, 0, 2 * M_PI);
        fill_with(fill);
    }
    void arc(double x, double y, double r, double from, double to, double width, HostColour colour) override {
        cairo_new_path(cr);
        cairo_arc(cr, x, y, r, from, to);
        cairo_set_line_width(cr, width);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
        stroke_with(colour);
    }
    void line(double x0, double y0, double x1, double y1, double width, HostColour colour) override {
        cairo_new_path(cr);
        cairo_move_to(cr, x0, y0);
        cairo_line_to(cr, x1, y1);
        cairo_set_line_width(cr, width);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        stroke_with(colour);
    }
    void rect(double x, double y, double rw, double rh, double radius, HostColour fill) override {
        if (rw <= 0 || rh <= 0) return;
        radius = std::min(radius, std::min(rw, rh) / 2);
        cairo_new_path(cr);
        cairo_arc(cr, x + rw - radius, y + radius, radius, -M_PI / 2, 0);
        cairo_arc(cr, x + rw - radius, y + rh - radius, radius, 0, M_PI / 2);
        cairo_arc(cr, x + radius, y + rh - radius, radius, M_PI / 2, M_PI);
        cairo_arc(cr, x + radius, y + radius, radius, M_PI, 3 * M_PI / 2);
        cairo_close_path(cr);
        fill_with(fill);
    }
    void triangle(double x0, double y0, double x1, double y1, double x2, double y2, HostColour fill) override {
        cairo_new_path(cr);
        cairo_move_to(cr, x0, y0);
        cairo_line_to(cr, x1, y1);
        cairo_line_to(cr, x2, y2);
        cairo_close_path(cr);
        fill_with(fill);
    }
    void text(double x, double y, double tw, double th, const std::string& text, double size, HostColour colour) override {
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_text_extents_t ext;
        for (size = std::max(1.0, std::floor(size));; --size) {
            cairo_set_font_size(cr, size);
            cairo_text_extents(cr, text.c_str(), &ext);
            if (ext.x_advance <= tw || size <= 7) break;
        }
        cairo_font_extents_t font;
        cairo_font_extents(cr, &font);
        cairo_move_to(cr, x + (tw - ext.x_advance) / 2, y + (th + font.ascent - font.descent) / 2);
        cairo_set_source_rgb(cr, colour.r, colour.g, colour.b);
        cairo_show_text(cr, text.c_str());
    }
private:
    void fill_with(HostColour c) { cairo_set_source_rgb(cr, c.r, c.g, c.b); cairo_fill(cr); }
    void stroke_with(HostColour c) { cairo_set_source_rgb(cr, c.r, c.g, c.b); cairo_stroke(cr); }
    cairo_t* cr;
};

struct Button {
    GtkWidget* label;
    GtkCssProvider* css;
    HostPanelItem item;
    std::string text, colour, style; // its unfitted label, its colour rule, the style loaded
    int px = 12, width = 0, height = 0;
};

void restyle(Button& b) {
    const std::string css = b.colour + "button label { font-size: " + std::to_string(b.px) + "px; }";
    if (css != b.style) gtk_css_provider_load_from_data(b.css, (b.style = css).c_str(), -1, nullptr);
}

// The label fitted to the button's size (host_fit_label), measured with its own Pango context.
void fit(Button& b) {
    PangoLayout* layout = gtk_widget_create_pango_layout(b.label, nullptr);
    PangoFontDescription* font = pango_font_description_copy(pango_context_get_font_description(pango_layout_get_context(layout)));
    const std::string text = host_fit_label(b.text, b.width - 8, b.height - 2, [&](const std::string& line, int px) {
        pango_font_description_set_absolute_size(font, px * PANGO_SCALE);
        pango_layout_set_font_description(layout, font);
        pango_layout_set_text(layout, line.c_str(), -1);
        int width = 0;
        pango_layout_get_pixel_size(layout, &width, nullptr);
        return double(width);
    }, b.px);
    pango_font_description_free(font);
    g_object_unref(layout);
    gtk_label_set_text(GTK_LABEL(b.label), text.c_str());
    restyle(b);
}

std::string hex(HostColour c) {
    char text[8];
    std::snprintf(text, sizeof text, "#%02x%02x%02x", int(c.r * 255 + 0.5), int(c.g * 255 + 0.5), int(c.b * 255 + 0.5));
    return text;
}

HostDrawn& drawn_of(gpointer data) { return *static_cast<HostDrawn*>(data); }
double width_of(GtkWidget* widget) { return gtk_widget_get_allocated_width(widget); }
double height_of(GtkWidget* widget) { return gtk_widget_get_allocated_height(widget); }

class GtkHostWindow : public HostWindow {
public:
    ~GtkHostWindow() override { stop(); }
private:
    struct Posted { GtkHostWindow* window; Task task; };

    void run_window() override {
        gtk_disable_setlocale(); // the app keeps the C locale
        int argc = 0;
        g_set_prgname(app_id.c_str()); // the window class and the Wayland app id
        if (!gtk_init_check(&argc, nullptr)) throw std::runtime_error("No display (--headless runs without one)");
        build();
        {
            Shown shown(*this);
            gtk_main();
        }
        if (window) gtk_widget_destroy(window);
        while (g_main_context_iteration(nullptr, FALSE)) {} // tasks posted before the loop ended: nothing to do
        for (auto& b : buttons) g_object_unref(b.css);
    }

    bool post_locked(Task task) override {
        g_idle_add([](gpointer data) {
            auto* posted = static_cast<Posted*>(data);
            posted->window->run_task(posted->task);
            return gboolean(G_SOURCE_REMOVE);
        }, &posts[size_t(task)]);
        return true;
    }
    void quit() override { if (window) gtk_widget_destroy(window); } // its destroy ends the loop
    void repaint_screen() override { gtk_widget_queue_draw(screen); }

    void refresh() override {
        for (auto* widget : drawn) gtk_widget_queue_draw(widget);
        for (auto& b : buttons) {
            HostColour fill;
            b.colour.clear();
            if (host_button_colour(*this, SurfaceButton(b.item.id), fill))
                b.colour = "button { background: " + hex(fill) + "; color: " + hex(host_ink(fill)) + "; }";
            restyle(b);
        }
    }

    void relabel() override {
        for (auto& b : buttons) {
            b.text = host_label(b.item, shift_latched(), hints_shown());
            fit(b);
        }
        refresh();
    }

    void build() {
        window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_title(GTK_WINDOW(window), app_name.c_str());
        GList* pixbufs = nullptr;
        for (auto png : icons) {
            GdkPixbufLoader* loader = gdk_pixbuf_loader_new();
            const bool read = gdk_pixbuf_loader_write(loader, reinterpret_cast<const guchar*>(png.data()), png.size(), nullptr);
            if (gdk_pixbuf_loader_close(loader, nullptr) && read)
                if (GdkPixbuf* pixbuf = gdk_pixbuf_loader_get_pixbuf(loader)) pixbufs = g_list_append(pixbufs, g_object_ref(pixbuf));
            g_object_unref(loader);
        }
        gtk_window_set_icon_list(GTK_WINDOW(window), pixbufs);
        g_list_free_full(pixbufs, g_object_unref);
        GdkDisplay* display = gdk_display_get_default();
        GdkMonitor* monitor = gdk_display_get_primary_monitor(display);
        if (!monitor && gdk_display_get_n_monitors(display) > 0) monitor = gdk_display_get_monitor(display, 0);
        GdkRectangle work {0, 0, 0, 0};
        if (monitor) gdk_monitor_get_workarea(monitor, &work);
        int width = 0, height = 0;
        host_window_size(work.width, work.height, width, height);
        gtk_window_set_default_size(GTK_WINDOW(window), width, height);
        // Buttons as small as their label, so the 24 rows fit a short screen.
        GtkCssProvider* css = gtk_css_provider_new();
        gtk_css_provider_load_from_data(css, "button { min-height: 0; min-width: 0; padding: 0 2px; }", -1, nullptr);
        gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(css);
        GtkWidget* grid = gtk_grid_new();
        gtk_grid_set_row_homogeneous(GTK_GRID(grid), TRUE);
        gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
        gtk_grid_set_row_spacing(GTK_GRID(grid), 4);
        gtk_grid_set_column_spacing(GTK_GRID(grid), 4);
        gtk_container_set_border_width(GTK_CONTAINER(grid), 4);
        const HostPanelItem root = host_panel_layout();
        buttons.reserve(root.children.size()); // its elements' addresses go to the signals
        for (const auto& item : root.children)
            gtk_grid_attach(GTK_GRID(grid), make_widget(item), item.x, item.y, item.w, item.h);
        gtk_container_add(GTK_CONTAINER(window), grid);
        g_signal_connect(window, "key-press-event", G_CALLBACK(on_key), this);
        g_signal_connect(window, "key-release-event", G_CALLBACK(on_key), this);
        g_signal_connect(window, "focus-out-event", G_CALLBACK(+[](GtkWidget*, GdkEventFocus*, gpointer self) -> gboolean {
            static_cast<GtkHostWindow*>(self)->release_keys();
            return FALSE;
        }), this);
        g_signal_connect(window, "delete-event", G_CALLBACK(+[](GtkWidget*, GdkEvent*, gpointer self) -> gboolean {
            return static_cast<GtkHostWindow*>(self)->close() ? TRUE : FALSE;
        }), this);
        g_signal_connect(window, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer self) {
            static_cast<GtkHostWindow*>(self)->window = nullptr;
            gtk_main_quit();
        }), this);
        relabel();
        gtk_widget_show_all(window);
    }

    GtkWidget* make_widget(const HostPanelItem& item) {
        using Kind = HostPanelItem::Kind;
        GtkWidget* widget = nullptr;
        if (item.kind == Kind::Screen) {
            widget = screen = gtk_drawing_area_new();
            gtk_widget_set_size_request(widget, w / 2, h / 2);
            g_signal_connect(widget, "draw", G_CALLBACK(+[](GtkWidget* area, cairo_t* cr, gpointer self) -> gboolean {
                static_cast<GtkHostWindow*>(self)->draw_screen(cr, width_of(area), height_of(area));
                return FALSE;
            }), this);
        } else if (item.kind == Kind::Button && item.id != int(SurfaceButton::Stop) && item.id != int(SurfaceButton::Play)) {
            widget = gtk_button_new_with_label(item.label.c_str());
            GtkWidget* label = gtk_bin_get_child(GTK_BIN(widget));
            gtk_label_set_justify(GTK_LABEL(label), GTK_JUSTIFY_CENTER);
            gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END); // its text never widens the cell
            gtk_widget_set_tooltip_text(widget, host_tooltip(item).c_str());
            GtkCssProvider* css = gtk_css_provider_new();
            for (GtkWidget* styled : {widget, label}) // a widget's own provider styles that widget alone
                gtk_style_context_add_provider(gtk_widget_get_style_context(styled), GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
            buttons.push_back({label, css, item, item.label, {}, {}});
            Button* b = &buttons.back();
            g_object_set_data(G_OBJECT(widget), "host", this);
            g_signal_connect(widget, "size-allocate", G_CALLBACK(+[](GtkWidget*, GdkRectangle* size, gpointer data) {
                auto& b = *static_cast<Button*>(data);
                if (size->width == b.width && size->height == b.height) return; // the refit's own
                b.width = size->width;
                b.height = size->height;
                fit(b);
            }), b);
            g_signal_connect(widget, "pressed", G_CALLBACK(+[](GtkWidget* button, gpointer data) { on_button(button, data, true); }), b);
            g_signal_connect(widget, "released", G_CALLBACK(+[](GtkWidget* button, gpointer data) { on_button(button, data, false); }), b);
        } else {
            auto* drawn_widget = new HostDrawn(*this, item);
            widget = gtk_drawing_area_new();
            gtk_widget_set_tooltip_text(widget, host_tooltip(item).c_str());
            gtk_widget_add_events(widget, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_MOTION_MASK | GDK_BUTTON_RELEASE_MASK | GDK_SCROLL_MASK |
                                          GDK_SMOOTH_SCROLL_MASK);
            g_signal_connect(widget, "draw", G_CALLBACK(+[](GtkWidget* area, cairo_t* cr, gpointer data) -> gboolean {
                CairoPainter painter(cr);
                drawn_of(data).paint(painter, width_of(area), height_of(area));
                return FALSE;
            }), drawn_widget);
            g_signal_connect(widget, "button-press-event", G_CALLBACK(+[](GtkWidget* area, GdkEventButton* e, gpointer data) -> gboolean {
                if (e->button != 1 || e->type != GDK_BUTTON_PRESS) return e->button == 1; // no second press for a double click
                if (drawn_of(data).press(e->x, e->y, width_of(area), height_of(area))) gtk_widget_queue_draw(area);
                return TRUE;
            }), drawn_widget);
            g_signal_connect(widget, "motion-notify-event", G_CALLBACK(+[](GtkWidget* area, GdkEventMotion* e, gpointer data) -> gboolean {
                if (drawn_of(data).move(e->x, e->y, width_of(area), height_of(area))) gtk_widget_queue_draw(area);
                return TRUE;
            }), drawn_widget);
            g_signal_connect(widget, "button-release-event", G_CALLBACK(+[](GtkWidget* area, GdkEventButton* e, gpointer data) -> gboolean {
                if (e->button != 1) return FALSE;
                if (drawn_of(data).release()) gtk_widget_queue_draw(area);
                return TRUE;
            }), drawn_widget);
            g_signal_connect(widget, "scroll-event", G_CALLBACK(+[](GtkWidget* area, GdkEventScroll* e, gpointer data) -> gboolean {
                const double notches = e->direction == GDK_SCROLL_UP     ? 1
                                       : e->direction == GDK_SCROLL_DOWN   ? -1
                                       : e->direction == GDK_SCROLL_SMOOTH ? -e->delta_y // a touchpad's fractions
                                                                           : 0;
                if (drawn_of(data).scroll(notches)) gtk_widget_queue_draw(area);
                return TRUE;
            }), drawn_widget);
            g_signal_connect(widget, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer data) { delete &drawn_of(data); }), drawn_widget);
            drawn.push_back(widget);
        }
        gtk_widget_set_hexpand(widget, TRUE);
        gtk_widget_set_vexpand(widget, TRUE);
        gtk_widget_set_can_focus(widget, FALSE);
        return widget;
    }

    void draw_screen(cairo_t* cr, double width, double height) { // letterboxed: the frame keeps 4:3
        cairo_set_source_rgb(cr, 0, 0, 0);
        cairo_paint(cr);
        const double scale = std::min(width / w, height / h);
        cairo_translate(cr, (width - w * scale) / 2, (height - h * scale) / 2);
        cairo_scale(cr, scale, scale);
        draw_frame([&](const uint8_t* rgb) {
            GdkPixbuf* frame = gdk_pixbuf_new_from_data(rgb, GDK_COLORSPACE_RGB, FALSE, 8, w, h, w * 3, nullptr, nullptr);
            gdk_cairo_set_source_pixbuf(cr, frame, 0, 0);
            cairo_paint(cr);
            g_object_unref(frame);
        });
    }

    static void on_button(GtkWidget* widget, gpointer data, bool pressed) {
        auto* self = static_cast<GtkHostWindow*>(g_object_get_data(G_OBJECT(widget), "host"));
        const auto id = SurfaceButton(static_cast<Button*>(data)->item.id);
        self->press(id, pressed, id == SurfaceButton::Shift);
    }

    static gboolean on_key(GtkWidget*, GdkEventKey* event, gpointer self) {
        if (event->hardware_keycode < 8) return FALSE;
        if (event->type == GDK_KEY_RELEASE) // X11 auto-repeat: drop the release paired with the next press
            if (GdkEvent* next = gdk_event_peek()) {
                const bool repeat = next->type == GDK_KEY_PRESS && next->key.hardware_keycode == event->hardware_keycode &&
                                    next->key.time == event->time;
                gdk_event_free(next);
                if (repeat) return FALSE;
            }
        const bool modified = event->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_SUPER_MASK | GDK_META_MASK);
        static_cast<GtkHostWindow*>(self)->key(event->hardware_keycode - 8u, event->type == GDK_KEY_PRESS, modified);
        return FALSE;
    }

    std::array<Posted, 3> posts {{{this, Task::Frame}, {this, Task::Refresh}, {this, Task::Quit}}};
    GtkWidget* window = nullptr; // the GUI thread's, like the rest
    GtkWidget* screen = nullptr;
    std::vector<GtkWidget*> drawn;
    std::vector<Button> buttons;
};

} // namespace

std::unique_ptr<HostWindow> make_gtk() { return std::make_unique<GtkHostWindow>(); }
#endif // HOST_SCREEN_GTK
