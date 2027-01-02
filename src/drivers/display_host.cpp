// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2027 Markus Sunela
#include "drivers/display_host.h"
#include <algorithm>
#include <cmath>

#ifdef HOST_GUI
#include <linux/input-event-codes.h>

namespace {

// The keyboard: each key by its place (Linux key codes), named as on a US keyboard.
struct KeyCode { unsigned code; HostKey key; const char* name; };
constexpr KeyCode key_codes[] = {
    {KEY_A, HostKey::A, "A"}, {KEY_B, HostKey::B, "B"}, {KEY_C, HostKey::C, "C"}, {KEY_D, HostKey::D, "D"},
    {KEY_E, HostKey::E, "E"}, {KEY_F, HostKey::F, "F"}, {KEY_H, HostKey::H, "H"}, {KEY_I, HostKey::I, "I"},
    {KEY_J, HostKey::J, "J"}, {KEY_K, HostKey::K, "K"}, {KEY_L, HostKey::L, "L"}, {KEY_N, HostKey::N, "N"},
    {KEY_O, HostKey::O, "O"}, {KEY_P, HostKey::P, "P"}, {KEY_Q, HostKey::Q, "Q"}, {KEY_R, HostKey::R, "R"},
    {KEY_S, HostKey::S, "S"}, {KEY_T, HostKey::T, "T"}, {KEY_U, HostKey::U, "U"}, {KEY_V, HostKey::V, "V"},
    {KEY_W, HostKey::W, "W"}, {KEY_X, HostKey::X, "X"}, {KEY_Y, HostKey::Y, "Y"}, {KEY_Z, HostKey::Z, "Z"},
    {KEY_1, HostKey::Digit1, "1"}, {KEY_2, HostKey::Digit2, "2"}, {KEY_3, HostKey::Digit3, "3"},
    {KEY_4, HostKey::Digit4, "4"}, {KEY_5, HostKey::Digit5, "5"}, {KEY_6, HostKey::Digit6, "6"},
    {KEY_7, HostKey::Digit7, "7"}, {KEY_8, HostKey::Digit8, "8"}, {KEY_9, HostKey::Digit9, "9"},
    {KEY_0, HostKey::Digit0, "0"}, {KEY_COMMA, HostKey::Comma, ","}, {KEY_DOT, HostKey::Period, "."},
    {KEY_SPACE, HostKey::Space, "Space"}, {KEY_ENTER, HostKey::Enter, "Enter"}, {KEY_KPENTER, HostKey::Enter, "Enter"},
    {KEY_BACKSPACE, HostKey::Backspace, "Backspace"}, {KEY_ESC, HostKey::Escape, "Esc"},
    {KEY_LEFT, HostKey::Left, "Left"}, {KEY_RIGHT, HostKey::Right, "Right"}, {KEY_UP, HostKey::Up, "Up"},
    {KEY_DOWN, HostKey::Down, "Down"}, {KEY_PAGEUP, HostKey::PageUp, "PgUp"}, {KEY_PAGEDOWN, HostKey::PageDown, "PgDn"},
    {KEY_F1, HostKey::F1, "F1"}, {KEY_F2, HostKey::F2, "F2"}, {KEY_F3, HostKey::F3, "F3"},
    {KEY_LEFTSHIFT, HostKey::Shift, "Shift"}, {KEY_RIGHTSHIFT, HostKey::Shift, "Shift"},
    {KEY_LEFTALT, HostKey::Alt, "Alt"}, {KEY_RIGHTALT, HostKey::Alt, "Alt"},
};

// What the keys play. Buttons are channel-1 notes, pads channel-10 notes, the
// wheel a relative CC, the knobs and the fader absolute CCs (surface/controls.h).
// Adapted from orrpunk-art/virtual-mpc-sample (MIT; THIRD_PARTY.md).
struct ButtonKey { HostKey key; SurfaceButton button; };
constexpr ButtonKey button_keys[] = {
    {HostKey::Space, SurfaceButton::Play}, {HostKey::Escape, SurfaceButton::Stop},
    {HostKey::Backspace, SurfaceButton::Erase}, {HostKey::Enter, SurfaceButton::WheelPush},
    {HostKey::Up, SurfaceButton::Plus}, {HostKey::Down, SurfaceButton::Minus},
    {HostKey::F1, SurfaceButton::TopLeft}, {HostKey::F2, SurfaceButton::TopMiddle}, {HostKey::F3, SurfaceButton::TopRight},
    {HostKey::Y, SurfaceButton::Sample}, {HostKey::U, SurfaceButton::Seq}, {HostKey::I, SurfaceButton::PadFx},
    {HostKey::P, SurfaceButton::KnobFx}, {HostKey::B, SurfaceButton::PadBank},
    {HostKey::N, SurfaceButton::NoteRepeat}, {HostKey::J, SurfaceButton::Mute}, {HostKey::K, SurfaceButton::Loop},
    {HostKey::T, SurfaceButton::TapTempo}, {HostKey::Comma, SurfaceButton::SampleRecord}, {HostKey::Period, SurfaceButton::SeqRecord},
    {HostKey::H, SurfaceButton::Chop}, {HostKey::L, SurfaceButton::SixteenLevels}, {HostKey::O, SurfaceButton::SampleSelect},
    {HostKey::Shift, SurfaceButton::Shift},
};
constexpr HostKey pad_keys[16] = { // pad 1 lower left
    HostKey::Z, HostKey::X, HostKey::C, HostKey::V, HostKey::A, HostKey::S, HostKey::D, HostKey::F,
    HostKey::Q, HostKey::W, HostKey::E, HostKey::R, HostKey::Digit1, HostKey::Digit2, HostKey::Digit3, HostKey::Digit4,
};
struct ControlKey { HostKey key; SurfaceControl control; int step; }; // up first
constexpr ControlKey control_keys[] = {
    {HostKey::Digit6, SurfaceControl::K1, 8}, {HostKey::Digit5, SurfaceControl::K1, -8},
    {HostKey::Digit8, SurfaceControl::K2, 8}, {HostKey::Digit7, SurfaceControl::K2, -8},
    {HostKey::Digit0, SurfaceControl::K3, 8}, {HostKey::Digit9, SurfaceControl::K3, -8},
    {HostKey::PageUp, SurfaceControl::Fader, 8}, {HostKey::PageDown, SurfaceControl::Fader, -8},
};

} // namespace

