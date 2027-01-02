// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2027 Markus Sunela
#pragma once
#include "drivers/screen.h"
#include "surface/controls.h"
#include "surface/leds.h"
#include "surface/midi.h"
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// A window on a desktop host as the screen (a host build's --screen gtk or
// qt): the app's frame, scaled, among drawn copies of the panel's controls.
// The mouse and the keyboard (docs/APPS.md, Running on a desktop host) play
// them as the panel's surface MIDI (surface/controls.h), which the controller
// hands the app as the panel's; the window shows the panel's lights.
#ifdef HOST_GUI

// The keys the window uses, named as on a US keyboard.
enum class HostKey : uint8_t {
    None, A, B, C, D, E, F, H, I, J, K, L, N, O, P, Q, R, S, T, U, V, W, X, Y, Z,
    Digit0, Digit1, Digit2, Digit3, Digit4, Digit5, Digit6, Digit7, Digit8, Digit9, Comma, Period,
    Space, Enter, Backspace, Escape, Left, Right, Up, Down, PageUp, PageDown, F1, F2, F3, Shift, Alt, Count,
};
// The key at a place on the keyboard, whatever its layout: `code` is its Linux key code
// (linux/input-event-codes.h), an X11 or Wayland keycode less 8. None for a key with no use.
HostKey host_key(unsigned code);
const char* host_key_name(HostKey key); // "Space", "1", "Q"

