// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "drivers/hardware_midi.h"
#include "drivers/platform.h"
#include <algorithm>
#include <chrono>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>
#include <time.h>
#include <sstream>

#ifdef HOST_BUILD
constexpr const char* seq_client_name = "sample-base";
#endif

struct HardwareMidi::Port {
    MidiPortInfo info;
    snd_rawmidi_t *input = nullptr, *output = nullptr;
    bool is_seq = false, seq_in = false, seq_out = false; // an ALSA sequencer port ("seq:client:port")
    int dest_client = -1, dest_port = -1;                  // where its output goes
    snd_seq_t* seq = nullptr;                              // shared handle, kept for subscription teardown
    int seq_port = -1;                                     // the app's port on that handle
    MidiStreamParser parser;
    std::array<MidiPacket, HardwareMidi::output_packets + 1> pending {};
    unsigned head = 0, tail = 0, offset = 0;
    bool stamped = false; // the kernel stamps what arrives (CLOCK_MONOTONIC, at receipt in the driver)
    ~Port() {
#ifdef HOST_BUILD
        if (seq) {
            if (seq_in) snd_seq_disconnect_from(seq, seq_port, dest_client, dest_port);
            if (seq_out) snd_seq_disconnect_to(seq, seq_port, dest_client, dest_port);
        }
#endif
        // Nonblocking close: never drain an absent USB device indefinitely.
        if (input) snd_rawmidi_close(input);
        if (output) { snd_rawmidi_drop(output); snd_rawmidi_close(output); }
    }
};

std::vector<MidiPortInfo> HardwareMidi::enumerate() {
#ifdef HOST_BUILD
    snd_seq_t* seq = nullptr;
    if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_DUPLEX, SND_SEQ_NONBLOCK) < 0) return enumerate_ports(nullptr);
    auto ports = enumerate_ports(seq);
    snd_seq_close(seq);
    return ports;
#else
    return enumerate_ports(nullptr);
#endif
}

