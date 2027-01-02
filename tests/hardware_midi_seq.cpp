// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2027 Markus Sunela
// HardwareMidi's sequencer ports on a fake sequencer (-Wl,--wrap): client 24 with port 3, and the clients the app opens.
#include "drivers/hardware_midi.h"
#include <algorithm>
#include <cassert>
#include <cerrno>
#include <deque>
#include <string>
#include <utility>
#include <vector>

namespace {
constexpr unsigned read_caps = SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ;
constexpr unsigned write_caps = SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE;
struct Seq { int client; std::string name = "temporary"; int from = 0, to = 0; };
struct ClientInfo { int client; const char* name; };
struct PortInfo { int client, port; const char* name; unsigned capability, type; };
std::vector<Seq*> seqs;
int next_client = 40, opens = 0, connects = 0, disconnects = 0, freed = 0, output_result = 0, card_scans = 0;
bool present = true;
unsigned caps = read_caps | write_caps;
std::deque<std::pair<int, snd_seq_event_t>> inbox; // snd_seq_event_input's result and event
std::vector<snd_seq_event_t> outbox;
Seq* of(snd_seq_t* seq) { return reinterpret_cast<Seq*>(seq); }
ClientInfo* of(const snd_seq_client_info_t* info) { return reinterpret_cast<ClientInfo*>(const_cast<snd_seq_client_info_t*>(info)); }
PortInfo* of(const snd_seq_port_info_t* info) { return reinterpret_cast<PortInfo*>(const_cast<snd_seq_port_info_t*>(info)); }
int subscribe(int port, int client, int their_port, int& count, int step) {
    assert(port == 7 && client == 24 && their_port == 3);
    if (step < 0 && !count) return -ENOENT; // gone with the client
    count += step;
    assert(count >= 0);
    ++(step > 0 ? connects : disconnects);
    return 0;
}
} // namespace

