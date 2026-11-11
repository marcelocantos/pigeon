# macOS Keychain identity and biometry ACL

Mac backends can store the long-term `crypto.Identity` (X25519 + Ed25519
private halves) in the system Keychain instead of a `0600` file. Swift
clients can persist a `PairingArtifact` the same way via
`KeychainCredentialStore`. This note is the Mac-daemon guidance for
**when** to opt into user-presence / biometry, and what codesigning does
to those items.

The E2E crypto **wire format is unchanged**. Access control is a
host-local Keychain attribute on the stored blob, not a pairing or
session field.

## Defaults (no prompt)

Library and demo defaults stay **non-interactive**:

| Surface | Default | Prompt? |
|---------|---------|---------|
| Swift `KeychainCredentialStore` | `kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly`, no `SecAccessControl` | No. iOS is **not** forced to Touch ID on every launch. |
| echo-backend `newKeychainIdentity` | `kSecAttrAccessibleWhenUnlocked`, `kSecAttrSynchronizable=false` | No. CI / headless hosts keep working. |

Do not opt into biometry on iOS app launch paths or on any host that
cannot show a UI (CI, launchd without Aqua, SSH). User-presence items
fail with `errSecInteractionNotAllowed` when no one can tap.

## Opt-in user presence / biometry

When a **Mac host that prompts** wants Touch ID (falling back to the
login password) instead of a silent Keychain unlock:

### Swift — pairing artifact

```swift
let store = KeychainCredentialStore(
    service: "MyApp",
    accessControl: .userPresence)          // or .biometryCurrentSet
try store.save(artifact)
```

`.userPresence` is `SecAccessControlCreateWithFlags` with
`kSecAccessControlUserPresence`. `.biometryCurrentSet` uses
`kSecAccessControlBiometryCurrentSet` (item dies if the enrolled
biometric set changes). `kSecAttrAccessible` is **not** set alongside
the ACL — they are mutually exclusive; protection class is the ACL's
`kSecAttrAccessibleWhenUnlockedThisDeviceOnly` argument.

### Go — echo-backend identity

```go
// Default (no prompt), same as today:
return newKeychainIdentity("com.example.echo-backend", "default")

// Interactive Mac host:
return newKeychainIdentityWithAccess(
    "com.example.echo-backend", "default", accessUserPresence)
// or accessBiometryCurrentSet
```

Decoded keys are still cached in process memory after the first
Keychain read; `Sign` / `DeriveSharedSecret` do not re-prompt.

## Codesign, CDHash, and Canticode

Keychain items are bound to the calling binary's **code-signing
identity**. macOS keys that partition on:

- **Stable signature** (Developer ID / Apple Development with a fixed
  team, or a dedicated **Canticode** signing identity once that is in
  use): the same item remains readable across binary upgrades. Biometry
  ACL approval, once granted to that identity, sticks.
- **Ad-hoc signature** (`codesign -s -`, `go build` without
  `codesign`): each rebuild mints a **new CDHash**. macOS treats the
  new binary as a different program. The old item is invisible (the
  daemon generates a fresh keypair → clients must re-pair) **and** any
  user-presence ACL approval is asked again.

Until Canticode (or another stable signing identity) is the build
default, **binary upgrades still re-trigger Keychain approval**. That
is expected, not a pigeon bug. Shipping an ad-hoc daemon with
`.userPresence` / `accessUserPresence` is the worst of both worlds:
Touch ID on every rebuild *and* a re-pair.

Practical rule:

1. Dev loop, CI, file-backed `NewFileIdentity`: leave the default
   (no ACL).
2. Interactive Mac daemon you actually ship: sign with a **stable**
   identity, then opt into `accessUserPresence` (or Swift
   `.userPresence`).
3. Moving ad-hoc → Canticode / Developer ID is a one-time partition
   change: expect one re-pair and one ACL re-approval.

See also the comments on `examples/echo/backend/keychain_identity_darwin.go`
(T23) for the generic-password layout.