// `seq`: a host build's sequencer handle, whose own client is left out.
std::vector<MidiPortInfo> HardwareMidi::enumerate_ports([[maybe_unused]] snd_seq_t* seq) {
    std::vector<MidiPortInfo> result;
    snd_ctl_card_info_t* card_info; snd_ctl_card_info_alloca(&card_info);
    snd_rawmidi_info_t* info; snd_rawmidi_info_alloca(&info);
#ifdef HOST_BUILD
    // With the sequencer no rawmidi: a device's substream held open here is closed to the host's other apps.
    const bool raw = !seq;
#else
    const bool raw = true;
#endif
    int card = -1;
    for (unsigned cards = 0; raw && cards < 64 && snd_card_next(&card) >= 0 && card >= 0; ++cards) {
        snd_ctl_t* ctl = nullptr;
        std::string address = "hw:" + std::to_string(card);
        if (snd_ctl_open(&ctl, address.c_str(), SND_CTL_NONBLOCK) < 0) continue;
        if (snd_ctl_card_info(ctl, card_info) < 0) { snd_ctl_close(ctl); continue; }
        std::string id = snd_ctl_card_info_get_id(card_info), name = snd_ctl_card_info_get_name(card_info);
        int device = -1;
        for (unsigned devices = 0; devices < 64 && snd_ctl_rawmidi_next_device(ctl, &device) >= 0 && device >= 0; ++devices) {
            unsigned count = 0;
            for (auto direction : {SND_RAWMIDI_STREAM_INPUT, SND_RAWMIDI_STREAM_OUTPUT}) {
                snd_rawmidi_info_set_device(info, unsigned(device));
                snd_rawmidi_info_set_stream(info, direction);
                snd_rawmidi_info_set_subdevice(info, 0);
                if (snd_ctl_rawmidi_info(ctl, info) >= 0) count = std::max(count, snd_rawmidi_info_get_subdevices_count(info));
            }
            for (unsigned sub = 0; sub < std::min(count, 32u) && result.size() < 64; ++sub) {
                MidiPortInfo port;
                port.address = address + "," + std::to_string(device) + "," + std::to_string(sub);
                port.card = id; port.name = name; port.driver = snd_ctl_card_info_get_driver(card_info);
                port.surface = id == "Surface" || name == "Control Surface";
                for (auto direction : {SND_RAWMIDI_STREAM_INPUT, SND_RAWMIDI_STREAM_OUTPUT}) {
                    snd_rawmidi_info_set_device(info, unsigned(device));
                    snd_rawmidi_info_set_subdevice(info, sub);
                    snd_rawmidi_info_set_stream(info, direction);
                    if (snd_ctl_rawmidi_info(ctl, info) < 0) continue;
                    if (direction == SND_RAWMIDI_STREAM_INPUT) port.input = true; else port.output = true;
                    const char* label = snd_rawmidi_info_get_subdevice_name(info);
                    if (label && *label) port.name = name + " / " + label;
                }
                result.push_back(port);
            }
        }
        snd_ctl_close(ctl);
    }
#ifdef HOST_BUILD
    // The ALSA sequencer's ports too, "seq:client:port": a host's USB MIDI and its apps. Left out: the system
    // client, Midi Through (Thru to it would come straight back) and this app's own client, a running one's too.
    if (seq) {
        snd_seq_client_info_t* cinfo; snd_seq_client_info_alloca(&cinfo);
        snd_seq_port_info_t* pinfo; snd_seq_port_info_alloca(&pinfo);
        const int own_client = snd_seq_client_id(seq);
        snd_seq_client_info_set_client(cinfo, -1);
        while (result.size() < 64 && snd_seq_query_next_client(seq, cinfo) >= 0) {
            const int client = snd_seq_client_info_get_client(cinfo);
            const char* name = snd_seq_client_info_get_name(cinfo);
            if (client == own_client || client == SND_SEQ_CLIENT_SYSTEM || std::strcmp(name, "Midi Through") == 0 ||
                std::strcmp(name, seq_client_name) == 0)
                continue;
            snd_seq_port_info_set_client(pinfo, client);
            snd_seq_port_info_set_port(pinfo, -1);
            while (result.size() < 64 && snd_seq_query_next_port(seq, pinfo) >= 0) {
                const unsigned caps = snd_seq_port_info_get_capability(pinfo);
                if (!(caps & (SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_WRITE))) continue;
                if (!(snd_seq_port_info_get_type(pinfo) & (SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION))) continue;
                MidiPortInfo port;
                port.address = "seq:" + std::to_string(client) + ":" + std::to_string(snd_seq_port_info_get_port(pinfo));
                port.card = "seq";
                port.name = snd_seq_client_info_get_name(cinfo);
                if (const char* label = snd_seq_port_info_get_name(pinfo); label && *label) { port.name += " / "; port.name += label; }
                port.driver = "ALSA sequencer";
                port.input = (caps & SND_SEQ_PORT_CAP_READ) != 0;
                port.output = (caps & SND_SEQ_PORT_CAP_WRITE) != 0;
                result.push_back(std::move(port));
            }
        }
    }
    for (auto& port : result) port.host = true;
#endif
    return result;
}

#ifdef HOST_BUILD
bool seq_midi_event(snd_midi_event_t* coder, const uint8_t* bytes, unsigned size, snd_seq_event_t* event) {
    snd_seq_ev_clear(event);
    if (!size) return false;
    if (bytes[0] == 0xf0 || bytes[0] == 0xf7 || bytes[0] < 0x80) { // SysEx, or a piece of one
        snd_seq_ev_set_sysex(event, size, const_cast<uint8_t*>(bytes));
        return true;
    }
    snd_midi_event_reset_encode(coder);
    return snd_midi_event_encode(coder, bytes, long(size), event) == long(size) && event->type != SND_SEQ_EVENT_NONE;
}
#endif

