// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2027 Markus Sunela
#pragma once
#include <juce_graphics/juce_graphics.h>
#include <cstdint>
#include "drivers/display_canvas.h"

// A screen's frame counters: on the panel what went over SPI, in a host
// build's window the changed frames queued for a repaint.
struct DisplayStats {
    uint64_t presented = 0; // Frames handed to present(), changed or not
    uint64_t pushed = 0;    // Changed frames sent or queued, not coalesced ones
    uint64_t pixels = 0;    // Pixels in those frames
    uint64_t clips = 0;     // Panel rectangles sent, each its own flush; 0 on a host
    // Panel push times; hosts leave these zero. full: the latest whole-screen push.
    uint32_t last_push_us = 0, max_push_us = 0, full_push_us = 0;
};

// What shows the app's frames: the panel (Display), or in a host build a
// window (drivers/display_host.h).
class Screen {
public:
    static constexpr int width = 320, height = 240;
    virtual ~Screen() = default;
    // Screen thread: queues `image` (ARGB, 320 x 240). False when it matches the last frame queued.
    virtual bool present(const juce::Image& image) = 0;
    virtual DisplayStats stats() const = 0;
    // The image run_app draws (drivers/display_canvas.h).
    virtual DisplayCanvas canvas() const { return {}; }
};
