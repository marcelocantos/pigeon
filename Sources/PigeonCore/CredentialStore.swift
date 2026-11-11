// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

import Foundation

#if canImport(Security)
import Security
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

/// A uniform interface for persisting a `PairingArtifact` across
/// processes/restarts. Backing implementations are platform-specific
/// (Keychain on iOS/macOS, file on linux/desktop fallback); the
/// interface is the same.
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
}

#if canImport(Security)

/// Optional Keychain access-control policy for `KeychainCredentialStore`.
///
/// The library default (`.afterFirstUnlock`) does **not** require Touch ID
/// / Face ID. Opt into `.userPresence` or `.biometryCurrentSet` only on
/// Mac hosts that can show an interactive prompt. iOS apps should keep
/// the default so pairing secrets are available after first unlock
/// without a biometric challenge on every launch. See
/// `docs/mac-keychain.md`.
public enum KeychainAccessControl: Sendable, Equatable {
    /// `kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly`. No user-presence
    /// prompt. Default — safe for iOS and non-interactive hosts.
    case afterFirstUnlock
    /// `SecAccessControlCreateWithFlags(..., kSecAccessControlUserPresence)`.
    /// Touch ID when enrolled, otherwise device passcode / login password.
    case userPresence
    /// `SecAccessControlCreateWithFlags(..., kSecAccessControlBiometryCurrentSet)`.
    /// Current enrolled biometry; the item is invalidated if the biometric
    /// set changes.
    case biometryCurrentSet
}

/// Reference Keychain-backed credential store for iOS / macOS.
/// Stores the artifact's canonical JSON as a `kSecClassGenericPassword`
/// item under a configurable service+account.
///
/// Default accessibility is AfterFirstUnlockThisDeviceOnly with **no**
/// `SecAccessControl` user-presence flag. Pass `accessControl:` to opt
/// into Touch ID / biometry on Mac hosts that prompt.
public final class KeychainCredentialStore: CredentialStore {
    public let service: String
    public let account: String
    public let accessControl: KeychainAccessControl

    public init(
        service: String,
        account: String = "pigeon-pairing-artifact",
        accessControl: KeychainAccessControl = .afterFirstUnlock
    ) {
        self.service = service
        self.account = account
        self.accessControl = accessControl
    }

    public func save(_ artifact: PairingArtifact) throws {
        let data = try artifact.toJSON()
        try delete()
        var attributes: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: account,
            kSecValueData as String: data,
        ]
        // kSecAttrAccessible and kSecAttrAccessControl are mutually exclusive.
        if accessControl == .afterFirstUnlock {
            attributes[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
        } else {
            attributes[kSecAttrAccessControl as String] = try makeAccessControl(accessControl)
        }
        let status = SecItemAdd(attributes as CFDictionary, nil)
        guard status == errSecSuccess else {
            throw CredentialStoreError.backingStore("SecItemAdd: OSStatus=\(status)")
        }
    }

    public func load() throws -> PairingArtifact {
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
        return try PairingArtifact.fromJSON(data)
    }

    public func delete() throws {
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

    public func isExpired() throws -> Bool {
        let a = try load()
        return a.isExpired()
    }
}

/// Builds a `SecAccessControl` for an opt-in user-presence policy.
/// Internal so tests can probe flag creation without writing a Keychain item
/// (which would prompt on `SecItemCopyMatching`).
func makeAccessControl(_ policy: KeychainAccessControl) throws -> SecAccessControl {
    let flags: SecAccessControlCreateFlags
    switch policy {
    case .afterFirstUnlock:
        throw CredentialStoreError.backingStore("afterFirstUnlock does not use SecAccessControl")
    case .userPresence:
        flags = .userPresence
    case .biometryCurrentSet:
        flags = .biometryCurrentSet
    }
    var error: Unmanaged<CFError>?
    guard let acl = SecAccessControlCreateWithFlags(
        nil,
        kSecAttrAccessibleWhenUnlockedThisDeviceOnly,
        flags,
        &error
    ) else {
        let msg = error?.takeRetainedValue().localizedDescription ?? "unknown"
        throw CredentialStoreError.backingStore("SecAccessControlCreateWithFlags: \(msg)")
    }
    return acl
}

#endif

/// File-backed credential store. Useful for tests, Linux, or any
/// scenario where Keychain is unavailable. Stores the artifact JSON
/// at the given URL with permissions `0600`.
public final class FileCredentialStore: CredentialStore {
    public let url: URL
    public var now: () -> Date = { Date() }

    public init(url: URL) {
        self.url = url
    }

    public func save(_ artifact: PairingArtifact) throws {
        let data = try artifact.toJSON()
        try FileManager.default.createDirectory(
            at: url.deletingLastPathComponent(),
            withIntermediateDirectories: true,
            attributes: [.posixPermissions: 0o700])
        try data.write(to: url, options: [.atomic])
        try? FileManager.default.setAttributes(
            [.posixPermissions: 0o600], ofItemAtPath: url.path)
    }

    public func load() throws -> PairingArtifact {
        guard FileManager.default.fileExists(atPath: url.path) else {
            throw CredentialStoreError.noCredential
        }
        let data = try Data(contentsOf: url)
        return try PairingArtifact.fromJSON(data)
    }

    public func delete() throws {
        if FileManager.default.fileExists(atPath: url.path) {
            try FileManager.default.removeItem(at: url)
        }
    }

    public func isExpired() throws -> Bool {
        let a = try load()
        return a.isExpired(now: now())
    }
}