// Inputs ask the kernel to stamp bytes as its driver receives them (rawmidi
// framing mode, Linux 5.14 and alsa-lib 1.2.6 on), in CLOCK_MONOTONIC, the
// clock steady_clock reads; without it the read time stands in.
static bool open_input(snd_rawmidi_t*& input, const std::string& address, bool& stamped) {
    stamped = false;
    if (snd_rawmidi_open(&input, nullptr, address.c_str(), SND_RAWMIDI_NONBLOCK) < 0) { input = nullptr; return false; }
    snd_rawmidi_params_t* params; snd_rawmidi_params_alloca(&params);
    stamped = snd_rawmidi_params_current(input, params) >= 0 &&
              snd_rawmidi_params_set_read_mode(input, params, SND_RAWMIDI_READ_TSTAMP) >= 0 &&
              snd_rawmidi_params_set_clock_type(input, params, SND_RAWMIDI_CLOCK_MONOTONIC) >= 0 &&
              snd_rawmidi_params(input, params) >= 0;
    return true;
}

// The shared sequencer handle and the app's port; host build only.
bool HardwareMidi::open_seq() {
#ifdef HOST_BUILD
    if (seq) return true;
    if (!seq_coder) {
        if (snd_midi_event_new(16, &seq_coder) < 0) { seq_coder = nullptr; return false; }
        snd_midi_event_no_status(seq_coder, 1); // each message with its status byte
    }
    // Retried once a second: not while its device is missing or not the user's, whose alsa-lib message came once.
    if (seq_tried && access("/dev/snd/seq", R_OK | W_OK) != 0) return false;
    seq_tried = true;
    if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_DUPLEX, SND_SEQ_NONBLOCK) < 0) { seq = nullptr; return false; }
    snd_seq_set_client_name(seq, seq_client_name);
    snd_seq_port_info_t* pinfo; snd_seq_port_info_alloca(&pinfo);
    snd_seq_port_info_set_name(pinfo, "midi");
    snd_seq_port_info_set_capability(pinfo, SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_WRITE |
                                      SND_SEQ_PORT_CAP_SUBS_READ | SND_SEQ_PORT_CAP_SUBS_WRITE);
    snd_seq_port_info_set_type(pinfo, SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
    if (snd_seq_create_port(seq, pinfo) < 0) { snd_seq_close(seq); seq = nullptr; return false; }
    seq_port = snd_seq_port_info_get_port(pinfo);
    return true;
#else
    return false;
#endif
}

#ifdef HOST_BUILD
// Whether `sender`'s events still go to `dest`: a client that left took its subscriptions, one back under the same
// number has none.
static bool subscribed(snd_seq_t* seq, int sender_client, int sender_port, int dest_client, int dest_port) {
    snd_seq_port_subscribe_t* sub; snd_seq_port_subscribe_alloca(&sub);
    const snd_seq_addr_t sender {uint8_t(sender_client), uint8_t(sender_port)}, dest {uint8_t(dest_client), uint8_t(dest_port)};
    snd_seq_port_subscribe_set_sender(sub, &sender);
    snd_seq_port_subscribe_set_dest(sub, &dest);
    return snd_seq_get_port_subscription(seq, sub) >= 0;
}
#endif

bool HardwareMidi::setup_seq_port(Port& port) {
#ifdef HOST_BUILD
    if (!open_seq()) return false;
    port.seq = seq;
    port.seq_port = seq_port;
    const int own = snd_seq_client_id(seq);
    bool gone = false;
    if (port.seq_in && (!port.info.input || !subscribed(seq, port.dest_client, port.dest_port, own, seq_port))) {
        snd_seq_disconnect_from(seq, seq_port, port.dest_client, port.dest_port);
        port.seq_in = false;
        gone = true;
    }
    if (port.seq_out && (!port.info.output || !subscribed(seq, own, seq_port, port.dest_client, port.dest_port))) {
        snd_seq_disconnect_to(seq, seq_port, port.dest_client, port.dest_port);
        port.seq_out = false;
    }
    if (port.info.input && !port.seq_in && snd_seq_connect_from(seq, seq_port, port.dest_client, port.dest_port) >= 0)
        port.seq_in = true;
    if (port.info.output && !port.seq_out && snd_seq_connect_to(seq, seq_port, port.dest_client, port.dest_port) >= 0)
        port.seq_out = true;
    return gone;
#else
    (void)port;
    return false;
#endif
}

