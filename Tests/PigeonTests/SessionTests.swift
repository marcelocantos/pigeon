// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Tests for the SwiftPM C-target wrapper from T29 — Pigeon's
// Session/Stream/Datagram API on top of CPigeon. We exercise both
// halves through the in-process loopback transport so no real
// network is required; this is the Swift counterpart of
// c/test/test_pigeon.c::test_session_stream_roundtrip and
// ::test_session_datagram_roundtrip.

import XCTest
@testable import Pigeon
import CPigeon

final class SessionTests: XCTestCase {

    // MARK: - Wire vectors (cross-language)
    //
    // Under the T45 remote-Listen L1 wire model every stream header is a
    // symmetric [uvarint name-len][name] — there is no longer a backend
    // variant with a 4-byte clientTag prefix (each Session rides its own
    // end-to-end connection, so the relay never tags streams). These
    // vectors match wire_vectors_test.go and the C / Kotlin / TS suites.

    func testEmptyStreamHeader() throws {
        // Empty-name primary stream encodes to a single 0 byte.
        let bytes = PigeonWire.encodeStreamHeader(name: "")
        XCTAssertEqual([UInt8](bytes), [0x00])
        let decoded = try PigeonWire.decodeStreamHeader(bytes)
        XCTAssertEqual(decoded.name, "")
        XCTAssertEqual(decoded.consumed, 1)
    }

    func testChatStreamHeader() throws {
        // "chat" -> [0x04, 'c','h','a','t']
        let bytes = PigeonWire.encodeStreamHeader(name: "chat")
        XCTAssertEqual([UInt8](bytes),
                       [0x04, 0x63, 0x68, 0x61, 0x74])
        let decoded = try PigeonWire.decodeStreamHeader(bytes)
        XCTAssertEqual(decoded.name, "chat")
        XCTAssertEqual(decoded.consumed, 5)
    }

    func testControlStreamHeader() throws {
        // "control" -> [0x07, 'c','o','n','t','r','o','l']
        let bytes = PigeonWire.encodeStreamHeader(name: "control")
        XCTAssertEqual([UInt8](bytes),
                       [0x07, 0x63, 0x6f, 0x6e, 0x74, 0x72, 0x6f, 0x6c])
        let decoded = try PigeonWire.decodeStreamHeader(bytes)
        XCTAssertEqual(decoded.name, "control")
        XCTAssertEqual(decoded.consumed, 8)
    }

    // MARK: - Relay greeting vectors

    func testGreetingRegister() throws {
        // Bare register (no token, no id) -> "register".
        XCTAssertEqual(
            String(decoding: PigeonWire.encodeRelayGreetingRegister(token: "", instanceId: ""), as: UTF8.self),
            "register")
        // With token -> "register:tok:".
        XCTAssertEqual(
            String(decoding: PigeonWire.encodeRelayGreetingRegister(token: "tok", instanceId: ""), as: UTF8.self),
            "register:tok:")
        let dec = try PigeonWire.decodeRelayGreeting(Data("register:tok:id7".utf8))
        XCTAssertEqual(dec.variant, .register)
        XCTAssertEqual(dec.token, "tok")
        XCTAssertEqual(dec.instanceId, "id7")
    }

    func testGreetingListen() throws {
        XCTAssertEqual(
            String(decoding: PigeonWire.encodeRelayGreetingListen(token: "", instanceId: "id7"), as: UTF8.self),
            "listen::id7")
        let dec = try PigeonWire.decodeRelayGreeting(Data("listen::id7".utf8))
        XCTAssertEqual(dec.variant, .listen)
        XCTAssertEqual(dec.token, "")
        XCTAssertEqual(dec.instanceId, "id7")
    }

    func testGreetingConnect() throws {
        XCTAssertEqual(
            String(decoding: PigeonWire.encodeRelayGreetingConnect(instanceId: "id7"), as: UTF8.self),
            "connect:id7")
        let dec = try PigeonWire.decodeRelayGreeting(Data("connect:id7".utf8))
        XCTAssertEqual(dec.variant, .connect)
        XCTAssertEqual(dec.instanceId, "id7")
    }