HostKey host_key(unsigned code) {
    for (const auto& k : key_codes) if (k.code == code) return k.key;
    return HostKey::None;
}

const char* host_key_name(HostKey key) {
    for (const auto& k : key_codes) if (k.key == key) return k.name;
    return "";
}

HostScreen::HostScreen() {
    control_values[size_t(SurfaceControl::Fader)].store(100, std::memory_order_relaxed);
}

void HostScreen::set_shift_down(bool down, bool relabel) {
    const bool changed = shift_down != down; // the keyboard's Shift and the latch are one Shift note
    shift_down = down;
    if (changed) send({uint8_t(0x90 | surface_control_channel), surface_buttons[size_t(SurfaceButton::Shift)].number, uint8_t(down ? 127 : 0)});
    if (changed || relabel) labels_changed();
}

void HostScreen::clear_shift_latch() {
    if (!latched.load()) return;
    latched.store(false);
    pad_shifted.fill(false);
    button_shifted.fill(false);
    set_shift_down(shift_held, true);
}

void HostScreen::tap_button(SurfaceButton button) {
    const auto& info = surface_buttons[size_t(button)];
    send({uint8_t(0x90 | surface_control_channel), info.number, 127});
    send({uint8_t(0x90 | surface_control_channel), info.number, 0});
}

void HostScreen::press(SurfaceButton button, bool pressed, bool latch) {
    if (button >= SurfaceButton::Count) return;
    const size_t index = size_t(button);
    if (button == SurfaceButton::Shift) {
        if (!latch) set_shift_down(shift_held || pressed || latched.load());
        else if (pressed) { // its release is swallowed
            latched.store(!latched.load());
            pad_shifted.fill(false);
            button_shifted.fill(false);
            set_shift_down(latched.load() || shift_held, true);
        }
        return;
    }
    if (pressed) button_shifted[index] = latched.load();
    send({uint8_t(0x90 | surface_control_channel), surface_buttons[index].number, uint8_t(pressed ? 127 : 0)});
    if (!pressed && button_shifted[index]) { // a button pressed with the latch on releases it
        button_shifted[index] = false;
        clear_shift_latch();
    }
}

