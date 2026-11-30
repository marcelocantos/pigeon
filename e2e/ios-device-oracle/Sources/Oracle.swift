// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// The iOS device oracle (🎯T76), run by scripts/ios-device-e2e.sh on a
// physical iPhone. Every handshake, record and certificate check runs in
// the C core through the full `Pigeon` product, built for iOS.
//
// Checks, chosen by the launch environment:
//   lan  (PIGEON_ORACLE_TOKEN, _CONTROL, _RELAY_CA_B64): a fresh pairing
//        with cmd/pigeon-android-fixture through a LAN relay whose
//        self-signed certificate (naming the LAN address) is trusted
//        explicitly; then a reconnect from the stored record, "ping" on
//        stream "chat", the byte-exact "echo: ping", and the ack the
//        fixture waits for. The protocol is DeviceEchoTest.kt's.
//   live (PIGEON_ORACLE_LIVE_HOST): the default RelayTLS (system roots,
//        SecTrust) against a publicly certified relay: by name it
//        verifies; by its IPv4 address and as <ip>.sslip.io it is
//        refused (c/test/csdke2e/tls_live_test.go).
//
// Results go to stdout, which `devicectl device process launch --console`
// relays to the script: one `ORACLE ...` line per step, then
// IOS_ORACLE_<CHECK>_PASS or IOS_ORACLE_<CHECK>_FAIL, then
// IOS_ORACLE_DONE, and the process exits 0 only if every check passed.

import Foundation
import Pigeon
import SwiftUI

@main
struct OracleApp: App {
    @StateObject private var oracle = Oracle()

    var body: some Scene {
        WindowGroup {
            Text(oracle.status)
                .font(.system(.body, design: .monospaced))
                .padding()
                .task { await oracle.run() }
        }
    }
}

struct OracleFailure: Error, CustomStringConvertible {
    let description: String
    init(_ description: String) { self.description = description }
}

@MainActor
final class Oracle: ObservableObject {
    @Published var status = "pigeon device oracle"
    private var started = false

    private let env = ProcessInfo.processInfo.environment

    private func log(_ line: String) {
        print(line)
        fflush(stdout)
        status += "\n" + line
    }

    func run() async {
        guard !started else { return }
        started = true
        setvbuf(stdout, nil, _IOLBF, 0)
        var ok = true
        var ran = 0
        if env["PIGEON_ORACLE_TOKEN"] != nil {
            ran += 1
            ok = await check("LAN") { try await self.lan() } && ok
        }
        if env["PIGEON_ORACLE_LIVE_HOST"] != nil {
            ran += 1
            ok = await check("LIVE") { try await self.live() } && ok
        }
        if ran == 0 {
            log("ORACLE no check requested (set PIGEON_ORACLE_TOKEN and/or PIGEON_ORACLE_LIVE_HOST)")
            ok = false
        }
        log("IOS_ORACLE_DONE ok=\(ok)")
        exit(ok ? 0 : 1)
    }

    private func check(_ name: String, _ body: () async throws -> Void) async -> Bool {
        do {
            try await body()
            log("IOS_ORACLE_\(name)_PASS")
            return true
        } catch {
            log("IOS_ORACLE_\(name)_FAIL \(error)")
            return false
        }
    }

    private func require(_ key: String) throws -> String {
        guard let v = env[key], !v.isEmpty else { throw OracleFailure("missing \(key)") }
        return v
    }

    // MARK: lan