HardwareMidi::HardwareMidi() : wake_fd(eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)) {
#ifdef HOST_BUILD
    open_seq();
#endif
    rescan();
}
HardwareMidi::~HardwareMidi() {
    ports.clear(); // disconnect subscriptions while the shared sequencer handle is still open
#ifdef HOST_BUILD
    if (seq) { snd_seq_close(seq); seq = nullptr; }
    if (seq_coder) snd_midi_event_free(seq_coder);
#endif
    if (wake_fd >= 0) ::close(wake_fd);
}
bool HardwareMidi::rescan() {
#ifdef HOST_BUILD
    if (!seq) open_seq();
#endif
    auto found = enumerate_ports(seq);
    bool lost = false;
    ports.erase(std::remove_if(ports.begin(), ports.end(), [&](const auto& port) {
        auto match = std::find_if(found.begin(), found.end(), [&](const auto& info) {
            return info.address == port->info.address && info.card == port->info.card &&
                   info.name == port->info.name && info.driver == port->info.driver;
        });
        if (match == found.end()) { lost = lost || port->input != nullptr || port->seq_in; return true; }
        port->info.input = match->input; port->info.output = match->output; // as it is now
        return false;
    }), ports.end());
    for (auto& port : ports) {
        if (port->is_seq) { lost = setup_seq_port(*port) || lost; continue; }
        if (port->info.output && !port->output && snd_rawmidi_open(nullptr, &port->output, port->info.address.c_str(), SND_RAWMIDI_NONBLOCK) < 0) port->output = nullptr;
        if (port->info.input && !port->input) open_input(port->input, port->info.address, port->stamped);
    }
    for (const auto& info : found) {
        if (ports.size() >= 32) break;
        if (std::any_of(ports.begin(), ports.end(), [&](const auto& port) { return port->info.address == info.address; })) continue;
        auto port = std::make_unique<Port>(); port->info = info;
        if (std::sscanf(info.address.c_str(), "seq:%d:%d", &port->dest_client, &port->dest_port) == 2) {
            port->is_seq = true;
            setup_seq_port(*port);
        } else {
            if (info.input) open_input(port->input, info.address, port->stamped);
            if (info.output && snd_rawmidi_open(nullptr, &port->output, info.address.c_str(), SND_RAWMIDI_NONBLOCK) < 0) port->output = nullptr;
        }
        if (port->input || port->output || port->seq_in || port->seq_out) ports.push_back(std::move(port));
    }
    list_open();
    return lost;
}
void HardwareMidi::list_open() {
    ++changes;
    open.clear();
    for (const auto& port : ports) {
        MidiPortInfo info = port->info;
        info.input = port->input != nullptr || port->seq_in; info.output = port->output != nullptr || port->seq_out;
        open.push_back(std::move(info));
    }
}
void HardwareMidi::wait(long long timeout_ns) {
    if (timeout_ns <= 0) return;
    pollfd fds[64];
    nfds_t count = 0;
    if (wake_fd >= 0) fds[count++] = {wake_fd, POLLIN, 0};
    for (auto& port : ports) {
        if (port->is_seq) continue;
        if (!port->input) continue;
        int room = int(sizeof(fds) / sizeof(fds[0])) - int(count);
        int n = room > 0 ? snd_rawmidi_poll_descriptors(port->input, fds + count, unsigned(room)) : 0;
        if (n > 0) count += nfds_t(n);
    }
#ifdef HOST_BUILD
    if (seq) { // one sequencer handle serves every "seq:" input
        int room = int(sizeof(fds) / sizeof(fds[0])) - int(count);
        int n = room > 0 ? snd_seq_poll_descriptors(seq, fds + count, unsigned(room), POLLIN) : 0;
        if (n > 0) count += nfds_t(n);
    }
#endif
    timespec limit {time_t(timeout_ns / 1000000000LL), long(timeout_ns % 1000000000LL)};
    ppoll(count ? fds : nullptr, count, &limit, nullptr);
    uint64_t woken = 0;
    if (wake_fd >= 0 && ::read(wake_fd, &woken, sizeof(woken)) < 0) {} // cleared for the next wait
}
void HardwareMidi::read(const Receive& receive) {
#ifdef HOST_BUILD
    if (seq) { // sequencer inputs share the one handle; each event says its source
        snd_seq_event_t* ev = nullptr;
        // 64 a batch, then on while the library's buffer holds more: no poll wakes for those.
        for (unsigned batch = 0; (batch < 64 || snd_seq_event_input_pending(seq, 0) > 0)
                                 && snd_seq_event_input(seq, &ev) >= 0; ++batch) {
            uint8_t bytes[16];
            const uint8_t* data = bytes;
            long size = 0;
            if (ev->type == SND_SEQ_EVENT_SYSEX) { data = static_cast<const uint8_t*>(ev->data.ext.ptr); size = long(ev->data.ext.len); }
            else size = snd_midi_event_decode(seq_coder, bytes, sizeof bytes, ev); // negative for no MIDI
            Port* source = nullptr;
            for (auto& p : ports)
                if (p->is_seq && p->dest_client == ev->source.client && p->dest_port == ev->source.port) { source = p.get(); break; }
            const uint64_t when = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
            for (long i = 0; source && i < size; ++i) source->parser.feed(data[i], [&](const MidiPacket& packet) {
                MidiPacket timed = packet;
                timed.timestamp_ns = when;
                receive(source->info, timed);
            });
            snd_seq_free_event(ev); // after the SysEx bytes it points into are read
        }
    }
#endif
    for (auto& port : ports) {
        if (port->is_seq || !port->input) continue;
        uint8_t bytes[256];
        for (unsigned batch = 0; batch < 8; ++batch) {
            timespec stamp {};
            auto size = port->stamped ? snd_rawmidi_tread(port->input, &stamp, bytes, sizeof(bytes))
                                      : snd_rawmidi_read(port->input, bytes, sizeof(bytes));
            if (size == -EAGAIN || size == 0) break;
            if (size < 0) {
                ++input_errors;
                // Reopen on the next scan, even when ALSA recycled the number.
                MidiPacket panic; panic.size = 3; panic.bytes[0] = 0xb0; panic.bytes[1] = 120;
                receive(port->info, panic);
                snd_rawmidi_close(port->input); port->input = nullptr;
                if (port->output) { snd_rawmidi_drop(port->output); snd_rawmidi_close(port->output); port->output = nullptr; }
                break;
            }
            uint64_t when = port->stamped && (stamp.tv_sec || stamp.tv_nsec)
                ? uint64_t(stamp.tv_sec) * 1000000000ull + uint64_t(stamp.tv_nsec)
                : uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
            for (int i = 0; i < size; ++i) port->parser.feed(bytes[i], [&](const MidiPacket& packet) {
                MidiPacket timed = packet;
                timed.timestamp_ns = when;
                receive(port->info, timed);
            });
        }
    }
    auto before = ports.size();
    bool closed = false;
    for (const auto& port : ports) {
        const bool input = port->input != nullptr || port->seq_in;
        const bool output = port->output != nullptr || port->seq_out;
        for (const auto& info : open)
            if (info.address == port->info.address && (info.input != input || info.output != output)) closed = true;
    }
    ports.erase(std::remove_if(ports.begin(), ports.end(), [](const auto& p) {
        return !(p->input != nullptr || p->seq_in) && !(p->output != nullptr || p->seq_out);
    }), ports.end());
    if (closed || ports.size() != before) list_open();
}
bool HardwareMidi::send(const std::string& address, const MidiPacket& packet) {
    if (!packet.size || packet.size > packet.bytes.size()) return false;
    for (auto& port : ports) if (port->info.address == address && (port->output || port->seq_out)) {
        unsigned next = (port->head + 1) % port->pending.size();
        if (next == port->tail) { ++send_drops; return false; }
        port->pending[port->head] = packet; port->head = next; return true;
    }
    return false;
}
bool HardwareMidi::send_surface(const MidiPacket& packet) {
    for (const auto& port : ports) if (port->info.surface && (port->output || port->seq_out)) return send(port->info.address, packet);
    return false;
}
// Writes queued packets until the driver buffer is full. A full LED refresh
// is about 50 messages, so draining one packet per poll would drop most of it.
void HardwareMidi::flush() {
    for (auto& port : ports) {
#ifdef HOST_BUILD
        if (port->is_seq) {
            while (seq && port->seq_out && port->head != port->tail) {
                const auto& packet = port->pending[port->tail];
                snd_seq_event_t ev;
                int sent = -EINVAL;
                if (seq_midi_event(seq_coder, packet.bytes.data(), packet.size, &ev)) {
                    snd_seq_ev_set_source(&ev, seq_port);
                    snd_seq_ev_set_dest(&ev, port->dest_client, port->dest_port);
                    snd_seq_ev_set_direct(&ev);
                    sent = snd_seq_event_output_direct(seq, &ev);
                }
                if (sent == -EAGAIN) break; // the buffer is full: sent at the next flush
                if (sent < 0) ++send_drops;
                port->tail = (port->tail + 1) % port->pending.size();
            }
            continue;
        }
#endif
        while (port->output && port->head != port->tail) {
            const auto& packet = port->pending[port->tail];
            unsigned remaining = packet.size - port->offset;
            auto size = snd_rawmidi_write(port->output, packet.bytes.data() + port->offset, remaining);
            if (size == -EAGAIN || size == 0) break;
            if (size < 0) {
                ++send_drops; port->tail = port->head; port->offset = 0;
                snd_rawmidi_drop(port->output); snd_rawmidi_close(port->output); port->output = nullptr;
                break;
            }
            port->offset += unsigned(size);
            if (port->offset < packet.size) break; // short write: buffer full
            port->offset = 0; port->tail = (port->tail + 1) % port->pending.size();
        }
    }
}