void HostScreen::pad(uint8_t pad, bool pressed) {
    if (pad >= surface_pad_notes.size()) return;
    if (pressed) pad_shifted[pad] = latched.load();
    send({uint8_t(pressed ? 0x99 : 0x89), surface_pad_notes[pad], uint8_t(pressed ? 100 : 0)});
    if (!pressed && pad_shifted[pad]) {
        pad_shifted[pad] = false;
        clear_shift_latch();
    }
}

void HostScreen::control(SurfaceControl control, unsigned value) {
    if (control >= SurfaceControl::Count) return;
    const unsigned clamped = std::min(value, 127u);
    control_values[size_t(control)].store(clamped, std::memory_order_relaxed);
    send({0xb0, surface_controls[size_t(control)].number, uint8_t(clamped)});
    lights_changed();
}

void HostScreen::wheel(int delta) {
    send({0xb0, surface_controls[size_t(SurfaceControl::Wheel)].number, uint8_t(delta > 0 ? 1 : 127)});
}

void HostScreen::key(unsigned code, bool pressed, bool modified) {
    const HostKey mapped = host_key(code);
    if (mapped == HostKey::None || code >= codes_down.size()) return;
    if (!pressed) {
        if (codes_down[code]) { codes_down[code] = false; act(mapped, false); }
    } else if (codes_down[code]) {
        if (!modified) act(mapped, true, true);
    } else if (!modified || mapped == HostKey::Alt) {
        codes_down[code] = true;
        act(mapped, true);
    }
}

void HostScreen::release_keys() {
    for (unsigned code = 0; code < codes_down.size(); ++code)
        if (codes_down[code]) { codes_down[code] = false; act(host_key(code), false); }
}

void HostScreen::act(HostKey key, bool pressed, bool repeat) {
    auto turn = [&] { // a knob or the fader, a step per press and repeat
        for (const auto& c : control_keys)
            if (c.key == key) {
                control(c.control, unsigned(std::clamp(int(control_value(c.control)) + c.step, 0, 127)));
                return;
            }
    };
    if (repeat) {
        if (key == HostKey::Up || key == HostKey::Down) tap_button(key == HostKey::Up ? SurfaceButton::Plus : SurfaceButton::Minus);
        else if (key == HostKey::Left || key == HostKey::Right) wheel(key == HostKey::Right ? 1 : -1);
        else turn();
        return;
    }
    auto& holds = key_holds[size_t(key)];
    if (pressed ? holds++ != 0 : --holds != 0) return; // the other of two keys alike is still down
    if (key == HostKey::Shift) shift_held = pressed;
    if (key == HostKey::Alt) {
        hints.store(pressed);
        labels_changed();
        return;
    }
    if (key == HostKey::Space) { // Stop while playing
        if (pressed) space_stop = button_light_value(SurfaceButton::Play) >= uint8_t(ButtonLight::Bright);
        if (space_stop) {
            if (pressed) { press(SurfaceButton::Stop, true); press(SurfaceButton::Stop, false); }
            else space_stop = false;
            return;
        }
    }
    for (const auto& b : button_keys)
        if (b.key == key) { press(b.button, pressed); return; }
    for (unsigned n = 0; n < 16; ++n)
        if (pad_keys[n] == key) { pad(uint8_t(n), pressed); return; }
    if (!pressed) return;
    if (key == HostKey::Left || key == HostKey::Right) wheel(key == HostKey::Right ? 1 : -1);
    else turn();
}

std::vector<MidiEvent> HostScreen::positions() const {
    std::vector<MidiEvent> events;
    for (auto control : {SurfaceControl::K1, SurfaceControl::K2, SurfaceControl::K3, SurfaceControl::Fader})
        events.push_back({0xb0, surface_controls[size_t(control)].number, uint8_t(control_value(control))});
    return events;
}

