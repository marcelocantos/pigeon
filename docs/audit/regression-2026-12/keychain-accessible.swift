// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Reproduces the macOS login-keychain behaviour of KeychainCredentialStore.put
// (Sources/PigeonCore/CredentialStore.swift). The store passes
// kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly and does not pass
// kSecUseDataProtectionKeychain. This script adds an item with that same
// attribute set, prints the attributes the keychain stored, and exits 1
// when the accessibility class was not stored.
//
//   swift docs/audit/regression-2026-12/keychain-accessible.swift
//
// The item uses a fresh service name and is deleted before the process exits.
// The secret is a fixed non-key pattern, not an identity.

import Foundation
import Security

let service = "pigeon-audit-sdk-\(UUID().uuidString)"
let account = "pigeon-identity"
let secret = Data(repeating: 0x11, count: 32)

let addQuery: [String: Any] = [
    kSecClass as String: kSecClassGenericPassword,
    kSecAttrService as String: service,
    kSecAttrAccount as String: account,
]
// exit() does not run defer, so every path deletes the item itself.
func cleanup() {
    SecItemDelete(addQuery as CFDictionary)
}

var attributes = addQuery
attributes[kSecValueData as String] = secret
attributes[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
let added = SecItemAdd(attributes as CFDictionary, nil)
print("SecItemAdd without kSecUseDataProtectionKeychain: \(added)")
guard added == errSecSuccess else {
    fputs("setup failed: SecItemAdd returned \(added)\n", stderr)
    cleanup()
    exit(2)
}

let read: [String: Any] = [
    kSecClass as String: kSecClassGenericPassword,
    kSecAttrService as String: service,
    kSecAttrAccount as String: account,
    kSecReturnAttributes as String: true,
    kSecMatchLimit as String: kSecMatchLimitOne,
]
var result: CFTypeRef?
let copied = SecItemCopyMatching(read as CFDictionary, &result)
print("SecItemCopyMatching attributes: \(copied)")
let stored = result as? [String: Any] ?? [:]
for key in stored.keys.sorted() {
    print("  \(key) = \(stored[key]!)")
}

let dataProtection = attributes.merging([
    kSecUseDataProtectionKeychain as String: true,
    kSecAttrAccount as String: account + "-dp",
]) { _, new in new }
let dp = SecItemAdd(dataProtection as CFDictionary, nil)
print("SecItemAdd with kSecUseDataProtectionKeychain: \(dp)")
if dp == errSecSuccess {
    var cleanup = addQuery
    cleanup[kSecAttrAccount as String] = account + "-dp"
    cleanup[kSecUseDataProtectionKeychain as String] = true
    SecItemDelete(cleanup as CFDictionary)
}

let got = stored[kSecAttrAccessible as String] as? String
let want = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly as String
if got != want {
    fputs("FAIL: item is missing \(want) (kSecAttrAccessible=\(got ?? "absent"))\n", stderr)
    cleanup()
    exit(1)
}
cleanup()
print("PASS")
