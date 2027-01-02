// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2027 Markus Sunela
#include "runtime/control_socket.h"
#include <sys/file.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <cassert>
#include <stdexcept>
#include <string>

static bool refused(const std::string& runtime) {
    try { ControlServer server(runtime); } catch (const std::runtime_error&) { return true; }
    return false;
}

// The runtime directory is private; on a host build it is no link and one app's at a time, on the
// MPC /run/sample-base links to the release folder.
int main(int, char** argv) {
    umask(0077); // as main() sets it
    const std::string shared = std::string(argv[1]) + "/shared";
    mkdir(shared.c_str(), 0755);
    chmod(shared.c_str(), 0755);
    assert(refused(shared));
    const std::string linked = std::string(argv[1]) + "/linked", target = std::string(argv[1]) + "/target";
    mkdir(target.c_str(), 0700);
#ifndef HOST_BUILD
    assert(symlink(target.c_str(), linked.c_str()) == 0 && !refused(linked));
    const std::string open_link = std::string(argv[1]) + "/open-link";
    assert(symlink(shared.c_str(), open_link.c_str()) == 0 && refused(open_link));
#else
    assert(symlink(target.c_str(), linked.c_str()) == 0 && refused(linked));

    const std::string taken = std::string(argv[1]) + "/taken";
    mkdir(taken.c_str(), 0700);
    const int other = open((taken + "/lock").c_str(), O_RDWR | O_CREAT, 0600); // another instance's
    assert(other >= 0 && flock(other, LOCK_EX) == 0);
    assert(refused(taken));
    close(other);
    assert(!refused(taken));
    assert(!refused(taken)); // its own lock, taken again
    assert(refused(target));  // one runtime directory a process
#endif
}
