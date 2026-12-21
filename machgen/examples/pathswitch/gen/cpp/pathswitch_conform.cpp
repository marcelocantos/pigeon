// Generated from pathswitch.yaml by machgen. Do not edit.
//
// usage: conform <StepRecords.tla> <seed> <steps per machine>
// Checks the codec against the wire examples, then writes random steps of
// every machine as the TLA+ module StepRecords.
#include "pathswitch.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <initializer_list>
#include <set>

using namespace pathswitch;
using namespace pathswitch::machine;

namespace {

// The same generator, and the same draws in the same order, as the Go
// program: the two must write the same file.
struct Rng {
    std::uint64_t x;
    std::uint64_t next() {
        x = x * 6364136223846793005ULL + 1442695040888963407ULL;
        return x >> 33;
    }
    std::uint64_t pick(std::uint64_t n) { return next() % n; }
};

[[maybe_unused]] std::int64_t draw(Rng& rng, std::initializer_list<std::int64_t> d) {
    return d.begin()[rng.pick(d.size())];
}

struct BackendRandFx {
};

void backend_records(Rng& rng, int steps, std::set<std::string>& out) {
    for (int i = 0; i < steps; ++i) {
        auto state = static_cast<BackendState>(rng.pick(5));
        BackendVars v;
        v.ping_failures = static_cast<std::int32_t>(draw(rng, {0LL, 1LL, 2LL, 3LL, 4LL, 5LL, 6LL}));
        v.backoff_level = static_cast<std::int32_t>(draw(rng, {0LL, 1LL, 2LL, 3LL, 4LL, 5LL, 6LL}));
        v.b_active_path = static_cast<Sym>(draw(rng, {0LL, 1LL, 2LL, 3LL, 4LL, 5LL, 6LL}));
        v.b_dispatcher_path = static_cast<Sym>(draw(rng, {0LL, 1LL, 2LL, 3LL, 4LL, 5LL, 6LL}));
        v.monitor_target = static_cast<Sym>(draw(rng, {0LL, 1LL, 2LL, 3LL, 4LL, 5LL, 6LL}));
        v.b_lan_signal = static_cast<Sym>(draw(rng, {0LL, 1LL, 2LL, 3LL, 4LL, 5LL, 6LL}));
        if (!i) { state = backend_initial_state; v = {}; }
        auto event = static_cast<BackendEvent>(rng.pick(9));
        BackendInput msg;
        msg.challenge_valid = draw(rng, {0LL, 1LL}) != 0;
        msg.challenge_invalid = draw(rng, {0LL, 1LL}) != 0;
        msg.lan_server_available = draw(rng, {0LL, 1LL}) != 0;
        BackendRandFx fx;
        BackendTraced<BackendRandFx> traced{fx};
        auto step = backend_step(state, v, event, msg, traced);
        out.insert(backend_trace_record(state, v, event, msg, traced, step));
    }
}

struct ClientRandFx {
};

void client_records(Rng& rng, int steps, std::set<std::string>& out) {
    for (int i = 0; i < steps; ++i) {
        auto state = static_cast<ClientState>(rng.pick(5));
        ClientVars v;
        v.c_active_path = static_cast<Sym>(draw(rng, {0LL, 1LL, 2LL, 3LL, 4LL, 5LL, 6LL}));
        v.c_dispatcher_path = static_cast<Sym>(draw(rng, {0LL, 1LL, 2LL, 3LL, 4LL, 5LL, 6LL}));
        v.c_lan_signal = static_cast<Sym>(draw(rng, {0LL, 1LL, 2LL, 3LL, 4LL, 5LL, 6LL}));
        if (!i) { state = client_initial_state; v = {}; }
        auto event = static_cast<ClientEvent>(rng.pick(9));
        ClientInput msg;
        msg.lan_enabled = draw(rng, {0LL, 1LL}) != 0;
        msg.lan_disabled = draw(rng, {0LL, 1LL}) != 0;
        ClientRandFx fx;
        ClientTraced<ClientRandFx> traced{fx};
        auto step = client_step(state, v, event, msg, traced);
        out.insert(client_trace_record(state, v, event, msg, traced, step));
    }
}

struct RelayRandFx {
};

void relay_records(Rng& rng, int steps, std::set<std::string>& out) {
    for (int i = 0; i < steps; ++i) {
        auto state = static_cast<RelayState>(rng.pick(3));
        RelayVars v;
        v.relay_bridge = static_cast<Sym>(draw(rng, {0LL, 1LL, 2LL, 3LL, 4LL, 5LL, 6LL}));
        if (!i) { state = relay_initial_state; v = {}; }
        auto event = static_cast<RelayEvent>(rng.pick(5));
        RelayInput msg;
        RelayRandFx fx;
        RelayTraced<RelayRandFx> traced{fx};
        auto step = relay_step(state, v, event, msg, traced);
        out.insert(relay_trace_record(state, v, event, msg, traced, step));
    }
}

int wire_examples() {
    int bad = 0;
    return bad;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 4) {
        std::fprintf(stderr, "usage: conform <StepRecords.tla> <seed> <steps>\n");
        return 2;
    }
    if (int bad = wire_examples()) {
        std::fprintf(stderr, "wire: %d failures\n", bad);
        return 1;
    }
    Rng rng{std::strtoull(argv[2], nullptr, 10)};
    int steps = std::atoi(argv[3]);
    std::ofstream out(argv[1]);
    out << "---- MODULE StepRecords ----\nEXTENDS Integers\n";
    {
        std::set<std::string> records;
        backend_records(rng, steps, records);
        out << "BackendRecords == <<\n";
        bool first = true;
        for (const auto& r : records) {
            out << (first ? "  " : ", ") << r << "\n";
            first = false;
        }
        out << ">>\n";
    }
    {
        std::set<std::string> records;
        client_records(rng, steps, records);
        out << "ClientRecords == <<\n";
        bool first = true;
        for (const auto& r : records) {
            out << (first ? "  " : ", ") << r << "\n";
            first = false;
        }
        out << ">>\n";
    }
    {
        std::set<std::string> records;
        relay_records(rng, steps, records);
        out << "RelayRecords == <<\n";
        bool first = true;
        for (const auto& r : records) {
            out << (first ? "  " : ", ") << r << "\n";
            first = false;
        }
        out << ">>\n";
    }
    out << "====\n";
    return out.good() ? 0 : 1;
}
