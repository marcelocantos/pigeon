// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Code generated from protocol/wireformats.yaml. DO NOT EDIT.

import Foundation

public enum PigeonWireError: Error {
    case truncated
    case malformed
    case bufferTooSmall
}

public enum PigeonWire {

    public static func encodeUvarint(_ v: UInt64) -> Data {
        var out = Data()
        var x = v
        while x >= 0x80 {
            out.append(UInt8((x & 0x7f) | 0x80))
            x >>= 7
        }
        out.append(UInt8(x))
        return out
    }

    public static func decodeUvarint(_ data: Data) throws -> (value: UInt64, consumed: Int) {
        var v: UInt64 = 0
        var shift: UInt64 = 0
        for (i, b) in data.enumerated() {
            if i >= 10 { throw PigeonWireError.malformed }
            if b & 0x80 == 0 { v |= UInt64(b) << shift; return (v, i + 1) }
            v |= UInt64(b & 0x7f) << shift
            shift += 7
        }
        throw PigeonWireError.truncated
    }

    public enum RelayGreetingVariant {
        case connect
        case register
        case listen
    }

    public struct RelayGreetingDecoded {
        public let variant: RelayGreetingVariant
        public let instanceId: String
        public let token: String
    }

    public static func encodeRelayGreetingConnect(instanceId: String) -> Data {
        var s = "connect:"
        s += instanceId
        return Data(s.utf8)
    }

    public static func encodeRelayGreetingRegister(token: String, instanceId: String) -> Data {
        var s = "register"
        let parts: [String] = [token, instanceId]
        var anyNonEmpty = false
        for p in parts { if !p.isEmpty { anyNonEmpty = true } }
        if anyNonEmpty {
            for p in parts { s += ":"; s += p }
        }
        return Data(s.utf8)
    }

    public static func encodeRelayGreetingListen(token: String, instanceId: String) -> Data {
        var s = "listen"
        let parts: [String] = [token, instanceId]
        var anyNonEmpty = false
        for p in parts { if !p.isEmpty { anyNonEmpty = true } }
        if anyNonEmpty {
            for p in parts { s += ":"; s += p }
        }
        return Data(s.utf8)
    }

    public static func decodeRelayGreeting(_ data: Data) throws -> RelayGreetingDecoded {
        let s = String(data: data, encoding: .utf8) ?? ""
        if s.hasPrefix("connect:") {
            let rest = String(s.dropFirst(8))
            return RelayGreetingDecoded(
                variant: .connect,
                instanceId: rest,
                token: ""
            )
        }
        if s.hasPrefix("register") {
            let rest = String(s.dropFirst(8))
            var _suffix: [String] = []
            if !rest.isEmpty {
                if !rest.hasPrefix(":") { throw PigeonWireError.malformed }
                let body = String(rest.dropFirst())
                _suffix = body.components(separatedBy: ":")
                while _suffix.count < 2 { _suffix.append("") }
                if _suffix.count > 2 {
                    _suffix[1] = _suffix[1...].joined(separator: ":")
                    _suffix = Array(_suffix.prefix(2))
                }
            } else {
                _suffix = Array(repeating: "", count: 2)
            }
            return RelayGreetingDecoded(
                variant: .register,
                instanceId: _suffix[1],
                token: _suffix[0]
            )
        }
        if s.hasPrefix("listen") {
            let rest = String(s.dropFirst(6))
            var _suffix: [String] = []
            if !rest.isEmpty {
                if !rest.hasPrefix(":") { throw PigeonWireError.malformed }
                let body = String(rest.dropFirst())
                _suffix = body.components(separatedBy: ":")
                while _suffix.count < 2 { _suffix.append("") }
                if _suffix.count > 2 {
                    _suffix[1] = _suffix[1...].joined(separator: ":")
                    _suffix = Array(_suffix.prefix(2))
                }
            } else {
                _suffix = Array(repeating: "", count: 2)
            }
            return RelayGreetingDecoded(
                variant: .listen,
                instanceId: _suffix[1],
                token: _suffix[0]
            )
        }
        throw PigeonWireError.malformed
    }

}