extern "C" {
int __wrap_snd_card_next(int* card) { ++card_scans; *card = -1; return 0; } // no rawmidi cards
int __wrap_snd_seq_open(snd_seq_t** seq, const char*, int, int) {
    seqs.push_back(new Seq {next_client++});
    *seq = reinterpret_cast<snd_seq_t*>(seqs.back());
    ++opens;
    return 0;
}
int __wrap_snd_seq_close(snd_seq_t* seq) {
    assert(!of(seq)->from && !of(seq)->to); // subscriptions torn down first
    seqs.erase(std::find(seqs.begin(), seqs.end(), of(seq)));
    delete of(seq);
    return 0;
}
int __wrap_snd_seq_client_id(snd_seq_t* seq) { return of(seq)->client; }
int __wrap_snd_seq_set_client_name(snd_seq_t* seq, const char* name) { of(seq)->name = name; return 0; }
size_t __wrap_snd_seq_client_info_sizeof() { return sizeof(ClientInfo); }
size_t __wrap_snd_seq_port_info_sizeof() { return sizeof(PortInfo); }
void __wrap_snd_seq_client_info_set_client(snd_seq_client_info_t* info, int client) { of(info)->client = client; }
int __wrap_snd_seq_client_info_get_client(const snd_seq_client_info_t* info) { return of(info)->client; }
const char* __wrap_snd_seq_client_info_get_name(snd_seq_client_info_t* info) { return of(info)->name; }
void __wrap_snd_seq_port_info_set_client(snd_seq_port_info_t* info, int client) { of(info)->client = client; }
void __wrap_snd_seq_port_info_set_port(snd_seq_port_info_t* info, int port) { of(info)->port = port; }
int __wrap_snd_seq_port_info_get_port(const snd_seq_port_info_t* info) { return of(info)->port; }
void __wrap_snd_seq_port_info_set_name(snd_seq_port_info_t* info, const char* name) { of(info)->name = name; }
const char* __wrap_snd_seq_port_info_get_name(const snd_seq_port_info_t* info) { return of(info)->name; }
void __wrap_snd_seq_port_info_set_capability(snd_seq_port_info_t* info, unsigned c) { of(info)->capability = c; }
unsigned __wrap_snd_seq_port_info_get_capability(const snd_seq_port_info_t* info) { return of(info)->capability; }
void __wrap_snd_seq_port_info_set_type(snd_seq_port_info_t* info, unsigned type) { of(info)->type = type; }
unsigned __wrap_snd_seq_port_info_get_type(const snd_seq_port_info_t* info) { return of(info)->type; }
int __wrap_snd_seq_query_next_client(snd_seq_t*, snd_seq_client_info_t* info) {
    Seq* next = nullptr;
    for (Seq* seq : seqs) if (seq->client > of(info)->client && (!next || seq->client < next->client)) next = seq;
    if (present && of(info)->client < 24) *of(info) = {24, "Fixture"};
    else if (next) *of(info) = {next->client, next->name.c_str()};
    else return -ENOENT;
    return 0;
}
int __wrap_snd_seq_query_next_port(snd_seq_t*, snd_seq_port_info_t* info) { // a port a client
    const bool fixture = of(info)->client == 24;
    if (of(info)->port >= 0) return -ENOENT;
    *of(info) = {of(info)->client, fixture ? 3 : 7, "midi", fixture ? caps : read_caps | write_caps, SND_SEQ_PORT_TYPE_MIDI_GENERIC};
    return 0;
}
int __wrap_snd_seq_create_port(snd_seq_t*, snd_seq_port_info_t* info) { of(info)->port = 7; return 0; }
int __wrap_snd_seq_connect_from(snd_seq_t* s, int p, int c, int q) { return subscribe(p, c, q, of(s)->from, 1); }
int __wrap_snd_seq_connect_to(snd_seq_t* s, int p, int c, int q) { return subscribe(p, c, q, of(s)->to, 1); }
int __wrap_snd_seq_disconnect_from(snd_seq_t* s, int p, int c, int q) { return subscribe(p, c, q, of(s)->from, -1); }
int __wrap_snd_seq_disconnect_to(snd_seq_t* s, int p, int c, int q) { return subscribe(p, c, q, of(s)->to, -1); }
int __wrap_snd_seq_get_port_subscription(snd_seq_t* s, snd_seq_port_subscribe_t* sub) {
    const bool in = snd_seq_port_subscribe_get_dest(sub)->client == of(s)->client;
    return (in ? of(s)->from : of(s)->to) > 0 ? 0 : -ENOENT;
}
int __wrap_snd_seq_event_input(snd_seq_t*, snd_seq_event_t** event) {
    if (inbox.empty()) return -EAGAIN;
    *event = new snd_seq_event_t(inbox.front().second);
    const int result = inbox.front().first;
    inbox.pop_front();
    return result;
}
int __wrap_snd_seq_event_input_pending(snd_seq_t*, int fetch) { assert(!fetch); return int(inbox.size()); }
int __wrap_snd_seq_free_event(snd_seq_event_t* event) { delete event; ++freed; return 0; }
int __wrap_snd_seq_event_output_direct(snd_seq_t*, snd_seq_event_t* event) {
    if (!output_result) outbox.push_back(*event);
    return output_result;
}
int __wrap_snd_seq_poll_descriptors(snd_seq_t*, pollfd*, unsigned, short) { return 0; }
}

