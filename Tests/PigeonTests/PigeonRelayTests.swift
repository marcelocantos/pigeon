// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#if canImport(Network)

import XCTest
@testable import PigeonCore

final class PigeonRelayTests: XCTestCase {

    // MARK: - Length-prefix encoding

    func testEncodeLengthPrefixZero() {
        let data = encodeLengthPrefix(0)
        XCTAssertEqual(data, Data([0, 0, 0, 0]))
    }

    func testEncodeLengthPrefixSmall() {
        let data = encodeLengthPrefix(42)
        XCTAssertEqual(data, Data([0, 0, 0, 42]))
    }

    func testEncodeLengthPrefix256() {
        let data = encodeLengthPrefix(256)
        XCTAssertEqual(data, Data([0, 0, 1, 0]))
    }

    func testEncodeLengthPrefixLarge() {
        // 0x01020304 = 16909060
        let data = encodeLengthPrefix(0x01020304)
        XCTAssertEqual(data, Data([0x01, 0x02, 0x03, 0x04]))
    }

    func testEncodeLengthPrefixMax() {
        let data = encodeLengthPrefix(UInt32.max)
        XCTAssertEqual(data, Data([0xFF, 0xFF, 0xFF, 0xFF]))
    }

    // MARK: - Length-prefix decoding

    func testDecodeLengthPrefixZero() {
        let value = decodeLengthPrefix(Data([0, 0, 0, 0]))
        XCTAssertEqual(value, 0)
    }

    func testDecodeLengthPrefixSmall() {
        let value = decodeLengthPrefix(Data([0, 0, 0, 42]))
        XCTAssertEqual(value, 42)
    }

    func testDecodeLengthPrefix256() {
        let value = decodeLengthPrefix(Data([0, 0, 1, 0]))
        XCTAssertEqual(value, 256)
    }

    func testDecodeLengthPrefixLarge() {
        let value = decodeLengthPrefix(Data([0x01, 0x02, 0x03, 0x04]))
        XCTAssertEqual(value, 0x01020304)
    }

    // MARK: - Round-trip

    func testLengthPrefixRoundTrip() {
        for value: UInt32 in [0, 1, 127, 128, 255, 256, 65535, 65536, 1_000_000, UInt32.max] {
            let encoded = encodeLengthPrefix(value)
            let decoded = decodeLengthPrefix(encoded)
            XCTAssertEqual(decoded, value, "Round-trip failed for \(value)")
        }
    }

    // MARK: - Listen ack (P2)

    /// The listen ack echoes the ID that was asked for; another ID, a prefix, a
    /// longer one and an empty one are refused, as Go and C refuse them.
    func testListenAckMustEqualTheRequestedID() throws {
        let id = "0123456789abcdef0123456789abcdef"
        XCTAssertNoThrow(try checkListenAck(Data(id.utf8), instanceID: id))
        let refused = [
            "ffffffffffffffffffffffffffffffff",
            String(id.dropLast()),
            id + "0",
            // Longer by a multiple of 256: the lengths agree in their low eight bits.
            id + String(repeating: "0", count: 256),
            id + String(repeating: "x", count: 512),
            "",
        ]
        for ack in refused {
            XCTAssertThrowsError(try checkListenAck(Data(ack.utf8), instanceID: id), "ack \(ack)") { error in
                guard case PigeonRelayError.handshakeFailed = error else {
                    return XCTFail("wrong error \(error)")
                }
            }
        }
        // A request with no ID names nothing an ack could echo.
        XCTAssertThrowsError(try checkListenAck(Data(), instanceID: ""))
    }

    // MARK: - Relay greeting construction (T45)
    //
    // Greetings now go through the protogen-generated PigeonWire
    // encoders; PigeonConn.register / .listen call these
    // directly. Vectors match wire_vectors_test.go.

    private func greeting(_ data: Data) -> String {
        String(decoding: data, as: UTF8.self)
    }

    func testGreetingRegisterBare() {
        XCTAssertEqual(
            greeting(PigeonWire.encodeRelayGreetingRegister(token: "", instanceId: "")),
            "register")
    }

    func testGreetingRegisterWithToken() {
        XCTAssertEqual(
            greeting(PigeonWire.encodeRelayGreetingRegister(token: "secret123", instanceId: "")),
            "register:secret123:")
    }

    func testGreetingListenIDOnly() {
        XCTAssertEqual(
            greeting(PigeonWire.encodeRelayGreetingListen(token: "", instanceId: "id-7")),
            "listen::id-7")
    }

    func testGreetingListenTokenAndID() {
        XCTAssertEqual(
            greeting(PigeonWire.encodeRelayGreetingListen(token: "tok", instanceId: "id-2")),
            "listen:tok:id-2")
    }

    func testGreetingConnect() {
        XCTAssertEqual(
            greeting(PigeonWire.encodeRelayGreetingConnect(instanceId: "abc123")),
            "connect:abc123")
    }

    func testGreetingConnectEmptyID() {
        XCTAssertEqual(
            greeting(PigeonWire.encodeRelayGreetingConnect(instanceId: "")),
            "connect:")
    }
}

#endif