// Pad colours come as inMusic SysEx (surface_rgb_packet), button lights as
// channel-1 CCs numbered as the button's note (surface_cc_packet).
void HostScreen::surface_packet(const MidiPacket& packet) {
    if (packet.size == 12 && packet.bytes[0] == 0xf0 && packet.bytes[1] == 0x47 && packet.bytes[2] == 0x7f &&
        packet.bytes[3] == 0x5c && packet.bytes[4] == 0x65 && packet.bytes[5] == 0x00 && packet.bytes[6] == 0x04 &&
        packet.bytes[11] == 0xf7 && packet.bytes[7] < surface_pad_lights) {
        auto scale = [](uint8_t v) { return uint8_t((unsigned(v & 0x7f) * 255 + 63) / 127); };
        const uint32_t packed = uint32_t(scale(packet.bytes[8])) << 16 | uint32_t(scale(packet.bytes[9])) << 8 | scale(packet.bytes[10]);
        pad_rgb[packet.bytes[7]].store(packed, std::memory_order_relaxed);
        lights_changed();
        return;
    }
    if (packet.size == 3 && (packet.bytes[0] & 0xf0) == 0xb0 && (packet.bytes[0] & 0x0f) == surface_control_channel)
        for (unsigned n = 0; n < size_t(SurfaceButton::Count); ++n)
            if (surface_buttons[n].number == packet.bytes[1]) {
                button_lights[n].store(packet.bytes[2], std::memory_order_relaxed);
                lights_changed();
                return;
            }
}

// The 24 x 9 screen at (10, 1) under B1-B3, K1-K3 under it and the 4 x 4 pads
// below; the MODE buttons and the fader on the left, the PAD PLAY buttons, the
// wheel and the transport on the right. Buttons are 5 columns wide.
HostPanelItem host_panel_layout() {
    using Kind = HostPanelItem::Kind;
    auto leaf = [](Kind kind, const char* label, const char* shift, int id, int x, int y, int w, int h) {
        HostPanelItem item;
        item.kind = kind; item.label = label; item.shift_label = shift; item.id = id;
        item.x = x; item.y = y; item.w = w; item.h = h;
        return item;
    };
    auto button = [&](SurfaceButton id, const char* label, const char* shift, int x, int y, int w = 5) {
        auto item = leaf(Kind::Button, label, shift, int(id), x, y, w, 1);
        for (const auto& b : button_keys) if (b.button == id) item.key = b.key;
        return item;
    };
    auto knob = [&](SurfaceControl id, const char* label, int x) {
        auto item = leaf(Kind::Knob, label, "", int(id), x, 10, 4, 2);
        for (const auto& c : control_keys) if (c.control == id) (c.step > 0 ? item.key : item.key2) = c.key;
        return item;
    };
    std::vector<HostPanelItem> cells {
        button(SurfaceButton::TopLeft, "B1", "SCREEN 1", 10, 0, 6),
        button(SurfaceButton::TopMiddle, "B2", "SCREEN 2", 19, 0, 6),
        button(SurfaceButton::TopRight, "B3", "SCREEN 3", 28, 0, 6),
        leaf(Kind::Screen, "", "", 0, 10, 1, 24, 9),
        knob(SurfaceControl::K1, "K1", 10), knob(SurfaceControl::K2, "K2", 20), knob(SurfaceControl::K3, "K3", 30),
        button(SurfaceButton::Sample, "SAMPLE", "INPUT CONFIG", 0, 10),
        button(SurfaceButton::Seq, "SEQ", "STEP EDIT", 5, 10),
        button(SurfaceButton::PadFx, "PAD FX", "FLEX BEAT", 0, 11),
        button(SurfaceButton::KnobFx, "KNOB FX", "FX SELECT", 5, 11),
        button(SurfaceButton::Shift, "SHIFT", "SHIFT", 0, 12),
        button(SurfaceButton::PadBank, "PAD BANK", "PAD BANK", 5, 12),
        leaf(Kind::Fader, "FADER", "", int(SurfaceControl::Fader), 0, 13, 10, 10),
        button(SurfaceButton::Erase, "ERASE", "COPY", 0, 23),
        button(SurfaceButton::NoteRepeat, "NOTE REPEAT", "TRIPLET", 5, 23),
        button(SurfaceButton::Chop, "CHOP", "NOTE ON", 34, 10),
        button(SurfaceButton::Mute, "MUTE", "UNMUTE ALL", 39, 10),
        button(SurfaceButton::Loop, "LOOP", "REVERSE", 34, 11),
        button(SurfaceButton::SixteenLevels, "16 LEVELS", "TYPE", 39, 11),
        button(SurfaceButton::SampleSelect, "SAMPLE SELECT", "SAVE SAMPLE", 34, 12),
        button(SurfaceButton::TapTempo, "TAP TEMPO", "METRO", 39, 12),
        leaf(Kind::Wheel, "WHEEL", "", int(SurfaceControl::Wheel), 34, 13, 10, 8),
        button(SurfaceButton::Minus, "-", "UNDO", 34, 21),
        button(SurfaceButton::Plus, "+", "REDO", 39, 21),
        button(SurfaceButton::SampleRecord, "SAMPLE REC", "RECALL", 34, 22),
        button(SurfaceButton::SeqRecord, "SEQ REC", "RECALL", 39, 22),
        button(SurfaceButton::Stop, "", "", 34, 23), // drawn as icons
        button(SurfaceButton::Play, "", "", 39, 23),
    };
    for (auto& item : cells) {
        if (item.kind == Kind::Fader) { item.key = HostKey::PageUp; item.key2 = HostKey::PageDown; }
        if (item.kind == Kind::Wheel) { item.key = HostKey::Right; item.key2 = HostKey::Left; }
    }
    const char* pad_shift[16] = {"FULL LEVEL", "HALF SEQ", "DOUBLE SEQ", "COUNT-IN", "COMPRESSOR", "HALF SPEED",
                                 "DOUBLE SPEED", "MIDI CONFIG", "FADER", "REC QUANTIZE", "RESAMPLE", "SONG",
                                 "TRIM SAMPLE", "TIME CORRECT", "WARP", "PROJECT"};
    for (int n = 0; n < 16; ++n) {
        auto item = leaf(Kind::Pad, std::to_string(n + 1).c_str(), pad_shift[n], n, 10 + n % 4 * 6, 12 + (3 - n / 4) * 3, 6, 3);
        item.key = pad_keys[n];
        cells.push_back(item);
    }
    HostPanelItem root;
    root.cols = root.w = 44;
    root.rows = root.h = 24;
    root.children = std::move(cells);
    return root;
}

