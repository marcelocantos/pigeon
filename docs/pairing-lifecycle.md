# Pigeon — Pairing Artifact Lifecycle

How an application pairs a device once, keeps what pairing produced, and
reconnects on every launch, under protocol v2 (`docs/protocol-v2.md`
sections 8–10). The byte formats are normative there; this guide is the
integration view.

> **History.** Before protocol v2 (🎯T73) a server could mint a complete
> artifact for a client, holding the client's private key, and deliver it
> by QR or `xcrun` (`PairingHost`, the `pigeon pair` subcommand,
> `ConnectWithArtifact`). None of that exists any more: in v2 every
> device generates its own static key, which never leaves it, and a
> pairing record can only come out of a pairing handshake between the two
> devices. The old guide is in git history.

## What each side keeps

- **Identity** — the device's long-term X25519 static key. Its instance
  ID is derived from the public key. Generated on the device and stored
  under OS protection (`crypto.Identity` / `crypto.NewFileIdentity` in
  Go, `PigeonIdentity` in Swift, `Identity` in Kotlin, `Identity` in
  TypeScript). It is never sent anywhere.
- **Pairing record** — what a successful pairing stores on each side
  (section 9): the local role, both static public keys, the peer's
  instance ID, the 32-byte pairing secret, and the relay URL. It holds no
  private key, but the pairing secret is the psk of every reconnect, so
  store it under OS protection too. Re-pairing overwrites it; un-pairing
  deletes it.
- **Pairing artifact** (Swift and Kotlin) — a persistable envelope around
  the record with an issued-at and an optional expires-at
  (`defaultPairingTTL` / `DEFAULT_PAIRING_TTL`, 30 days). It carries no
  private key and no token. Expiry is an application policy: the
  artifact refuses to be used after it, and the user pairs again.
- **Credential store** — persistence for the identity and the artifact:
  `FileCredentialStore` (Swift, Kotlin; a 0600 file),
  `KeychainCredentialStore` (Swift), `AndroidKeystoreCredentialStore`
  (Kotlin). In Go, store `record.Marshal()` yourself, for example in a
  0600 file, and reload it with `crypto.UnmarshalPairingRecord`.

## Step 1 — the responder shows a token

The responder is the device that shows the QR code, usually the backend.
It registers at the relay, gets a relay-assigned instance ID, and mints a
single-use token: its static public key, a one-time psk, an expiry, the
instance ID and the relay URL (section 8.2). The token is a bearer secret
while it is valid: show it, never log or store it.

```go
pairer, _ := pairing.Register(ctx, &pairing.Args{Relay: relayURL, Identity: identity})
cer, _ := pairer.Accept(ctx)   // one ceremony, one fresh token
showQR(cer.Token)
```

## Step 2 — the initiator scans it and both sides compare a code

The initiator decodes the token, checks its expiry before any network
I/O, dials the responder through the relay and runs the "pair"
handshake. Both sides then show a 6-digit code derived from the final
handshake hash; each user accepts only if the codes match.

```go
// Go initiator
cer, _ := pairing.Initiate(ctx, &pairing.InitiateArgs{Rendezvous: tokenText, Identity: identity})
code, _ := cer.Code(ctx)
record, _ := cer.Confirm(ctx) // after the user accepted the code
```

```swift
// Swift initiator
let pairing = try await PigeonPairing.initiate(token: tokenText, identity: identity)
show(try pairing.code())
let record = try await pairing.confirm()
try store.save(PairingArtifact(record: record))
```

```kotlin
// Kotlin initiator
val record = pair(token, identity, confirm = { code -> userAccepts(code) })
store.save(PairingArtifact.mint(record))
```

The responder calls `Code` and then `Confirm` (or `Reject`) on its own
ceremony. A record is stored on a side only if both users accepted
(section 8.6).

## Step 3 — reconnect on every launch

The initiator reloads its identity and record and runs the "session"
handshake (section 10). Each reconnect derives fresh keys from both
sides' ephemerals; the route, if any, travels encrypted.

```go
session, _ := pigeon.Connect(ctx, &pigeon.ConnectArgs{Record: record, Identity: identity})
defer session.Close()
```

```swift
let session = try await PigeonSession.connect(record: try store.load().record, identity: identity)
```

```kotlin
store.load().checkNotExpired()
val session = connectPaired(store.load().record, identity)
```

## Step 4 — the backend accepts paired clients

The backend registers with its identity and a record lookup. The lookup
receives the instance ID of the client's authenticated static key; the
backend returns that client's responder record or refuses it.

```go
listener, _, _ := pigeon.Register(ctx, &pigeon.RegisterArgs{
    Identity: identity,
    Relay:    relayURL,
    Pairing: func(peerInstanceID string) (*crypto.PairingRecord, error) {
        return records.Lookup(peerInstanceID) // your store
    },
})
for {
    session, err := listener.Accept(ctx) // only after the client's confirm record verified
    ...
}
```

A client with no record is refused silently: the backend aborts the
handshake and reveals nothing (section 14).

## Step 5 — expiry and re-pairing

When an artifact expires, or a reconnect fails because the backend no
longer has a record for this device, pair again from Step 1. Re-pairing
with the same peer replaces both records.

## Security notes

- The token is the only secret that crosses out of band. Anyone who
  holds it before it is used or expires can pair as themselves; the
  confirmation code lets the users notice.
- The relay never sees the psk, the pairing secret or any key; it sees
  metadata (section 18).
- Neither the record nor the artifact holds a private key, but both hold
  the pairing secret. An attacker needs a device's static private key and
  its record to impersonate it.

## Reference

- `docs/protocol-v2.md` — the normative protocol.
- `STABILITY.md` — the per-SDK API surface.
- `make journey` — every SDK pairs, stores, reconnects and closes through
  the relay binary (`cmd/pigeon-journey`).
