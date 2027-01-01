// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2027 Markus Sunela
#pragma once
#include <juce_graphics/juce_graphics.h>
#include <cstdint>
#include "drivers/display_canvas.h"

// A screen's frame counters: on the panel what went over SPI.
struct DisplayStats {
    uint64_t presented = 0; // Frames handed to present(), changed or not
    uint64_t pushed = 0;    // Frames that changed and went to the panel
    uint64_t pixels = 0;    // Pixels sent, 2 bytes each over SPI
    uint64_t clips = 0;     // Rectangles sent, each its own flush
    // Panel push times. full: the latest whole-screen push.
    uint32_t last_push_us = 0, max_push_us = 0, full_push_us = 0;
};

// What shows the app's frames: the panel (Display).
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