std::unique_ptr<HostWindow> HostWindow::make(const std::string& which) {
#ifdef HOST_SCREEN_QT
    if (which == "qt") return make_qt();
#endif
#ifdef HOST_SCREEN_GTK
    if (which == "gtk") return make_gtk();
#endif
    (void)which;
    return nullptr;
}

namespace {
std::string key_names(const HostPanelItem& item) {
    std::string names = host_key_name(item.key);
    if (item.key2 != HostKey::None) names += std::string("/") + host_key_name(item.key2);
    return names;
}
} // namespace

std::string host_tooltip(const HostPanelItem& item) {
    return item.key == HostKey::None ? item.label : item.label + "  (" + key_names(item) + ")";
}

std::string host_label(const HostPanelItem& item, bool latched, bool hints) {
    if (hints && item.key != HostKey::None) return key_names(item);
    return latched && !item.shift_label.empty() ? item.shift_label : item.label;
}

std::string host_fit_label(const std::string& text, double width, double height,
                           const std::function<double(const std::string&, int)>& measure, int& px) {
    auto fits = [&](const std::string& lines, int size) {
        const bool two = lines.find('\n') != std::string::npos;
        if (size * (two ? 2.4 : 1.2) > height) return false;
        for (size_t from = 0;;) {
            const size_t end = lines.find('\n', from);
            if (measure(lines.substr(from, end - from), size) > width) return false;
            if (end == std::string::npos) return true;
            from = end + 1;
        }
    };
    for (px = 12; px >= 9; --px) if (fits(text, px)) return text;
    std::string split = text; // at the space that leaves the longer line shortest
    double widest = 1e9;
    for (size_t at = text.find(' '); at != std::string::npos; at = text.find(' ', at + 1)) {
        const double w = std::max(measure(text.substr(0, at), 9), measure(text.substr(at + 1), 9));
        if (w < widest) { widest = w; split = text.substr(0, at) + "\n" + text.substr(at + 1); }
    }
    for (px = 12; px > 7; --px) if (fits(split, px)) return split;
    return fits(split, 7) || !fits(text, 7) ? split : text;
}

