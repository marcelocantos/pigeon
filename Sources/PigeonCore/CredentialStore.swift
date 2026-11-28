// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

import Foundation

#if canImport(Security)
import Security
#endif
#if canImport(Glibc)
import Glibc
#endif

/// Errors specific to `CredentialStore`.
public enum CredentialStoreError: LocalizedError {
    /// No credential is currently stored.
    case noCredential
    /// The platform-specific backing store reported an error.
    case backingStore(String)

    public var errorDescription: String? {
        switch self {
        case .noCredential: "No credential stored"
        case .backingStore(let m): "Credential store: \(m)"
        }
    }
}

/// A uniform interface for persisting what a device needs to reconnect
/// to a paired peer across processes and restarts: the `PairingArtifact`
/// (which holds the pairing record) and the device's long-term identity
/// (`StoredIdentity`). They are stored separately, so the artifact never
/// carries the private key. Backing implementations are platform-specific
/// (Keychain on iOS/macOS, file on linux/desktop fallback); the interface
/// is the same.
public protocol CredentialStore {
    /// Replaces any existing artifact.
    func save(_ artifact: PairingArtifact) throws
    /// Returns the stored artifact or throws `.noCredential`.
    func load() throws -> PairingArtifact
    /// Removes the stored artifact. No-op if absent.
    func delete() throws
    /// Convenience: loads and reports whether the stored artifact's
    /// `expiresAt` is in the past.
    func isExpired() throws -> Bool

    /// Replaces any existing identity.
    func saveIdentity(_ identity: StoredIdentity) throws
    /// Returns the stored identity or throws `.noCredential`.
    func loadIdentity() throws -> StoredIdentity
    /// Removes the stored identity. No-op if absent. Every record made
    /// for it becomes unusable.
    func deleteIdentity() throws
}

#if canImport(Security)

/// Reference Keychain-backed credential store for iOS / macOS. Stores the
/// artifact's canonical JSON and the identity's secret as two
/// `kSecClassGenericPassword` items under one service, accessible after
/// first unlock and never migrated to another device.
public final class KeychainCredentialStore: CredentialStore {
    public let service: String
    public let account: String
    public let identityAccount: String

    public init(service: String,
                account: String = "pigeon-pairing-artifact",
                identityAccount: String = "pigeon-identity") {
        self.service = service
        self.account = account
        self.identityAccount = identityAccount
    }

    public func save(_ artifact: PairingArtifact) throws {
        try put(try artifact.toJSON(), account: account)
    }

    public func load() throws -> PairingArtifact {
        try PairingArtifact.fromJSON(try get(account: account))
    }

    public func delete() throws {
        try remove(account: account)
    }

    public func isExpired() throws -> Bool {
        try load().isExpired()
    }

    public func saveIdentity(_ identity: StoredIdentity) throws {
        try put(identity.secret, account: identityAccount)
    }

    public func loadIdentity() throws -> StoredIdentity {
        StoredIdentity(secret: try get(account: identityAccount))
    }

    public func deleteIdentity() throws {
        try remove(account: identityAccount)
    }

    private func put(_ data: Data, account: String) throws {
        try remove(account: account)
        let attributes: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: account,
            kSecValueData as String: data,
            kSecAttrAccessible as String: kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly,
        ]
        let status = SecItemAdd(attributes as CFDictionary, nil)
        guard status == errSecSuccess else {
            throw CredentialStoreError.backingStore("SecItemAdd: OSStatus=\(status)")
        }
    }

    private func get(account: String) throws -> Data {
        let query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: account,
            kSecReturnData as String: true,
            kSecMatchLimit as String: kSecMatchLimitOne,
        ]
        var result: CFTypeRef?
        let status = SecItemCopyMatching(query as CFDictionary, &result)
        if status == errSecItemNotFound {
            throw CredentialStoreError.noCredential
        }
        guard status == errSecSuccess, let data = result as? Data else {
            throw CredentialStoreError.backingStore("SecItemCopyMatching: OSStatus=\(status)")
        }
        return data
    }

    private func remove(account: String) throws {
        let query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: account,
        ]
        let status = SecItemDelete(query as CFDictionary)
        if status != errSecSuccess && status != errSecItemNotFound {
            throw CredentialStoreError.backingStore("SecItemDelete: OSStatus=\(status)")
        }
    }
}

