// Generated from pairingceremony.yaml by machgen. Do not edit.
//
// usage: conform <StepRecords.tla> <seed> <steps per machine>
// Checks the codec against the wire examples, then writes random steps of
// every machine as the TLA+ module StepRecords.
#include "pairingceremony.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <initializer_list>
#include <set>

using namespace pairingceremony;
using namespace pairingceremony::machine;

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

struct ResponderRandFx {
};

void responder_records(Rng& rng, int steps, std::set<std::string>& out) {
    for (int i = 0; i < steps; ++i) {
        auto state = static_cast<ResponderState>(rng.pick(9));
        ResponderVars v;
        v.responder_token_psk = static_cast<Sym>(draw(rng, {0LL, 1LL, 2LL, 3LL, 4LL, 5LL, 6LL, 7LL}));
        v.responder_psk_consumed = static_cast<Sym>(draw(rng, {0LL, 1LL, 2LL, 3LL, 4LL, 5LL, 6LL, 7LL}));
        v.responder_secret = static_cast<Sym>(draw(rng, {0LL, 1LL, 2LL, 3LL, 4LL, 5LL, 6LL, 7LL}));
        v.responder_verdict = static_cast<Sym>(draw(rng, {0LL, 1LL, 2LL, 3LL, 4LL, 5LL, 6LL, 7LL}));
        v.responder_peer_verdict = static_cast<Sym>(draw(rng, {0LL, 1LL, 2LL, 3LL, 4LL, 5LL, 6LL, 7LL}));
        if (!i) { state = responder_initial_state; v = {}; }
        auto event = static_cast<ResponderEvent>(rng.pick(9));
        ResponderInput msg;
        ResponderRandFx fx;
        ResponderTraced<ResponderRandFx> traced{fx};
        auto step = responder_step(state, v, event, msg, traced);
        out.insert(responder_trace_record(state, v, event, msg, traced, step));
    }
}

struct InitiatorRandFx {
};

void initiator_records(Rng& rng, int steps, std::set<std::string>& out) {
    for (int i = 0; i < steps; ++i) {
        auto state = static_cast<InitiatorState>(rng.pick(8));
        InitiatorVars v;
        v.initiator_token_static = static_cast<Sym>(draw(rng, {0LL, 1LL, 2LL, 3LL, 4LL, 5LL, 6LL, 7LL}));
        v.initiator_token_psk = static_cast<Sym>(draw(rng, {0LL, 1LL, 2LL, 3LL, 4LL, 5LL, 6LL, 7LL}));
        v.initiator_verdict = static_cast<Sym>(draw(rng, {0LL, 1LL, 2LL, 3LL, 4LL, 5LL, 6LL, 7LL}));
        v.initiator_peer_verdict = static_cast<Sym>(draw(rng, {0LL, 1LL, 2LL, 3LL, 4LL, 5LL, 6LL, 7LL}));
        if (!i) { state = initiator_initial_state; v = {}; }
        auto event = static_cast<InitiatorEvent>(rng.pick(8));
        InitiatorInput msg;
        InitiatorRandFx fx;
        InitiatorTraced<InitiatorRandFx> traced{fx};
        auto step = initiator_step(state, v, event, msg, traced);
        out.insert(initiator_trace_record(state, v, event, msg, traced, step));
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
        responder_records(rng, steps, records);
        out << "ResponderRecords == <<\n";
        bool first = true;
        for (const auto& r : records) {
            out << (first ? "  " : ", ") << r << "\n";
            first = false;
        }
        out << ">>\n";
    }
    {
        std::set<std::string> records;
        initiator_records(rng, steps, records);
        out << "InitiatorRecords == <<\n";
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
