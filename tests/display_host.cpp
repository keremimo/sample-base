// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2027 Markus Sunela
#include "drivers/display_host.h"
#include <linux/input-event-codes.h>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

struct TestHost : HostScreen {
    std::vector<MidiEvent> events;
    TestHost() { on_input = [this](const MidiEvent& event) { events.push_back(event); }; }
    bool present(const juce::Image&) override { return false; }
    DisplayStats stats() const override { return {}; }
};

static void expect(const MidiEvent& event, uint8_t status, uint8_t key, uint8_t value) {
    assert(event.status == status && event.key == key && event.value == value);
}

static void expect_button(const MidiEvent& event, SurfaceButton button, bool pressed) {
    expect(event, 0x90, surface_buttons[size_t(button)].number, pressed ? 127 : 0);
}

static uint8_t control_cc(SurfaceControl control) { return surface_controls[size_t(control)].number; }

static void key_table() {
    assert(host_key(KEY_Z) == HostKey::Z && host_key(KEY_1) == HostKey::Digit1 && host_key(KEY_DOT) == HostKey::Period);
    assert(host_key(KEY_LEFTSHIFT) == HostKey::Shift && host_key(KEY_RIGHTSHIFT) == HostKey::Shift);
    assert(host_key(KEY_KPENTER) == HostKey::Enter && host_key(KEY_RIGHTALT) == HostKey::Alt);
    assert(host_key(KEY_G) == HostKey::None && host_key(KEY_MINUS) == HostKey::None && host_key(1000) == HostKey::None);
    for (unsigned key = 1; key < unsigned(HostKey::Count); ++key) assert(*host_key_name(HostKey(key)));
}

static void key_map() {
    TestHost host;
    host.key(KEY_Z, true, false);
    host.key(KEY_Z, false, false);
    assert(host.events.size() == 2);
    expect(host.events[0], 0x99, surface_pad_notes[0], 100);
    expect(host.events[1], 0x89, surface_pad_notes[0], 0);
    host.events.clear();

    host.key(KEY_Z, true, false);
    host.key(KEY_Z, true, false); // a repeat plays no pad
    host.key(KEY_Z, false, false);
    assert(host.events.size() == 2);
    host.events.clear();
    host.key(KEY_UP, true, false);
    host.key(KEY_UP, true, false);
    host.key(KEY_UP, false, false);
    assert(host.events.size() == 4);
    expect_button(host.events[1], SurfaceButton::Plus, true); // the repeat, a press of its own
    expect_button(host.events[2], SurfaceButton::Plus, false);
    host.events.clear();

    host.key(KEY_6, true, false);
    host.key(KEY_6, true, false);
    host.key(KEY_6, false, false);
    host.key(KEY_5, true, false); // K1 down
    host.key(KEY_5, false, false);
    assert(host.events.size() == 3);
    expect(host.events[0], 0xb0, control_cc(SurfaceControl::K1), 8);
    expect(host.events[1], 0xb0, control_cc(SurfaceControl::K1), 16);
    expect(host.events[2], 0xb0, control_cc(SurfaceControl::K1), 8);
    host.events.clear();

    host.key(KEY_A, false, false); // a release without a press
    host.key(KEY_A, true, true);   // Ctrl+A is the desktop's
    host.key(KEY_A, false, false);
    assert(host.events.empty());
    host.key(KEY_A, true, false);
    host.release_keys(); // the focus lost
    assert(host.events.size() == 2 && host.events[1].value == 0);
}

static void shared_host_key() {
    TestHost host;
    host.key(KEY_LEFTSHIFT, true, false);
    host.key(KEY_RIGHTSHIFT, true, false);
    host.key(KEY_LEFTSHIFT, false, false);
    assert(host.events.size() == 1);
    expect_button(host.events[0], SurfaceButton::Shift, true);
    host.key(KEY_RIGHTSHIFT, false, false);
    assert(host.events.size() == 2);
    expect_button(host.events[1], SurfaceButton::Shift, false);
}

static void shift_latch() {
    TestHost host;
    host.press(SurfaceButton::Shift, true, true);
    assert(host.shift_latched() && host.events.size() == 1);
    expect_button(host.events[0], SurfaceButton::Shift, true);
    host.events.clear();
    host.pad(16, true); // no such pad
    host.pad(0, true);
    host.pad(0, false);
    assert(host.events.size() == 3 && !host.shift_latched());
    expect(host.events[0], 0x99, surface_pad_notes[0], 100);
    expect(host.events[1], 0x89, surface_pad_notes[0], 0);
    expect_button(host.events[2], SurfaceButton::Shift, false);
}

