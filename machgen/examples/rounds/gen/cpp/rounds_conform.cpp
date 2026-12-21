// Generated from rounds.yaml by machgen. Do not edit.
//
// usage: conform <StepRecords.tla> <seed> <steps per machine>
// Checks the codec against the wire examples, then writes random steps of
// every machine as the TLA+ module StepRecords.
#include "rounds.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <initializer_list>
#include <set>

using namespace rounds;
using namespace rounds::machine;

namespace {

[[noreturn]] void wire_failure(const char* reason) {
    std::fprintf(stderr, "wire: %s\n", reason);
    std::exit(1);
}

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

struct AskerRandFx {
    RoundId fresh_round_v{};
    RoundId fresh_round() { return fresh_round_v; }
};

void asker_records(Rng& rng, int steps, std::set<std::string>& out) {
    for (int i = 0; i < steps; ++i) {
        auto state = static_cast<AskerState>(rng.pick(5));
        AskerVars v;
        v.have = static_cast<std::uint32_t>(draw(rng, {0LL, 1LL, 2LL}));
        v.rows = static_cast<std::uint32_t>(draw(rng, {0LL, 1LL, 2LL}));
        v.round = static_cast<RoundId>(draw(rng, {0LL, 1LL, 2LL}));
        v.round_open = draw(rng, {0LL, 1LL}) != 0;
        v.wire_version = static_cast<std::uint8_t>(draw(rng, {9LL, 10LL}));
        v.retry_armed = draw(rng, {0LL, 1LL}) != 0;
        if (!i) { state = asker_initial_state; v = {}; }
        auto event = static_cast<AskerEvent>(rng.pick(6));
        AskerInput msg;
        msg.version = static_cast<std::uint32_t>(draw(rng, {0LL, 1LL, 2LL}));
        msg.proto = static_cast<std::uint8_t>(draw(rng, {9LL, 10LL}));
        msg.has_round = draw(rng, {0LL, 1LL}) != 0;
        msg.round = static_cast<RoundId>(draw(rng, {0LL, 1LL, 2LL}));
        msg.has_version = draw(rng, {0LL, 1LL}) != 0;
        msg.has_refused = draw(rng, {0LL, 1LL}) != 0;
        msg.refused = static_cast<std::uint8_t>(draw(rng, {9LL, 10LL}));
        AskerRandFx fx;
        fx.fresh_round_v = static_cast<RoundId>(draw(rng, {1LL, 2LL}));
        AskerTraced<AskerRandFx> traced{fx};
        auto step = asker_step(state, v, event, msg, traced);

        for (auto& sent : step.sends) {
            std::vector<std::uint8_t> bytes;
            if (!encode(sent, bytes)) wire_failure("cannot encode send");
            auto d = decode(bytes.data(), bytes.size());
            if (!d || *d != sent) wire_failure("wire mismatch");
            switch (d->type) {
            case MsgType::round_request: {
                AnswererEvent ev;
                AnswererInput in;
                if (!answerer_from_message(*d, ev, in) || ev != AnswererEvent::recv_round_request) wire_failure("wrong event");
                if (in.proto != sent.proto) wire_failure("wrong field");
                if (in.has_round != true) wire_failure("wrong presence: round");
                if (in.round != sent.round) wire_failure("wrong field");
                if (in.has_version != (sent.proto >= 10)) wire_failure("wrong presence: version");
                if (in.version != sent.version) wire_failure("wrong field");
                break;
            }
            case MsgType::round_answer: {
                AskerEvent ev;
                AskerInput in;
                if (!asker_from_message(*d, ev, in) || ev != AskerEvent::recv_round_answer) wire_failure("wrong event");
                if (in.proto != sent.proto) wire_failure("wrong field");
                if (in.has_round != true) wire_failure("wrong presence: round");
                if (in.round != sent.round) wire_failure("wrong field");
                if (in.has_version != (sent.proto >= 10)) wire_failure("wrong presence: version");
                if (in.version != sent.version) wire_failure("wrong field");
                if (in.has_refused != false) wire_failure("wrong presence: refused");
                if (in.refused != sent.refused) wire_failure("wrong field");
                break;
            }
            case MsgType::version_refusal: {
                AskerEvent ev;
                AskerInput in;
                if (!asker_from_message(*d, ev, in) || ev != AskerEvent::recv_version_refusal) wire_failure("wrong event");
                if (in.proto != sent.proto) wire_failure("wrong field");
                if (in.has_round != true) wire_failure("wrong presence: round");
                if (in.round != sent.round) wire_failure("wrong field");
                if (in.has_version != true) wire_failure("wrong presence: version");
                if (in.version != sent.version) wire_failure("wrong field");
                if (in.has_refused != false) wire_failure("wrong presence: refused");
                if (in.refused != sent.refused) wire_failure("wrong field");
                break;
            }
            case MsgType::unsupported: {
                AskerEvent ev;
                AskerInput in;
                if (!asker_from_message(*d, ev, in) || ev != AskerEvent::recv_unsupported) wire_failure("wrong event");
                if (in.proto != sent.proto) wire_failure("wrong field");
                if (in.has_round != false) wire_failure("wrong presence: round");
                if (in.round != sent.round) wire_failure("wrong field");
                if (in.has_version != false) wire_failure("wrong presence: version");
                if (in.version != sent.version) wire_failure("wrong field");
                if (in.has_refused != true) wire_failure("wrong presence: refused");
                if (in.refused != sent.refused) wire_failure("wrong field");
                break;
            }
            default: wire_failure("wrong type");
            }
        }
        out.insert(asker_trace_record(state, v, event, msg, traced, step));
    }
}

struct AnswererRandFx {
};

void answerer_records(Rng& rng, int steps, std::set<std::string>& out) {
    for (int i = 0; i < steps; ++i) {
        auto state = static_cast<AnswererState>(rng.pick(1));
        AnswererVars v;
        v.version = static_cast<std::uint32_t>(draw(rng, {0LL, 1LL, 2LL}));
        v.max_proto = static_cast<std::uint8_t>(draw(rng, {9LL, 10LL}));
        if (!i) { state = answerer_initial_state; v = {}; }
        auto event = static_cast<AnswererEvent>(rng.pick(2));
        AnswererInput msg;
        msg.proto = static_cast<std::uint8_t>(draw(rng, {9LL, 10LL}));
        msg.has_round = draw(rng, {0LL, 1LL}) != 0;
        msg.round = static_cast<RoundId>(draw(rng, {0LL, 1LL, 2LL}));
        msg.has_version = draw(rng, {0LL, 1LL}) != 0;
        msg.version = static_cast<std::uint32_t>(draw(rng, {0LL, 1LL, 2LL}));
        AnswererRandFx fx;
        AnswererTraced<AnswererRandFx> traced{fx};
        auto step = answerer_step(state, v, event, msg, traced);

        for (auto& sent : step.sends) {
            std::vector<std::uint8_t> bytes;
            if (!encode(sent, bytes)) wire_failure("cannot encode send");
            auto d = decode(bytes.data(), bytes.size());
            if (!d || *d != sent) wire_failure("wire mismatch");
            switch (d->type) {
            case MsgType::round_request: {
                AnswererEvent ev;
                AnswererInput in;
                if (!answerer_from_message(*d, ev, in) || ev != AnswererEvent::recv_round_request) wire_failure("wrong event");
                if (in.proto != sent.proto) wire_failure("wrong field");
                if (in.has_round != true) wire_failure("wrong presence: round");
                if (in.round != sent.round) wire_failure("wrong field");
                if (in.has_version != (sent.proto >= 10)) wire_failure("wrong presence: version");
                if (in.version != sent.version) wire_failure("wrong field");
                break;
            }
            case MsgType::round_answer: {
                AskerEvent ev;
                AskerInput in;
                if (!asker_from_message(*d, ev, in) || ev != AskerEvent::recv_round_answer) wire_failure("wrong event");
                if (in.proto != sent.proto) wire_failure("wrong field");
                if (in.has_round != true) wire_failure("wrong presence: round");
                if (in.round != sent.round) wire_failure("wrong field");
                if (in.has_version != (sent.proto >= 10)) wire_failure("wrong presence: version");
                if (in.version != sent.version) wire_failure("wrong field");
                if (in.has_refused != false) wire_failure("wrong presence: refused");
                if (in.refused != sent.refused) wire_failure("wrong field");
                break;
            }
            case MsgType::version_refusal: {
                AskerEvent ev;
                AskerInput in;
                if (!asker_from_message(*d, ev, in) || ev != AskerEvent::recv_version_refusal) wire_failure("wrong event");
                if (in.proto != sent.proto) wire_failure("wrong field");
                if (in.has_round != true) wire_failure("wrong presence: round");
                if (in.round != sent.round) wire_failure("wrong field");
                if (in.has_version != true) wire_failure("wrong presence: version");
                if (in.version != sent.version) wire_failure("wrong field");
                if (in.has_refused != false) wire_failure("wrong presence: refused");
                if (in.refused != sent.refused) wire_failure("wrong field");
                break;
            }
            case MsgType::unsupported: {
                AskerEvent ev;
                AskerInput in;
                if (!asker_from_message(*d, ev, in) || ev != AskerEvent::recv_unsupported) wire_failure("wrong event");
                if (in.proto != sent.proto) wire_failure("wrong field");
                if (in.has_round != false) wire_failure("wrong presence: round");
                if (in.round != sent.round) wire_failure("wrong field");
                if (in.has_version != false) wire_failure("wrong presence: version");
                if (in.version != sent.version) wire_failure("wrong field");
                if (in.has_refused != true) wire_failure("wrong presence: refused");
                if (in.refused != sent.refused) wire_failure("wrong field");
                break;
            }
            default: wire_failure("wrong type");
            }
        }
        out.insert(answerer_trace_record(state, v, event, msg, traced, step));
    }
}

int wire_examples() {
    int bad = 0;
    struct Example { const char* name; Msg msg; std::vector<std::uint8_t> bytes; };
    const Example examples[] = {
        {"round_request at version 9", Msg{MsgType::round_request, static_cast<std::uint8_t>(9LL), static_cast<RoundId>(72623859790382856LL), static_cast<std::uint32_t>(0LL), static_cast<std::uint8_t>(0LL)}, {0x01, 0x09, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01}},
        {"round_request at version 10", Msg{MsgType::round_request, static_cast<std::uint8_t>(10LL), static_cast<RoundId>(72623859790382856LL), static_cast<std::uint32_t>(16909061LL), static_cast<std::uint8_t>(0LL)}, {0x01, 0x0a, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x05, 0x03, 0x02, 0x01}},
        {"round_answer at version 9", Msg{MsgType::round_answer, static_cast<std::uint8_t>(9LL), static_cast<RoundId>(72623859790382856LL), static_cast<std::uint32_t>(0LL), static_cast<std::uint8_t>(0LL)}, {0x02, 0x09, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01}},
        {"round_answer at version 10", Msg{MsgType::round_answer, static_cast<std::uint8_t>(10LL), static_cast<RoundId>(72623859790382856LL), static_cast<std::uint32_t>(16909061LL), static_cast<std::uint8_t>(0LL)}, {0x02, 0x0a, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x05, 0x03, 0x02, 0x01}},
        {"version_refusal at version 10", Msg{MsgType::version_refusal, static_cast<std::uint8_t>(10LL), static_cast<RoundId>(72623859790382856LL), static_cast<std::uint32_t>(16909061LL), static_cast<std::uint8_t>(0LL)}, {0x03, 0x0a, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x05, 0x03, 0x02, 0x01}},
        {"unsupported at version 9", Msg{MsgType::unsupported, static_cast<std::uint8_t>(9LL), static_cast<RoundId>(0LL), static_cast<std::uint32_t>(0LL), static_cast<std::uint8_t>(160LL)}, {0x04, 0x09, 0xa0}},
        {"unsupported at version 10", Msg{MsgType::unsupported, static_cast<std::uint8_t>(10LL), static_cast<RoundId>(0LL), static_cast<std::uint32_t>(0LL), static_cast<std::uint8_t>(160LL)}, {0x04, 0x0a, 0xa0}},
    };
    for (const auto& e : examples) {
        std::vector<std::uint8_t> out;
        if (!encode(e.msg, out) || out != e.bytes) { std::fprintf(stderr, "wire: %s does not encode to its example\n", e.name); ++bad; }
        auto back = decode(e.bytes.data(), e.bytes.size());
        if (!back || !(*back == e.msg)) { std::fprintf(stderr, "wire: %s's example does not decode to it\n", e.name); ++bad; }
        if (decode(e.bytes.data(), e.bytes.size() - 1)) { std::fprintf(stderr, "wire: %s decodes with its last byte missing\n", e.name); ++bad; }
        auto longer = e.bytes;
        longer.push_back(0);
        if (decode(longer.data(), longer.size())) { std::fprintf(stderr, "wire: %s decodes with a byte after it\n", e.name); ++bad; }
    }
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
        asker_records(rng, steps, records);
        out << "AskerRecords == <<\n";
        bool first = true;
        for (const auto& r : records) {
            out << (first ? "  " : ", ") << r << "\n";
            first = false;
        }
        out << ">>\n";
    }
    {
        std::set<std::string> records;
        answerer_records(rng, steps, records);
        out << "AnswererRecords == <<\n";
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