int main() {
    {
        HardwareMidi midi;
        const auto ports = midi.open_ports().ports;
        assert(ports.size() == 1 && ports[0].address == "seq:24:3" && ports[0].input && ports[0].output && ports[0].host);
        const unsigned generation = midi.generation();

        // In: a note, a SysEx, and MIDI time code. alsa-lib returns 1 an event and -EAGAIN when empty (a probe);
        // read() stops below 0 only, so the fake's 0 here is read too.
        uint8_t sysex[] = {0xf0, 0x47, 0x7f, 0xf7};
        snd_seq_event_t event {};
        event.source = {24, 3};
        event.type = SND_SEQ_EVENT_NOTEON;
        event.data.note = {2, 64, 97, 0, 0};
        inbox.push_back({1, event});
        snd_seq_ev_set_sysex(&event, sizeof sysex, sysex);
        inbox.push_back({1, event});
        event = {};
        event.source = {24, 3};
        event.type = SND_SEQ_EVENT_QFRAME;
        event.data.control.value = 0x35;
        inbox.push_back({0, event});
        std::vector<std::vector<uint8_t>> heard;
        midi.read([&](const MidiPortInfo& port, const MidiPacket& packet) {
            assert(port.address == "seq:24:3");
            heard.emplace_back(packet.bytes.begin(), packet.bytes.begin() + packet.size);
        });
        assert(freed == 3 && heard == (std::vector<std::vector<uint8_t>> {{0x92, 64, 97}, {0xf0, 0x47, 0x7f, 0xf7}, {0xf1, 0x35}}));
        assert(midi.generation() == generation);

        // More than a batch: read on while events are pending.
        event = {};
        event.source = {24, 3};
        event.type = SND_SEQ_EVENT_NOTEON;
        event.data.note = {0, 60, 100, 0, 0};
        for (int i = 0; i < 100; ++i) inbox.push_back({1, event});
        heard.clear();
        midi.read([&](const MidiPortInfo&, const MidiPacket& packet) { heard.emplace_back(packet.bytes.begin(), packet.bytes.begin() + packet.size); });
        assert(heard.size() == 100 && inbox.empty());

        // Out: kept while the sequencer is full, then direct from the app's port; one cut short is dropped.
        output_result = -EAGAIN;
        MidiPacket note {};
        note.bytes = {0x90, 60, 100};
        note.size = 3;
        assert(midi.send("seq:24:3", note));
        midi.flush();
        output_result = 0;
        note.size = 2;
        assert(midi.send("seq:24:3", note));
        midi.flush();
        assert(outbox.size() == 1 && outbox[0].type == SND_SEQ_EVENT_NOTEON && outbox[0].data.note.note == 60);
        assert(outbox[0].source.port == 7 && outbox[0].dest.client == 24 && outbox[0].dest.port == 3);
        assert(outbox[0].queue == SND_SEQ_QUEUE_DIRECT && midi.open_ports().send_drops == 1);

        // Gone, then back: unsubscribed and subscribed again, on the one handle.
        assert(!midi.rescan() && connects == 2 && disconnects == 0);
        present = false;
        assert(midi.rescan() && disconnects == 2 && midi.open_ports().ports.empty());
        present = true;
        assert(!midi.rescan() && connects == 4 && midi.open_ports().ports.size() == 1 && opens == 1);
        // Its client gone and back under the same number between two scans, its subscriptions with it: subscribed
        // again, and what its input held let go.
        seqs[0]->from = seqs[0]->to = 0;
        assert(midi.rescan() && connects == 6 && disconnects == 2 && midi.open_ports().ports.size() == 1);
        assert(!midi.rescan() && connects == 6);

        // The inventory (--hardware) leaves out its own client and the app's.
        const auto inventory = HardwareMidi::enumerate();
        assert(inventory.size() == 1 && inventory[0].address == "seq:24:3" && opens == 2);
    }
    assert(disconnects == 4 && seqs.empty());

    // A one-way port: subscribed in its one direction, open across reads.
    for (const unsigned one_way : {read_caps, write_caps}) {
        caps = one_way;
        connects = disconnects = 0;
        {
            HardwareMidi midi;
            midi.read([](const MidiPortInfo&, const MidiPacket&) { assert(false); });
            const auto ports = midi.open_ports().ports;
            assert(connects == 1 && ports.size() == 1 && ports[0].input == (one_way == read_caps) && ports[0].output == !ports[0].input);
            caps = read_caps | write_caps; // the other way added since: subscribed that way too
            assert(!midi.rescan() && connects == 2 && midi.open_ports().ports[0].input && midi.open_ports().ports[0].output);
        }
        assert(disconnects == 2 && seqs.empty());
    }
    assert(!card_scans); // the sequencer there: rawmidi left alone
}