#endif

/// File-backed credential store. Useful for tests, Linux, or any
/// scenario where Keychain is unavailable. Stores the artifact JSON at
/// `url` and the identity secret at `identityURL`, each in a file that is
/// created with mode 0600 (never wider, not even briefly) and replaced
/// atomically by rename. Their directory is created 0700.
public final class FileCredentialStore: CredentialStore {
    public let url: URL
    public let identityURL: URL
    public var now: () -> Date = { Date() }

    /// `identityURL` defaults to `<url>.identity` beside the artifact.
    public init(url: URL, identityURL: URL? = nil) {
        self.url = url
        self.identityURL = identityURL
            ?? url.deletingLastPathComponent().appendingPathComponent(url.lastPathComponent + ".identity")
    }

    public func save(_ artifact: PairingArtifact) throws {
        try Self.writePrivateFile(try artifact.toJSON(), to: url)
    }

    public func load() throws -> PairingArtifact {
        try PairingArtifact.fromJSON(try Self.read(url))
    }

    public func delete() throws {
        try Self.remove(url)
    }

    public func isExpired() throws -> Bool {
        try load().isExpired(now: now())
    }

    public func saveIdentity(_ identity: StoredIdentity) throws {
        try Self.writePrivateFile(identity.secret, to: identityURL)
    }

    public func loadIdentity() throws -> StoredIdentity {
        StoredIdentity(secret: try Self.read(identityURL))
    }

    public func deleteIdentity() throws {
        try Self.remove(identityURL)
    }

    private static func read(_ url: URL) throws -> Data {
        guard FileManager.default.fileExists(atPath: url.path) else {
            throw CredentialStoreError.noCredential
        }
        return try Data(contentsOf: url)
    }

    private static func remove(_ url: URL) throws {
        if FileManager.default.fileExists(atPath: url.path) {
            try FileManager.default.removeItem(at: url)
        }
    }

    /// Write `data` to a fresh temporary file that open(2) creates with
    /// mode 0600 (O_CREAT | O_EXCL), flush it, then rename it over `url`.
    /// No reader ever sees a partial file or one with wider permissions.
    private static func writePrivateFile(_ data: Data, to url: URL) throws {
        let dir = url.deletingLastPathComponent()
        try FileManager.default.createDirectory(
            at: dir, withIntermediateDirectories: true,
            attributes: [.posixPermissions: 0o700])
        let tmp = dir.appendingPathComponent(".\(url.lastPathComponent).\(UUID().uuidString).tmp")
        let fd = open(tmp.path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0o600)
        guard fd >= 0 else {
            throw CredentialStoreError.backingStore("open \(tmp.path): errno \(errno)")
        }
        var renamed = false
        defer {
            if !renamed { unlink(tmp.path) }
        }
        let wrote: Bool = data.withUnsafeBytes { raw in
            guard var p = raw.baseAddress else { return true }
            var left = raw.count
            while left > 0 {
                let n = write(fd, p, left)
                if n < 0 {
                    if errno == EINTR { continue }
                    return false
                }
                p += n
                left -= n
            }
            return true
        }
        let synced = fsync(fd) == 0
        close(fd)
        guard wrote, synced else {
            throw CredentialStoreError.backingStore("write \(tmp.path): errno \(errno)")
        }
        guard rename(tmp.path, url.path) == 0 else {
            throw CredentialStoreError.backingStore("rename to \(url.path): errno \(errno)")
        }
        renamed = true
    }
}