void host_window_size(int work_width, int work_height, int& width, int& height) {
    double scale = double(host_window_max_height) / host_panel_height;
    if (work_width > 0 && work_height > 0) // room left for the title bar and borders
        scale = std::min({scale, 0.95 * work_width / host_panel_width, 0.92 * work_height / host_panel_height});
    width = int(host_panel_width * scale);
    height = int(host_panel_height * scale);
}

bool host_frame_copy(const uint8_t* bgra, size_t bgra_stride, uint8_t* rgb, size_t rgb_stride, bool compare) {
    constexpr int w = Screen::width, h = Screen::height;
    for (int y = 0; compare && y < h; ++y) {
        const uint8_t* in = bgra + y * bgra_stride;
        const uint8_t* kept = rgb + y * rgb_stride;
        for (int x = 0; x < w; ++x)
            if (kept[x * 3] != in[x * 4 + 2] || kept[x * 3 + 1] != in[x * 4 + 1] || kept[x * 3 + 2] != in[x * 4]) {
                compare = false;
                break;
            }
    }
    if (compare) return false;
    for (int y = 0; y < h; ++y) {
        const uint8_t* in = bgra + y * bgra_stride;
        uint8_t* out = rgb + y * rgb_stride;
        for (int x = 0; x < w; ++x) {
            out[x * 3] = in[x * 4 + 2];
            out[x * 3 + 1] = in[x * 4 + 1];
            out[x * 3 + 2] = in[x * 4];
        }
    }
    return true;
}

// Red lights red, Play's green, the rest white. A dim LED is a faint tint,
// not a dark fill that reads as a pressed button.
bool host_button_colour(const HostScreen& host, SurfaceButton button, HostColour& fill) {
    if (button == SurfaceButton::Shift && host.shift_latched()) { fill = {0.56, 0.56, 0.56}; return true; }
    const uint8_t value = host.button_light_value(button);
    if (value == 0 || button >= SurfaceButton::Count) return false;
    const auto kind = surface_button_lights[size_t(button)];
    if (value == uint8_t(ButtonLight::Dim)) fill = kind == ButtonLightKind::Red ? HostColour {0.59, 0.27, 0.25} : HostColour {0.85, 0.85, 0.85};
    else if (kind == ButtonLightKind::Green) fill = {0.27, 0.78, 0.35};
    else if (kind == ButtonLightKind::Red || value >= uint8_t(ButtonLight::RedDim)) fill = {0.86, 0.24, 0.20};
    else fill = {0.92, 0.92, 0.92};
    if (value == uint8_t(ButtonLight::RedDim)) fill = {fill.r * 0.6, fill.g * 0.6, fill.b * 0.6};
    return true;
}

namespace {
constexpr HostColour body {0.16, 0.16, 0.16}, rim {0.32, 0.32, 0.32}, groove {0.26, 0.26, 0.26};
constexpr HostColour accent {0.88, 0.40, 0.17}, bright {0.92, 0.92, 0.92}, label_ink {0.72, 0.72, 0.72};
constexpr double fader_margin = 10, fader_track = 26, fader_handle_w = 40, fader_handle_h = 22;
constexpr double knob_from = 0.75 * M_PI, knob_sweep = 1.5 * M_PI; // 7:30 round to 4:30, the gap at the bottom
constexpr double wheel_step = 12;                                  // degrees of drag per wheel step
constexpr double knob_pixels = 160;                                // drag for the knob's full range
double radians(double degrees) { return degrees * M_PI / 180; }
} // namespace