    // MARK: - Uvarint round-trips

    func testUvarintRoundTrip() throws {
        for v: UInt64 in [0, 1, 127, 128, 255, 256, 16383, 16384, 1 << 32, UInt64.max] {
            let bytes = PigeonWire.encodeUvarint(v)
            let (decoded, consumed) = try PigeonWire.decodeUvarint(bytes)
            XCTAssertEqual(decoded, v, "round-trip mismatch for \(v)")
            XCTAssertEqual(consumed, bytes.count)
        }
    }

    func testUvarintTruncated() {
        XCTAssertThrowsError(try PigeonWire.decodeUvarint(Data())) { err in
            XCTAssertEqual(err as? PigeonWireError, .truncated)
        }
    }

    // MARK: - Session pairs
    //
    // Every session comes from a real in-memory Noise handshake
    // (PigeonSession.handshakePair over two paired loopbacks): no test
    // supplies key material.

    private func loopbackSessions(
        _ chans: [DatagramChannelDef] = []
    ) throws -> (PigeonSession, PigeonSession) {
        let ta = LoopbackTransport()
        let tb = LoopbackTransport()
        LoopbackTransport.pair(ta, tb)
        let pair = try PigeonSession.handshakePair(
            initiator: ta, responder: tb, datagramChannels: chans)
        return (pair.initiator, pair.responder)
    }

    // MARK: - Session: stream round-trip via loopback

    func testStreamRoundTripViaLoopback() async throws {
        let (sa, sb) = try loopbackSessions()

        // A opens "chat"; B accepts it by name. The name travels only
        // inside the stream's first sealed record.
        let aChat = try await sa.openStream(name: "chat")
        let bChat = try await sb.acceptStream(name: "chat")
        XCTAssertEqual(bChat.name, "chat")

        // A → B
        try await aChat.send(Data("hello".utf8))
        let m1 = try await bChat.recv()
        XCTAssertEqual(String(decoding: m1, as: UTF8.self), "hello")

        // B → A
        try await bChat.send(Data("world".utf8))
        let m2 = try await aChat.recv()
        XCTAssertEqual(String(decoding: m2, as: UTF8.self), "world")

        // A's close record is a clean end for B.
        try aChat.close()
        do {
            _ = try await bChat.recv()
            XCTFail("recv after the peer's close should end the stream")
        } catch PigeonSessionError.endOfStream {
        }
    }

    // MARK: - Session: datagram round-trip via loopback

    func testDatagramRoundTripViaLoopback() async throws {
        // Pre-declared datagram channels (must be identical on both
        // peers).
        let chans = [
            DatagramChannelDef(name: "ping", channelID: 1),
            DatagramChannelDef(name: "metric", channelID: 2),
        ]
        let (sa, sb) = try loopbackSessions(chans)

        let aPing = try sa.datagram(named: "ping")
        let bPing = try sb.datagram(named: "ping")

        try await aPing.send(Data("p1".utf8))
        let got = try await bPing.recv()
        XCTAssertEqual(got?.total, 1)
        XCTAssertEqual(got?.index, 0)
        XCTAssertEqual(got.map { String(decoding: $0.payload, as: UTF8.self) }, "p1")
    }

    func testUnknownDatagramChannelThrows() throws {
        let (s, _) = try loopbackSessions([DatagramChannelDef(name: "ping", channelID: 1)])
        XCTAssertThrowsError(try s.datagram(named: "absent"))
    }

    // MARK: - Async sequence of stream messages

    func testStreamAsyncSequence() async throws {
        let (sa, sb) = try loopbackSessions()

        let aChat = try await sa.openStream(name: "chat")
        let bChat = try await sb.acceptStream(name: "chat")

        // Push three messages, then close: the sequence ends cleanly.
        try await aChat.send(Data("one".utf8))
        try await aChat.send(Data("two".utf8))
        try await aChat.send(Data("three".utf8))
        try aChat.close()

        var seen: [String] = []
        for try await m in bChat.messages {
            seen.append(String(decoding: m, as: UTF8.self))
        }
        XCTAssertEqual(seen, ["one", "two", "three"])
    }
}