// Light or dark ink, whichever stands out more from a fill (relative luminance, 0..1 channels).
inline double host_label_luminance(double red, double green, double blue) {
    const auto linear = [](double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
    return 0.2126 * linear(red) + 0.7152 * linear(green) + 0.0722 * linear(blue);
}
inline bool host_needs_light_ink(double red, double green, double blue) {
    const double background = host_label_luminance(red, green, blue);
    const double light = host_label_luminance(0.90, 0.90, 0.90), dark = host_label_luminance(0.12, 0.12, 0.12);
    return (light + 0.05) / (background + 0.05) > (background + 0.05) / (dark + 0.05);
}

// The panel the window shows: its input as surface MIDI and its lights. The
// input and the labels are the GUI thread's; the lights and control values
// any thread's.
class HostScreen : public Screen {
public:
    HostScreen();
    std::string app_name = "sample-base"; // the window's title
    std::string app_id = "sample-base";   // the desktop's name for it: the window class, the Wayland app id
    std::vector<std::string_view> icons;  // PNG files' bytes, a size each
    // GUI thread: every press, release and turn, as the panel's surface MIDI.
    std::function<void(const MidiEvent&)> on_input;
    // GUI thread: the window was closed. True: it stays open.
    std::function<bool()> on_close;

    // GUI thread. key(): a key by its Linux key code (host_key()); a press of a key already down is its
    // auto-repeat, which only the arrows, the knob keys and the fader keys act on. `modified`: Ctrl, Alt or
    // Super is held, and a new press then is the desktop's. release_keys(): the window lost the focus.
    void key(unsigned code, bool pressed, bool modified);
    void release_keys();
    // `latch`: the window's Shift, down until the next button or pad (or Shift again) is released.
    void press(SurfaceButton button, bool pressed, bool latch = false);
    void pad(uint8_t pad, bool pressed); // 0..15, pad 1 lower left; others ignored
    void control(SurfaceControl control, unsigned value); // absolute, 0..127
    void wheel(int delta);                                // steps, positive clockwise
    bool close() { return on_close && on_close(); } // true: the window stays

    // MIDI thread: the panel's light packets (surface_rgb_packet, surface_cc_packet).
    void surface_packet(const MidiPacket& packet);
    // MIDI thread: K1-K3 and the fader as absolute CCs, as the panel answers its position request.
    std::vector<MidiEvent> positions() const;

    unsigned control_value(SurfaceControl control) const {
        return control < SurfaceControl::Count ? control_values[size_t(control)].load(std::memory_order_relaxed) : 0;
    }
    bool shift_latched() const { return latched.load(); }
    bool hints_shown() const { return hints.load(); } // Alt held: the widgets show their keys
    uint32_t pad_colour(unsigned pad) const { return pad < pad_rgb.size() ? pad_rgb[pad].load(std::memory_order_relaxed) : 0; } // 0xRRGGBB, 0 unset
    uint8_t button_light_value(SurfaceButton button) const { // ButtonLight
        return button < SurfaceButton::Count ? button_lights[size_t(button)].load(std::memory_order_relaxed) : 0;
    }
protected:
    virtual void labels_changed() {} // GUI thread: Shift latched or Alt held changed
    virtual void lights_changed() {} // any thread: a light or a control value changed
private:
    void act(HostKey key, bool pressed, bool repeat = false);
    void send(const MidiEvent& event) { if (on_input) on_input(event); }
    void set_shift_down(bool down, bool relabel = false); // the Shift note, sent when it changes
    void clear_shift_latch();
    void tap_button(SurfaceButton button);
    std::array<bool, 128> codes_down {};                       // by key code
    std::array<unsigned, size_t(HostKey::Count)> key_holds {}; // codes down per key: both Shifts, both Enters
    std::array<std::atomic<unsigned>, size_t(SurfaceControl::Count)> control_values {};
    std::array<bool, surface_pad_lights> pad_shifted {}; // pressed while the Shift latch was on
    std::array<bool, size_t(SurfaceButton::Count)> button_shifted {};
    bool space_stop = false; // Space pressed while playing: Stop, its release swallowed
    bool shift_held = false; // the keyboard's Shift
    bool shift_down = false; // the Shift note last sent
    std::atomic<bool> latched {false}, hints {false};
    std::array<std::atomic<uint32_t>, surface_pad_lights> pad_rgb {};
    std::array<std::atomic<uint8_t>, size_t(SurfaceButton::Count)> button_lights {};
};

// The window around a HostScreen, on a GUI thread of its own. A backend builds
// the window in run_window() and repaints what run_task() asks for.
class HostWindow : public HostScreen {
public:
    // `which`: "gtk" or "qt"; null when that backend is not built in.
    static std::unique_ptr<HostWindow> make(const std::string& which);
    // Opens the window and returns once it shows. Throws when the window cannot open.
    void start();
    bool present(const juce::Image& image) final; // the screen thread's
    DisplayStats stats() const final;
protected:
    enum class Task { Frame, Refresh, Quit };
    // GUI thread: runs the toolkit, with a Shown from when the window shows until its loop ends.
    virtual void run_window() = 0;
    // Any thread, while a Shown exists: queues run_task(task) on the GUI thread.
    virtual bool post_locked(Task task) = 0;
    virtual void quit() = 0;           // GUI thread: ends the loop
    virtual void repaint_screen() = 0; // GUI thread: a new frame
    virtual void refresh() = 0;        // GUI thread: lights and control values
    virtual void relabel() = 0;        // GUI thread: labels, then refresh()
    void run_task(Task task);
    void stop(); // the backend's destructor: ends the loop and joins the GUI thread
    // GUI thread: the latest frame, RGB888 rows of width * 3 bytes, under its lock: `draw` reads it before it returns.
    template <class Draw> void draw_frame(Draw draw) {
        std::lock_guard<std::mutex> lock(frame_lock);
        draw(frame.data());
    }
    class Shown {
    public:
        explicit Shown(HostWindow& window);
        ~Shown();
        Shown(const Shown&) = delete;
        Shown& operator=(const Shown&) = delete;
    private:
        HostWindow& window;
    };
private:
    void labels_changed() final { relabel(); }
    void lights_changed() final;
    bool post(Task task);
    std::thread gui;
    std::mutex state_lock; // shown, opened, ended and error; held for every post
    std::condition_variable state_cv;
    bool shown = false, opened = false, ended = false; // opened: shown once, closed since or not
    std::exception_ptr error;
    bool window_up = false; // the GUI thread's: a Shown exists
    std::mutex frame_lock;
    std::array<uint8_t, width * height * 3> frame {};
    bool have_frame = false;
    std::atomic<bool> frame_posted {false}, refresh_posted {false};
    std::atomic<uint64_t> presented {0}, pushed {0}, pixels {0};
};

// The panel as a grid of cells (44 across, 24 down, columns half as wide as rows are high), laid out
// alike by both backends.
struct HostPanelItem {
    enum class Kind { Grid, Screen, Button, Pad, Knob, Fader, Wheel };
    Kind kind = Kind::Grid;
    std::string label;              // on the widget, or beside it
    std::string shift_label;        // instead, while Shift is latched
    int id = 0;                     // SurfaceButton, SurfaceControl, or pad 0..15
    HostKey key = HostKey::None;    // its key
    HostKey key2 = HostKey::None;   // a second key: down for a knob or the fader, left for the wheel
    int cols = 1, rows = 1;         // Grid: its columns and rows
    int x = 0, y = 0, w = 1, h = 1; // its cells in the grid
    std::vector<HostPanelItem> children;
};
HostPanelItem host_panel_layout(); // the root grid
std::string host_tooltip(const HostPanelItem& item); // "SEQ  (U)"
// The widget's text: its keys while Alt is held, its shift label while Shift is latched, else its label.
std::string host_label(const HostPanelItem& item, bool latched, bool hints);
// A button's label fitted to width x height px: 12 px down to 9 on one line, else on two lines split at a
// space, down to 7. `measure` is a line's width at a pixel size. Returns the text ('\n' between lines), its size in `px`.
std::string host_fit_label(const std::string& text, double width, double height,
                           const std::function<double(const std::string&, int)>& measure, int& px);
// The panel's size at scale 1 (40 px rows, 20 px columns, 4 px gaps), and the window's first height at most.
constexpr int host_panel_width = 972, host_panel_height = 1060, host_window_max_height = 1000;
// The window's first size: the panel scaled to at most host_window_max_height, fitted into the work area.
void host_window_size(int work_width, int work_height, int& width, int& height);
// Copies a BGRA frame into RGB888 rows; false, copying nothing, when `compare` and they already match.
bool host_frame_copy(const uint8_t* bgra, size_t bgra_stride, uint8_t* rgb, size_t rgb_stride, bool compare);

struct HostColour { double r, g, b; };
// A lit button's fill; false when its light is off. The latched Shift shows held.
bool host_button_colour(const HostScreen& host, SurfaceButton button, HostColour& fill);
inline HostColour host_ink(HostColour fill) {
    return host_needs_light_ink(fill.r, fill.g, fill.b) ? HostColour {0.90, 0.90, 0.90} : HostColour {0.12, 0.12, 0.12};
}

// What the drawn widgets need of a backend, in widget pixels. Angles are radians, clockwise from 3 o'clock.
class HostPainter {
public:
    virtual ~HostPainter() = default;
    virtual void circle(double x, double y, double r, HostColour fill) = 0;
    virtual void arc(double x, double y, double r, double from, double to, double width, HostColour colour) = 0;
    virtual void line(double x0, double y0, double x1, double y1, double width, HostColour colour) = 0; // round caps
    virtual void rect(double x, double y, double w, double h, double radius, HostColour fill) = 0;
    virtual void triangle(double x0, double y0, double x1, double y1, double x2, double y2, HostColour fill) = 0;
    // Centred in the box, from `size` px down until it fits the box's width.
    virtual void text(double x, double y, double w, double h, const std::string& text, double size, HostColour colour) = 0;
};

// A widget both backends draw alike (the pads, knobs, fader, wheel, STOP and PLAY): its look and its
// mouse. GUI thread. The backend passes its events in widget pixels and repaints when a handler returns true.
class HostDrawn {
public:
    HostDrawn(HostScreen& host, const HostPanelItem& item) : host(host), item(item) {}
    void paint(HostPainter& painter, double width, double height) const;
    bool press(double x, double y, double width, double height);
    bool move(double x, double y, double width, double height);
    bool release();
    bool scroll(double notches); // positive up; a touchpad's fractions add up to whole steps
private:
    HostScreen& host;
    HostPanelItem item;
    bool held = false, moved = false;
    double last = 0, acc = 0, angle = -90; // the drag; the wheel's angle in degrees
    double scrolled = 0;                   // notches not yet a step
};

#ifdef HOST_SCREEN_QT
std::unique_ptr<HostWindow> make_qt();
#endif
#ifdef HOST_SCREEN_GTK
std::unique_ptr<HostWindow> make_gtk();
#endif

#endif // HOST_GUI