void HostDrawn::paint(HostPainter& p, double w, double h) const {
    using Kind = HostPanelItem::Kind;
    const double cx = w / 2, cy = h / 2, r = std::min(w, h) / 2 - 3;
    switch (item.kind) {
    case Kind::Pad: {
        HostColour fill {0.23, 0.23, 0.23}, edge {0.35, 0.35, 0.35};
        if (const uint32_t rgb = host.pad_colour(unsigned(item.id))) { // the app's colour, its level included
            fill = {(rgb >> 16 & 0xff) / 255.0, (rgb >> 8 & 0xff) / 255.0, (rgb & 0xff) / 255.0};
            edge = {fill.r * 0.7, fill.g * 0.7, fill.b * 0.7};
        }
        if (held) { edge = accent; if (!host.pad_colour(unsigned(item.id))) fill = accent; }
        p.rect(2, 2, w - 4, h - 4, 6, edge);
        p.rect(4, 4, w - 8, h - 8, 5, fill);
        const std::string text = host_label(item, host.shift_latched(), host.hints_shown());
        p.text(6, 6, w - 12, h - 12, text, std::clamp(h * 0.16, 9.0, 14.0), host_ink(fill));
        break;
    }
    case Kind::Button: { // STOP and PLAY: a square and a triangle in the light's colour, dim grey when off
        HostColour fill {0.35, 0.35, 0.35};
        const uint8_t value = host.button_light_value(SurfaceButton(item.id));
        if (value) fill = surface_button_lights[size_t(item.id)] == ButtonLightKind::Green ? HostColour {0.27, 0.78, 0.35} : bright;
        if (value == uint8_t(ButtonLight::Dim)) fill = {fill.r * 0.55, fill.g * 0.55, fill.b * 0.55};
        const double s = std::min(w, h) * 0.28;
        if (item.id == int(SurfaceButton::Play)) p.triangle(cx - s * 0.8, cy - s, cx - s * 0.8, cy + s, cx + s, cy, fill);
        else p.rect(cx - s, cy - s, 2 * s, 2 * s, 2, fill);
        break;
    }
    case Kind::Knob: { // a value arc round a body with a pointer, its label inside
        if (r < 8) break;
        const double value = host.control_value(SurfaceControl(item.id)) / 127.0, a = knob_from + knob_sweep * value;
        const double t = std::max(3.0, r * 0.12), ring = r - t / 2, inner = r - t - std::max(2.0, r * 0.06);
        p.arc(cx, cy, ring, knob_from, knob_from + knob_sweep, t, groove);
        if (value > 0) p.arc(cx, cy, ring, knob_from, a, t, accent);
        p.circle(cx, cy, inner, body);
        p.arc(cx, cy, inner - 0.5, 0, 2 * M_PI, 1, rim);
        p.line(cx + std::cos(a) * inner * 0.62, cy + std::sin(a) * inner * 0.62, cx + std::cos(a) * inner * 0.88,
               cy + std::sin(a) * inner * 0.88, std::max(2.0, r * 0.08), bright);
        p.text(cx - inner * 0.6, cy - inner * 0.3, inner * 1.2, inner * 0.6, item.label, inner * 0.48, label_ink);
        break;
    }
    case Kind::Fader: { // a track centred in the cell, the level below the handle in the accent colour
        const double tx = (w - fader_track) / 2, th = h - 2 * fader_margin;
        const double hy = fader_margin + th * (1 - host.control_value(SurfaceControl(item.id)) / 127.0);
        p.rect(tx, fader_margin, fader_track, th, 6, body);
        p.rect(tx + 4, hy, fader_track - 8, fader_margin + th - hy, 3, accent);
        p.rect((w - fader_handle_w) / 2, hy - fader_handle_h / 2, fader_handle_w, fader_handle_h, 4, bright);
        p.line((w - fader_handle_w) / 2 + 6, hy, (w + fader_handle_w) / 2 - 6, hy, 2, groove);
        break;
    }
    case Kind::Wheel: { // a jog wheel: grip marks and a finger dimple turn with it, a step per mark
        if (r < 8) break;
        const double a = radians(angle);
        p.circle(cx, cy, r, body);
        p.arc(cx, cy, r - 0.75, 0, 2 * M_PI, 1.5, rim);
        for (int n = 0; n < 360 / int(wheel_step); ++n) {
            const double m = a + radians(n * wheel_step);
            p.line(cx + std::cos(m) * r * 0.82, cy + std::sin(m) * r * 0.82, cx + std::cos(m) * r * 0.92,
                   cy + std::sin(m) * r * 0.92, std::max(1.5, r * 0.02), groove);
        }
        p.circle(cx, cy, r * 0.36, held && !moved ? rim : HostColour {0.21, 0.21, 0.21});
        p.arc(cx, cy, r * 0.36, 0, 2 * M_PI, 1, rim);
        p.circle(cx + std::cos(a) * r * 0.62, cy + std::sin(a) * r * 0.62, r * 0.09, accent);
        break;
    }
    default:
        break;
    }
}

