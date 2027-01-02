// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "runtime/options.h"
#include "runtime/util.h"
#include <unistd.h>
#include <cstdlib>
#include <cstring>

Options parse_options(int argc, char** argv, const std::string& default_app) {
    Options options;
    options.app = default_app;
#ifdef HOST_BUILD
    options.audio_output = "default"; // the host's ALSA default
    options.audio_input = "off";       // no microphone unless given
    const char* xdg = std::getenv("XDG_RUNTIME_DIR");
    options.runtime = xdg && *xdg ? std::string(xdg) + "/sample-base" : "/tmp/sample-base-" + std::to_string(getuid());
    options.usb_output = "off";
    options.usb_stems = false;
    options.surface_required = false;
#if defined(HOST_SCREEN_GTK) && defined(HOST_SCREEN_QT)
    const char* desktop = std::getenv("XDG_CURRENT_DESKTOP");
    options.screen = desktop && (std::strstr(desktop, "KDE") || std::strstr(desktop, "LXQt")) ? "qt" : "gtk";
#elif defined(HOST_SCREEN_GTK)
    options.screen = "gtk";
#elif defined(HOST_SCREEN_QT)
    options.screen = "qt";
#else
    options.headless = true; // no window built in
#endif
#endif
    using Mode = Options::Mode;
    bool headless = false; // --headless wins over --screen, whatever the order
    for (int i = 1; i < argc; ++i) {
        std::string option = argv[i];
        if (option == "--headless") headless = true;
        else if (option == "--no-surface") options.surface_required = false;
        else if (option == "--hardware" && argc == 2) { options.mode = Mode::Hardware; return options; }
        else if (option == "--ctl-stream") { options.mode = Mode::ControlStream; return options; }
        else if (option == "--ctl") {
            require(i + 1 < argc, "Control command is missing");
            for (++i; i < argc; ++i) { if (!options.command.empty()) options.command += ' '; options.command += argv[i]; }
            options.mode = Mode::Control; return options;
        } else {
            require(i + 1 < argc, "Missing option value");
            std::string value = argv[++i];
            if (option == "--app") options.app = value;
#ifdef HOST_BUILD
            else if (option == "--screen") {
                require(value == "qt" || value == "gtk", "--screen takes gtk or qt");
                options.screen = value;
                options.headless = false;
            }
            else if (option == "--sd-card-root") options.sd_card_root = value;
#endif
            else if (option == "--audio-output") options.audio_output = value;
            else if (option == "--audio-input") options.audio_input = value;
            else if (option == "--usb-input") options.usb_input = value;
            else if (option == "--usb-output") options.usb_output = value;
            else if (option == "--usb-stems") {
                require(value == "on" || value == "off", "--usb-stems takes on or off");
                options.usb_stems = value == "on";
            }
            else if (option == "--runtime-dir") options.runtime = value;
            else if (option == "--seconds") require(parse_unsigned(value, options.seconds) && options.seconds <= 86400, "Invalid session duration");
            else throw std::runtime_error("Unknown option: " + option);
        }
    }
    if (headless) options.headless = true;
    return options;
}
