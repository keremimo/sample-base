// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
// The gadget's network function taken out before the port becomes a USB host and made again after it, on a
// temporary folder that behaves as configfs does: mkdir() makes a function's attributes, rmdir() takes a whole
// function but not a linked one, and the links keep the order they were made in.
#include "drivers/usb_gadget.h"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); std::exit(1); } } while (0)
namespace fs = std::filesystem;

static std::vector<std::string> made; // the links' names, as they were made
static bool refuse_removal = false;
static std::string slurp(const fs::path& path) { std::ifstream in(path); std::stringstream text; text << in.rdbuf(); return text.str(); }
static void put(const fs::path& path, const std::string& text) { std::ofstream(path, std::ios::binary) << text; }

extern "C" int mkdir(const char* path, mode_t) {
    if (mkdirat(AT_FDCWD, path, 0755) != 0) return -1; // std::filesystem's own would come back here on Linux
    if (fs::path(path).filename().string().rfind("ncm.", 0) == 0) {
        for (auto name : {"dev_addr", "host_addr"}) put(fs::path(path) / name, "aa:aa:aa:aa:aa:aa\n"); // random ones
        put(fs::path(path) / "qmult", "5\n"); put(fs::path(path) / "max_segment_size", "1514\n");
        put(fs::path(path) / "ifname", "usb%d\n");
        fs::create_directories(fs::path(path) / "os_desc/interface.ncm");
        for (auto name : {"compatible_id", "sub_compatible_id"}) put(fs::path(path) / "os_desc/interface.ncm" / name, std::string(8, '\0'));
    }
    return 0;
}
extern "C" int rmdir(const char* path) {
    std::error_code ec;
    for (const auto& link : fs::directory_iterator(fs::path(path).parent_path().parent_path() / "configs/c.1", ec))
        if (link.is_symlink() && fs::read_symlink(link.path()).filename() == fs::path(path).filename()) { errno = EBUSY; return -1; }
    if (refuse_removal || !fs::exists(path)) { errno = refuse_removal ? EBUSY : ENOENT; return -1; }
    fs::remove_all(path);
    return 0;
}
extern "C" int symlink(const char* target, const char* path) {
    if (symlinkat(target, AT_FDCWD, path) != 0) return -1;
    made.push_back(fs::path(path).filename().string());
    return 0;
}

int main(int argc, char** argv) {
    CHECK(argc == 2);
    const fs::path top = argv[1], root = top / "usb_gadget", gadget = root / "ac50", config = gadget / "configs/c.1", net = top / "net";
    const fs::path network = gadget / "functions/ncm.network", saved = top / "saved";
    fs::create_directories(config); fs::create_directories(gadget / "functions"); fs::create_directories(net / "usb0");
    put(gadget / "UDC", "\n"); // unbound by the caller
    for (auto name : {"uac2.audio", "midi.midi"}) fs::create_directory(gadget / "functions" / name);
    std::string error;
    auto out = [&] { error.clear(); return gadget_take_network_out(error, root.string(), saved.string(), net.string()); };
    auto back = [&] { error.clear(); made.clear(); return gadget_put_network_back(error, root.string(), saved.string()); };
    auto linked = [&](const char* name) { return fs::is_symlink(config / name); };

    CHECK(out() && !fs::exists(saved));                       // no network function: nothing to do
    CHECK(back() && made.empty());
    CHECK(!gadget_network_out(saved.string()));

    CHECK(mkdir(network.c_str(), 0755) == 0);
    put(network / "dev_addr", "02:03:69:cd:0b:40\n"); put(network / "host_addr", "06:54:02:dd:d8:e7\n");
    put(network / "qmult", "7\n"); put(network / "ifname", "usb0\n");
    put(network / "os_desc/interface.ncm/compatible_id", std::string("WINNCM\0\0", 8));
    for (auto name : {"uac2.audio", "ncm.network", "midi.midi"}) CHECK(symlink((gadget / "functions" / name).c_str(), (config / name).c_str()) == 0);

    // A kernel that takes the interface off its gadget at the unbind (6.18): it stays.
    CHECK(out() && linked("ncm.network") && !fs::exists(saved));

    // Firmware 1.3's leaves it there: out, what it was kept.
    fs::create_symlink("../../../gadget.0", net / "usb0/device"); // points at nothing, as in host mode
    CHECK(out());
    CHECK(!linked("ncm.network") && !fs::exists(network) && linked("uac2.audio") && linked("midi.midi"));
    CHECK(gadget_network_out(saved.string()));
    CHECK(out() && gadget_network_out(saved.string()));       // twice: what was kept stays

    // Back as it was. The gadget stays unbound: the caller binds it.
    CHECK(back());
    CHECK(slurp(network / "dev_addr") == "02:03:69:cd:0b:40\n" && slurp(network / "host_addr") == "06:54:02:dd:d8:e7\n");
    CHECK(slurp(network / "qmult") == "7\n" && slurp(network / "max_segment_size") == "1514\n");
    CHECK(slurp(network / "os_desc/interface.ncm/compatible_id") == "WINNCM\n");
    CHECK(slurp(network / "os_desc/interface.ncm/sub_compatible_id") == std::string(8, '\0')); // it had none
    CHECK(fs::read_symlink(config / "ncm.network") == network);
    CHECK(made.size() == 3 && slurp(gadget / "UDC") == "\n" && !fs::exists(saved));
    CHECK(back() && made.empty());                            // once

    // The order the links had comes back from the kept line (a plain folder does not keep one by itself).
    put(saved, "ncm.network 02:03:69:cd:0b:40 06:54:02:dd:d8:e7 5 1514 WINNCM - uac2.audio ncm.network midi.midi\n");
    fs::remove(config / "ncm.network"); CHECK(rmdir(network.c_str()) == 0);
    CHECK(back() && (made == std::vector<std::string> {"uac2.audio", "ncm.network", "midi.midi"}));

    // A webcam linked meanwhile: after the audio, and the network last (its endpoint's FIFO).
    put(saved, "ncm.network 02:03:69:cd:0b:40 06:54:02:dd:d8:e7 5 1514 WINNCM - uac2.audio ncm.network midi.midi\n");
    fs::remove(config / "ncm.network"); CHECK(rmdir(network.c_str()) == 0);
    fs::create_directory(gadget / "functions/uvc.screen");
    fs::create_symlink(gadget / "functions/uvc.screen", config / "uvc.screen");
    CHECK(back() && (made == std::vector<std::string> {"uac2.audio", "uvc.screen", "midi.midi", "ncm.network"}));
    fs::remove(config / "uvc.screen");

    // Ended half way the last time, every link taken and none made again: all of them come back, in their order. One
    // whose function has gone does not.
    put(saved, "ncm.network 02:03:69:cd:0b:40 06:54:02:dd:d8:e7 5 1514 WINNCM - uac2.audio ncm.network midi.midi uvc.gone\n");
    for (auto name : {"uac2.audio", "ncm.network", "midi.midi"}) fs::remove(config / name);
    CHECK(back() && (made == std::vector<std::string> {"uac2.audio", "ncm.network", "midi.midi"}) && !fs::exists(saved));

    // It will not go: an error, its link back, nothing kept.
    put(network / "ifname", "usb0\n"); // named once it is bound
    refuse_removal = true;
    CHECK(!out() && !error.empty() && linked("ncm.network") && fs::exists(network) && !fs::exists(saved));
    refuse_removal = false;

    // A line that is not one of ours makes nothing.
    put(saved, "../../evil x\n");
    CHECK(!back() && made.empty() && !fs::exists(saved));
}