bool HostDrawn::press(double x, double y, double w, double h) {
    using Kind = HostPanelItem::Kind;
    held = true;
    moved = false;
    acc = 0;
    switch (item.kind) {
    case Kind::Pad: host.pad(uint8_t(item.id), true); return true;
    case Kind::Button: host.press(SurfaceButton(item.id), true); return false;
    case Kind::Knob: last = y; return false;
    case Kind::Fader: return move(x, y, w, h);
    case Kind::Wheel: last = std::atan2(y - h / 2, x - w / 2) * 180 / M_PI; return true;
    default: return false;
    }
}

bool HostDrawn::move(double x, double y, double w, double h) {
    using Kind = HostPanelItem::Kind;
    if (!held) return false;
    if (item.kind == Kind::Fader) {
        const double v = 127 * (h - fader_margin - y) / (h - 2 * fader_margin);
        host.control(SurfaceControl(item.id), unsigned(std::lround(std::clamp(v, 0.0, 127.0))));
        return true;
    }
    if (item.kind == Kind::Knob) { // up turns up, the full range over knob_pixels
        acc += (last - y) * 127 / knob_pixels;
        last = y;
        const int steps = int(acc);
        if (steps == 0) return false;
        acc -= steps;
        const int now = int(host.control_value(SurfaceControl(item.id)));
        host.control(SurfaceControl(item.id), unsigned(std::clamp(now + steps, 0, 127)));
        return true;
    }
    if (item.kind != Kind::Wheel) return false;
    const double a = std::atan2(y - h / 2, x - w / 2) * 180 / M_PI; // drag round the centre, without end
    acc += std::remainder(a - last, 360.0);
    last = a;
    const bool was = moved;
    const double before = angle;
    if (std::abs(acc) > 4) moved = true; // a click that wobbled is still the push
    while (acc >= wheel_step) { host.wheel(1); acc -= wheel_step; angle += wheel_step; }
    while (acc <= -wheel_step) { host.wheel(-1); acc += wheel_step; angle -= wheel_step; }
    angle = std::remainder(angle, 360.0);
    return moved != was || angle != before;
}

bool HostDrawn::release() {
    using Kind = HostPanelItem::Kind;
    if (!held) return false;
    held = false;
    if (item.kind == Kind::Pad) host.pad(uint8_t(item.id), false);
    else if (item.kind == Kind::Button) host.press(SurfaceButton(item.id), false);
    else if (item.kind == Kind::Wheel && !moved) { host.press(SurfaceButton::WheelPush, true); host.press(SurfaceButton::WheelPush, false); }
    return item.kind == Kind::Pad || item.kind == Kind::Wheel;
}

bool HostDrawn::scroll(double notches) {
    using Kind = HostPanelItem::Kind;
    scrolled += notches;
    const int steps = int(scrolled);
    scrolled -= steps;
    if (steps == 0) return false;
    if (item.kind == Kind::Wheel) {
        for (int n = 0; n < std::abs(steps); ++n) host.wheel(steps > 0 ? 1 : -1);
        angle = std::remainder(angle + wheel_step * steps, 360.0);
        return true;
    }
    if (item.kind != Kind::Knob && item.kind != Kind::Fader) return false;
    const int now = int(host.control_value(SurfaceControl(item.id)));
    host.control(SurfaceControl(item.id), unsigned(std::clamp(now + steps, 0, 127)));
    return true;
}

#endif // HOST_GUI