static void space_play_stop() {
    TestHost host;
    const uint8_t play = surface_buttons[size_t(SurfaceButton::Play)].number;
    host.surface_packet(surface_cc_packet(play, uint8_t(ButtonLight::Bright)));
    host.key(KEY_SPACE, true, false);
    host.key(KEY_SPACE, false, false);
    assert(host.events.size() == 2);
    expect_button(host.events[0], SurfaceButton::Stop, true);
    expect_button(host.events[1], SurfaceButton::Stop, false);
    host.events.clear();
    host.surface_packet(surface_cc_packet(play, uint8_t(ButtonLight::Off)));
    host.key(KEY_SPACE, true, false);
    host.key(KEY_SPACE, false, false);
    assert(host.events.size() == 2);
    expect_button(host.events[0], SurfaceButton::Play, true);
    expect_button(host.events[1], SurfaceButton::Play, false);
}

static void fader_clamp_and_positions() {
    TestHost host;
    host.control(SurfaceControl::Fader, 200);
    assert(host.control_value(SurfaceControl::Fader) == 127);
    assert(host.events.size() == 1 && host.events[0].value == 127);
    const auto positions = host.positions();
    assert(positions.size() == 4);
    expect(positions[3], 0xb0, control_cc(SurfaceControl::Fader), 127);
}

static void scroll_fractions() { // a touchpad's fractions of a notch add up to steps
    TestHost host;
    HostPanelItem knob;
    knob.kind = HostPanelItem::Kind::Knob;
    knob.id = int(SurfaceControl::K2);
    HostDrawn drawn(host, knob);
    assert(!drawn.scroll(0.4) && !drawn.scroll(0.4) && drawn.scroll(0.4));
    assert(host.control_value(SurfaceControl::K2) == 1 && host.events.size() == 1);
}

static void rgb_packet() {
    TestHost host;
    host.surface_packet(surface_rgb_packet(0, Rgb {127, 0, 64}));
    const uint32_t colour = host.pad_colour(0);
    assert((colour >> 16) == 255 && colour != 0);
    host.surface_packet(surface_rgb_packet(surface_fader_light, Rgb {127, 127, 127}));
    assert(host.pad_colour(0) == colour);
}

static void panel_layout() {
    const auto root = host_panel_layout();
    for (size_t i = 0; i < root.children.size(); ++i) {
        const auto& a = root.children[i];
        assert(a.x >= 0 && a.y >= 0 && a.x + a.w <= root.cols && a.y + a.h <= root.rows);
        for (size_t j = i + 1; j < root.children.size(); ++j) {
            const auto& b = root.children[j];
            assert(!(a.x < b.x + b.w && a.x + a.w > b.x && a.y < b.y + b.h && a.y + a.h > b.y));
        }
        if (a.kind == HostPanelItem::Kind::Pad && a.id == 0) {
            assert(host_label(a, false, false) == "1" && host_label(a, true, false) == "FULL LEVEL");
            assert(host_label(a, true, true) == "Z" && host_tooltip(a) == "1  (Z)");
        }
        if (a.kind == HostPanelItem::Kind::Knob && a.id == int(SurfaceControl::K1)) assert(host_label(a, false, true) == "6/5");
    }
}

static void window_size() {
    int width = 0, height = 0;
    host_window_size(3840, 2100, width, height);
    assert(height == host_window_max_height);
    assert(width == int(host_panel_width * double(host_window_max_height) / host_panel_height));
    host_window_size(1366, 728, width, height);
    assert(width < 1366 && height < 728);
    assert(std::abs(width * host_panel_height - height * host_panel_width) < host_panel_height);
}

static void label_fit() {
    int px = 0;
    const auto measure = [](const std::string& line, int size) { return line.size() * size * 0.6; };
    assert(host_fit_label("SEQ", 60, 30, measure, px) == "SEQ" && px == 12);
    assert(host_fit_label("UNMUTE ALL", 60, 30, measure, px) == "UNMUTE ALL" && px == 10);
    assert(host_fit_label("SAMPLE SELECT", 60, 30, measure, px) == "SAMPLE\nSELECT" && px == 12);
}

int main() {
    key_table();
    key_map();
    shared_host_key();
    shift_latch();
    space_play_stop();
    fader_clamp_and_positions();
    scroll_fractions();
    rgb_packet();
    panel_layout();
    window_size();
    label_fit();
}