    private func lan() async throws {
        let token = try require("PIGEON_ORACLE_TOKEN")
        let controlURL = try require("PIGEON_ORACLE_CONTROL")
        guard let caData = Data(base64Encoded: try require("PIGEON_ORACLE_RELAY_CA_B64")),
              let caPEM = String(data: caData, encoding: .utf8),
              caPEM.contains("BEGIN CERTIFICATE")
        else { throw OracleFailure("PIGEON_ORACLE_RELAY_CA_B64 is not a base64 PEM certificate") }
        // The LAN relay's certificate is the only trust anchor:
        // verification stays on, by the same SecTrust path as production.
        let tls = RelayTLS(caCertPEM: caPEM)

        try await awaitLocalNetwork(controlURL)

        let identity = try PigeonIdentity.generate()
        let pairing = try await PigeonPairing.initiate(token: token, identity: identity, tls: tls)
        let code = try pairing.code()
        log("ORACLE pairing handshake done; SAS \(code)")
        let sas = try await control("\(controlURL)/sas", method: "POST", body: code)
        guard sas == 204 else {
            try? await pairing.reject()
            throw OracleFailure("fixture refused the SAS: HTTP \(sas)")
        }
        let record = try await pairing.confirm()
        log("ORACLE paired; SAS matched the fixture's")

        // Store and reload the pairing, as an app would across launches.
        let dir = FileManager.default.temporaryDirectory
            .appendingPathComponent("pigeon-oracle-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }
        let store = FileCredentialStore(url: dir.appendingPathComponent("pairing.json"))
        try store.save(PairingArtifact(record: record))
        let stored = try store.load().record

        let ready = try await control("\(controlURL)/ready", method: "GET")
        guard ready == 204 else { throw OracleFailure("fixture backend did not register: HTTP \(ready)") }

        let session = try await PigeonSession.connect(record: stored, identity: identity, tls: tls)
        log("ORACLE reconnected from the stored pairing; peer \(session.peerInstanceID)")
        let chat = try await session.openStream(name: "chat")
        try await chat.send(Data("ping".utf8))
        let reply = try await chat.recv()
        guard reply == Data("echo: ping".utf8) else {
            throw OracleFailure("echo = \(String(decoding: reply, as: UTF8.self).debugDescription), want \"echo: ping\"")
        }
        log("ORACLE encrypted echo byte-exact: \"echo: ping\"")
        // The ack rides the same encrypted stream, only after the echo.
        try await chat.send(Data("ack: echo: ping".utf8))
        let ack = try await control("\(controlURL)/ack", method: "GET")
        guard ack == 204 else { throw OracleFailure("fixture did not receive the byte-exact ack: HTTP \(ack)") }
        log("ORACLE fixture confirmed the encrypted ack")
        try? chat.close()
        try? await session.close()
    }

    // iOS asks for Local Network access on an app's first LAN connection
    // and fails connections until it is answered (the script taps Allow
    // through spyder). Wait for any HTTP answer from the fixture (its "/"
    // is a 404) before the relay dials, whose handshake timeout is short.
    private func awaitLocalNetwork(_ control: String) async throws {
        guard let u = URL(string: "\(control)/") else { throw OracleFailure("bad control URL \(control)") }
        let deadline = Date().addingTimeInterval(90)
        var lastError = ""
        while Date() < deadline {
            do {
                let (_, resp) = try await URLSession.shared.data(for: URLRequest(url: u, timeoutInterval: 5))
                if resp is HTTPURLResponse {
                    log("ORACLE local network reachable")
                    return
                }
            } catch {
                lastError = "\(error.localizedDescription)"
            }
            try await Task.sleep(nanoseconds: 1_000_000_000)
        }
        throw OracleFailure("LAN fixture unreachable for 90 s (Local Network access denied?): \(lastError)")
    }

    private func control(_ url: String, method: String, body: String? = nil) async throws -> Int {
        guard let u = URL(string: url) else { throw OracleFailure("bad control URL \(url)") }
        var req = URLRequest(url: u, timeoutInterval: 45)
        req.httpMethod = method
        if let body { req.httpBody = Data(body.utf8) }
        let (_, resp) = try await URLSession.shared.data(for: req)
        return (resp as? HTTPURLResponse)?.statusCode ?? -1
    }

    // MARK: live

    private static let verifyFailed = "relay certificate verification failed"

    private func live() async throws {
        let host = try require("PIGEON_ORACLE_LIVE_HOST")
        let port = env["PIGEON_ORACLE_LIVE_PORT"] ?? "4433"
        var failures: [String] = []

        // By name: the REGISTER dial (handshake, greeting, the relay's
        // ack) completes only if the certificate verified.
        if let err = await dialRegister(host, port) {
            failures.append("dial \(host) with the system roots: \(err)")
        } else {
            log("ORACLE live \(host): verified, register completed")
        }

        guard let ip = ipv4(of: host) else {
            throw OracleFailure((failures + ["\(host) has no IPv4 address"]).joined(separator: "; "))
        }
        let refusals = [
            (ip, "IP address mismatch"),
            (ip.replacingOccurrences(of: ".", with: "-") + ".sslip.io", "hostname mismatch"),
        ]
        for (target, want) in refusals {
            let err = await dialRegister(target, port)
            if let err, err.contains(Self.verifyFailed), err.contains(want) {
                log("ORACLE live \(target): refused as expected: \(err)")
            } else {
                failures.append("dial \(target): got \(err ?? "success"), want \"\(Self.verifyFailed)\" (\(want))")
            }
        }
        if !failures.isEmpty {
            for f in failures { log("ORACLE live FAIL \(f)") }
            throw OracleFailure("\(failures.count) live check(s) failed")
        }
    }

    // nil if the dial completed, else the transport's last_error.
    private func dialRegister(_ host: String, _ port: String) async -> String? {
        let worker = BigStackWorker()
        return await worker.run { () -> String? in
            do {
                let t = try Ngtcp2Transport(host: host, port: port, role: .register(),
                                            tls: RelayTLS(), timeoutMs: 15_000)
                t.close()
                return nil
            } catch Ngtcp2TransportError.initFailed(let message) {
                return message
            } catch {
                return "\(error)"
            }
        }
    }

    private func ipv4(of host: String) -> String? {
        var hints = addrinfo()
        hints.ai_family = AF_INET
        hints.ai_socktype = SOCK_DGRAM
        var res: UnsafeMutablePointer<addrinfo>? = nil
        guard getaddrinfo(host, nil, &hints, &res) == 0, let first = res else { return nil }
        defer { freeaddrinfo(res) }
        var buf = [CChar](repeating: 0, count: Int(INET_ADDRSTRLEN))
        let ok = first.pointee.ai_addr.withMemoryRebound(to: sockaddr_in.self, capacity: 1) { sin -> Bool in
            var addr = sin.pointee.sin_addr
            return inet_ntop(AF_INET, &addr, &buf, socklen_t(buf.count)) != nil
        }
        return ok ? String(cString: buf) : nil
    }
}
