// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

import XCTest
@testable import Pigeon

final class PairingArtifactTests: XCTestCase {

    // The record bytes are opaque to PigeonCore; any bytes do for the
    // envelope tests. Real records come from LoopbackPairing.
    private let record = PairingRecord(encoded: Data("PGR\u{02}opaque-record-bytes".utf8))
    private let issued = Date(timeIntervalSince1970: 1_777_000_000)  // deterministic

    private func tempStore() -> (FileCredentialStore, URL) {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        return (FileCredentialStore(url: dir.appendingPathComponent("artifact.json")), dir)
    }

    private func mode(_ url: URL) throws -> Int {
        let attrs = try FileManager.default.attributesOfItem(atPath: url.path)
        return (attrs[.posixPermissions] as? NSNumber)?.intValue ?? -1
    }

    func testJSONRoundTrip() throws {
        let a = PairingArtifact(record: record, issuedAt: issued)
        let restored = try PairingArtifact.fromJSON(try a.toJSON())
        XCTAssertEqual(restored.record, record)
        XCTAssertEqual(restored.issuedAt, issued)
        XCTAssertEqual(restored.expiresAt, issued.addingTimeInterval(defaultPairingTTL))
    }

    func testTextRoundTrip() throws {
        let text = try PairingArtifact(record: record, issuedAt: issued).toText()
        XCTAssertFalse(text.contains("="))
        XCTAssertFalse(text.contains("+"))
        XCTAssertFalse(text.contains("/"))
        XCTAssertEqual(try PairingArtifact.fromText(text).record, record)
    }

    func testMalformedInputThrows() {
        XCTAssertThrowsError(try PairingArtifact.fromText("!!!"))
        XCTAssertThrowsError(try PairingArtifact.fromJSON(Data("{}".utf8)))
        XCTAssertThrowsError(try PairingArtifact.fromJSON(
            Data(#"{"record":"not base64!","issued_at":"2026-01-01T00:00:00Z"}"#.utf8)))
    }

    func testIsExpired() {
        let a = PairingArtifact(record: record, issuedAt: issued, ttl: 24 * 60 * 60)
        XCTAssertFalse(a.isExpired(now: issued))
        XCTAssertFalse(a.isExpired(now: issued.addingTimeInterval(60 * 60)))
        XCTAssertTrue(a.isExpired(now: issued.addingTimeInterval(24 * 60 * 60)))
        XCTAssertTrue(a.isExpired(now: issued.addingTimeInterval(48 * 60 * 60)))
    }

    func testZeroTTLNeverExpires() {
        let a = PairingArtifact(record: record, issuedAt: Date(), ttl: 0)
        XCTAssertNil(a.expiresAt)
        XCTAssertFalse(a.isExpired(now: Date(timeIntervalSinceNow: 1_000_000_000)))
    }

    func testWireFormatHasNoKeyFields() throws {
        let data = try PairingArtifact(record: record, issuedAt: issued).toJSON()
        let object = try JSONSerialization.jsonObject(with: data) as? [String: Any]
        XCTAssertEqual(Set(object?.keys.map { $0 } ?? []), ["record", "issued_at", "expires_at"])
        XCTAssertEqual(object?["record"] as? String, record.encoded.base64EncodedString())
    }

    func testFileCredentialStoreRoundTrip() throws {
        let (store, dir) = tempStore()
        defer { try? FileManager.default.removeItem(at: dir) }

        XCTAssertThrowsError(try store.load())
        XCTAssertThrowsError(try store.isExpired())
        XCTAssertThrowsError(try store.loadIdentity())

        try store.save(PairingArtifact(record: record, issuedAt: issued))
        XCTAssertEqual(try store.load().record, record)
        XCTAssertEqual(try mode(dir), 0o700, "the store creates its directory 0700")

        let identity = try PigeonIdentity.generate()
        try store.saveIdentity(identity.stored())
        XCTAssertEqual(try PigeonIdentity(stored: try store.loadIdentity()).publicKey, identity.publicKey)

        try store.delete()
        XCTAssertThrowsError(try store.load())
        XCTAssertNoThrow(try store.loadIdentity(), "the identity is stored separately")
        try store.deleteIdentity()
        XCTAssertThrowsError(try store.loadIdentity())
    }

    func testFileCredentialStoreFilesAre0600AndReplaced() throws {
        let (store, dir) = tempStore()
        defer { try? FileManager.default.removeItem(at: dir) }

        // A pre-existing world-readable file is replaced, not chmodded.
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        FileManager.default.createFile(atPath: store.url.path, contents: Data("old".utf8),
                                       attributes: [.posixPermissions: 0o644])
        try store.save(PairingArtifact(record: record, issuedAt: issued))
        try store.saveIdentity(try PigeonIdentity.generate().stored())
        XCTAssertEqual(try mode(store.url), 0o600)
        XCTAssertEqual(try mode(store.identityURL), 0o600)
        XCTAssertEqual(try store.load().record, record)

        // No temporary files are left behind.
        let leftovers = try FileManager.default.contentsOfDirectory(atPath: dir.path)
            .filter { $0.hasSuffix(".tmp") }
        XCTAssertEqual(leftovers, [])
    }

    func testLoadOrCreateIdentityIsStable() throws {
        let (store, dir) = tempStore()
        defer { try? FileManager.default.removeItem(at: dir) }
        let first = try PigeonIdentity.loadOrCreate(in: store)
        let second = try PigeonIdentity.loadOrCreate(in: store)
        XCTAssertEqual(first.publicKey, second.publicKey)
    }

    func testFileCredentialStoreIsExpired() throws {
        let (store, dir) = tempStore()
        defer { try? FileManager.default.removeItem(at: dir) }
        try store.save(PairingArtifact(record: record, issuedAt: issued, ttl: 24 * 60 * 60))

        store.now = { self.issued.addingTimeInterval(60 * 60) }
        XCTAssertFalse(try store.isExpired())

        store.now = { self.issued.addingTimeInterval(48 * 60 * 60) }
        XCTAssertTrue(try store.isExpired())
    }
}
