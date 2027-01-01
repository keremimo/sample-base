// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2027 Markus Sunela
#include "runtime/options.h"
#include <unistd.h>
#include <cassert>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <vector>

static Options parse(std::vector<std::string> args) {
    args.insert(args.begin(), "sample-base");
    std::vector<char*> argv;
    for (auto& arg : args) argv.push_back(arg.data());
    return parse_options(int(argv.size()), argv.data());
}

int main() {
    setenv("XDG_RUNTIME_DIR", "/run/user/1001", 1);
    const auto defaults = parse({});
#ifdef HOST_BUILD
    assert(defaults.runtime == "/run/user/1001/sample-base" && !defaults.surface_required);
    assert(defaults.audio_output == "default" && defaults.audio_input == "off" && defaults.headless);
    assert(defaults.usb_output == "off" && !defaults.usb_stems);
    unsetenv("XDG_RUNTIME_DIR");
    assert(parse({"--ctl", "status"}).runtime == "/tmp/sample-base-" + std::to_string(getuid()));
    const auto given = parse({"--audio-output", "hw:I2S,0", "--sd-card-root", "/card"});
    assert(given.audio_output == "hw:I2S,0" && given.sd_card_root == "/card");
#else
    assert(defaults.runtime == "/run/sample-base" && defaults.surface_required);
    assert(defaults.audio_output == "hw:I2S,0" && defaults.usb_output == "auto" && defaults.usb_stems);
    bool refused = false;
    try { parse({"--sd-card-root", "/card"}); } catch (const std::runtime_error&) { refused = true; }
    assert(refused);
#endif
}