// The MPC has no game controller.
void HardwareMidi::read_gamepad(const GamepadReceive&) {}
bool HardwareMidi::has_gamepad() const { return false; }

// Nor Ableton Move's controls.
void HardwareMidi::read_move(const MoveReceive&) {}
bool HardwareMidi::has_move() const { return false; }
void HardwareMidi::send_move_lights(const MoveLights&, std::chrono::steady_clock::time_point) {}

bool HardwareMidi::has_surface() const {
    return std::any_of(ports.begin(), ports.end(), [](const auto& p) { return p->info.surface && (p->input || p->seq_in); });
}
std::string HardwareMidi::json() const {
    std::ostringstream out; out << "{\"send_drops\":" << send_drops << ",\"input_errors\":" << input_errors << ",\"ports\":[";
    bool first = true;
    for (const auto& port : ports) {
        if (!first) out << ',';
        first = false;
        out << "{\"address\":" << json_string(port->info.address) << ",\"card\":" << json_string(port->info.card)
            << ",\"name\":" << json_string(port->info.name) << ",\"driver\":" << json_string(port->info.driver)
            << ",\"surface\":" << (port->info.surface ? "true" : "false")
            << ",\"input\":" << (port->input || port->seq_in ? "true" : "false") << ",\"output\":" << (port->output || port->seq_out ? "true" : "false")
            << ",\"sysex_drops\":" << port->parser.dropped_sysex() << '}';
    }
    return out.str() + "]}";
}

MidiPorts HardwareMidi::open_ports() const {
    MidiPorts result {{}, send_drops, input_errors};
    for (const auto& port : ports) {
        auto info = port->info;
        info.input = port->input != nullptr || port->seq_in; info.output = port->output != nullptr || port->seq_out;
        result.ports.push_back(info);
    }
    return result;
}

std::vector<std::string> HardwareMidi::outputs() const {
    std::vector<std::string> result;
    for (const auto& port : ports) if (port->output || port->seq_out) result.push_back(port->info.address);
    return result;
}
