// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2027 Markus Sunela
#include "drivers/display_host.h"
#include <stdexcept>

#ifdef HOST_GUI

void HostWindow::start() {
    gui = std::thread([this] {
        std::exception_ptr failed;
        try { run_window(); } catch (...) { failed = std::current_exception(); }
        { std::lock_guard<std::mutex> lock(state_lock); error = failed; ended = true; }
        state_cv.notify_all();
    });
    std::unique_lock<std::mutex> lock(state_lock);
    state_cv.wait(lock, [this] { return opened || ended; });
    if (opened) return;
    if (error) std::rethrow_exception(error);
    throw std::runtime_error("The window did not open");
}

void HostWindow::stop() {
    post(Task::Quit);
    if (gui.joinable()) gui.join();
}

HostWindow::Shown::Shown(HostWindow& window) : window(window) {
    window.window_up = true;
    { std::lock_guard<std::mutex> lock(window.state_lock); window.shown = window.opened = true; }
    window.state_cv.notify_all();
}

HostWindow::Shown::~Shown() {
    std::lock_guard<std::mutex> lock(window.state_lock);
    window.shown = false; // no more posts: the widgets go next
    window.window_up = false;
    window.frame_posted.store(false); // posts the loop dropped
    window.refresh_posted.store(false);
}

bool HostWindow::post(Task task) {
    std::lock_guard<std::mutex> lock(state_lock);
    return shown && post_locked(task);
}

void HostWindow::run_task(Task task) {
    if (task == Task::Frame) frame_posted.store(false);
    if (task == Task::Refresh) refresh_posted.store(false);
    if (!window_up) return; // posted before the loop ended
    if (task == Task::Frame) repaint_screen();
    else if (task == Task::Refresh) refresh();
    else quit();
}

void HostWindow::lights_changed() {
    if (!refresh_posted.exchange(true) && !post(Task::Refresh)) refresh_posted.store(false);
}

bool HostWindow::present(const juce::Image& image) {
    presented.fetch_add(1, std::memory_order_relaxed);
    juce::Image::BitmapData bitmap(image, juce::Image::BitmapData::readOnly);
    if (bitmap.width != width || bitmap.height != height || bitmap.pixelStride != 4) return false;
    {
        std::lock_guard<std::mutex> lock(frame_lock);
        if (!host_frame_copy(bitmap.data, size_t(bitmap.lineStride), frame.data(), width * 3, have_frame)) return false;
        have_frame = true;
    }
    if (frame_posted.exchange(true)) return true; // its repaint is queued already
    if (!post(Task::Frame)) { // the window is gone
        frame_posted.store(false);
        std::lock_guard<std::mutex> lock(frame_lock);
        have_frame = false;
        return false;
    }
    pushed.fetch_add(1, std::memory_order_relaxed);
    pixels.fetch_add(uint64_t(width) * height, std::memory_order_relaxed);
    return true;
}

DisplayStats HostWindow::stats() const {
    DisplayStats s;
    s.presented = presented.load(std::memory_order_relaxed);
    s.pushed = pushed.load(std::memory_order_relaxed);
    s.pixels = pixels.load(std::memory_order_relaxed);
    return s;
}

#endif // HOST_GUI
