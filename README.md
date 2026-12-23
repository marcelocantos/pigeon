# Pigeon

Pigeon is a WebTransport relay library and server (Go + Swift + Kotlin + C + TypeScript) that enables
connections between devices where the backend sits on a private network
with no ingress. The relay forwards opaque ciphertext over QUIC — it never
sees plaintext traffic. Applications import pigeon's packages rather than
implementing relay, pairing, or crypto logic themselves. <!-- claim: e2e-confidentiality -->

If you use an agentic coding tool, include [`agents-guide.md`](agents-guide.md)
in the project context.

## Trust Model

All application traffic is end-to-end encrypted (protocol v2,
[`docs/protocol-v2.md`](docs/protocol-v2.md)):

- **Handshake:** pairing and every reconnect run one handshake,
  `Noise_IKpsk2_25519_ChaChaPoly_SHA256` (the WireGuard pattern). Each
  endpoint has one long-term X25519 static key. Pairing takes its psk and
  the responder's static key from the QR token; a reconnect uses the
  pairing secret both sides stored. Every session's keys mix fresh
  ephemerals from both sides. <!-- claim: handshake-noise-ikpsk2, fresh-ephemerals-in-session-keys -->
- **Record layer:** ChaCha20-Poly1305, with per-stream keys derived from
  the handshake, a sealed stream name, authenticated close records, and
  datagrams under their own key with a replay window. <!-- claim: record-layer-construction -->
- **Key confirmation:** a backend delivers a session only after the
  client's first record verifies, so a replayed handshake is never
  accepted. <!-- claim: replay-never-accepted -->
- **Confirmation code:** a 6-digit code from the final handshake hash is
  shown on both devices during pairing, so the user can tell the device in
  their hand is the one that paired. <!-- claim: confirmation-code -->
- **One implementation:** the handshake and record layer exist once, in
  the C core; Go (cgo), Swift, Kotlin (JNI) and TypeScript (WebAssembly)
  all run it. <!-- claim: one-implementation -->

The relay handles only ciphertext and has no access to session keys. It
does see metadata (instance IDs, addresses, timing and sizes) and can
drop or delay traffic; section 18 of the protocol spec lists what v2 does
not protect. To report a vulnerability, see [`SECURITY.md`](SECURITY.md). <!-- claim: e2e-confidentiality, relay-sees-metadata -->

### Relay TLS

Every SDK verifies the relay's certificate and host by default, before
the greeting (which carries the bearer token) is sent: the system roots
in Go, the Security framework on Apple platforms, the system CA
certificates on Android, and the system CA bundle elsewhere
(`docs/protocol-v2.md` section 4.1). To use a private or self-signed
relay, trust its certificate explicitly: <!-- claim: relay-tls-verified-by-default -->

| SDK | Trust a given certificate | Opt out (development only) | <!-- claim: no-hardcoded-insecure-skip-verify -->
|---|---|---|
| Go | `TLS: &tls.Config{RootCAs: pool}` | `TLS: &tls.Config{InsecureSkipVerify: true}` |
| C | `.tls = { .ca_file = "relay.pem" }` or `.ca_pem` | `.tls = { .insecure_skip_verify = true }` |
| Swift | `tls: RelayTLS(caCertFile: "relay.pem")` or `caCertPEM:` | `tls: RelayTLS(insecureSkipVerify: true)` |
| Kotlin | `tls = RelayTLS(caCertFile = "relay.pem")` or `caCertPem =` | `tls = RelayTLS(insecureSkipVerify = true)` |

A development relay writes its generated certificate for clients to
trust: `./pigeon --cert-out relay.pem`.

## How It Works

1. A **backend** registers with the relay over a single WebTransport
   endpoint (`/pigeon`) — or raw QUIC for native clients — and is assigned
   a unique instance ID. It then parks a small pool of *listen*
   connections at the relay, each awaiting a client.
2. A **client** connects by instance ID. The relay matches it to one of
   the backend's parked listen connections and bridges the two QUIC
   connections end-to-end, so every client gets its own opaque pipe to the
   backend — reliable streams and unreliable datagrams alike.
3. Pairing and encryption happen end to end, above the relay layer, in
   pigeon's SDKs: the relay bridges bytes it cannot read.

## Go Library

The Go peer uses cgo and system **libsodium development headers/library** via
`pkg-config libsodium` (e.g. `apt install libsodium-dev pkg-config` or
`brew install libsodium pkg-config`). The module zip contains the C amalgamation,
not the repository’s native `c/vendor/build` artifacts. `CGO_ENABLED=1` is
required; a missing libsodium dependency fails the build rather than disabling
peer encryption. The separately tagged `csdke2e` C/ngtcp2 conformance suite
requires a source checkout and `make test-c-ngtcp2`; it is not part of the
external module’s default `go test ./...`.

```bash
go get github.com/marcelocantos/pigeon
```

```go
import (
    "github.com/marcelocantos/pigeon"
    "github.com/marcelocantos/pigeon/crypto"
    "github.com/marcelocantos/pigeon/protocol"
    "github.com/marcelocantos/pigeon/qr"
)
```

| Package    | Purpose                                                     |
|------------|-------------------------------------------------------------|
| root       | Relay server and client sessions (register, connect, streams, datagrams) |
| `pairing/` | The pairing ceremony: responder (`Register`/`Accept`) and initiator (`Initiate`) |
| `crypto/`  | Long-term identity keys and the v2 stored pairing record     |
| `cwire/`   | The cgo binding to the C core (handshake and record layer)   |
| `protocol/`| Declarative state machine framework and code generators      |
| `qr/`      | Terminal QR code rendering and LAN IP detection              |

**Quick integration — relay + encrypted channel:**

```go
// Backend registers with the relay and waits for a paired client. Its
// instance ID is derived from its identity's static key.
listener, instanceID, _ := pigeon.Register(ctx, &pigeon.RegisterArgs{
    Identity:  identity,                         // crypto.Identity (long-term static key)
    Pairing:   lookupPairingRecord,              // func(peerInstanceID string) (*crypto.PairingRecord, error)
    Relay:     "https://carrier-pigeon.fly.dev",
    Token:     os.Getenv("PIGEON_TOKEN"),        // optional; wires through BearerTokenAuth
    Datagrams: map[string]uint64{"video": 1},
})
defer listener.Close()
fmt.Println("Instance ID:", instanceID)
session, _ := listener.Accept(ctx)     // one paired client per call
defer session.Close()

// Client reconnects with the record it stored after pairing.
session, _ := pigeon.Connect(ctx, &pigeon.ConnectArgs{
    Record:    pairingRecord,                    // *crypto.PairingRecord from the pairing ceremony
    Identity:  identity,
    Datagrams: map[string]uint64{"video": 1},
})
defer session.Close()

// Reliable stream — every message is sealed by the v2 record layer.
chat, _ := session.OpenStream(ctx, "chat")
chat.Send([]byte("hello"))
data, _ := chat.Recv(ctx)

// Unreliable datagrams (latency-sensitive data, e.g. video frames).
video := session.Datagram("video")
video.Send(frame)
part, _ := video.Recv(ctx) // part.Payload
```

There is no separate encryption step and no unencrypted mode: Connect and
Register run the protocol v2 handshake (`docs/protocol-v2.md`), and every
stream record and datagram is sealed by the C core. <!-- claim: no-unencrypted-mode -->

## Swift Package

Add the GitHub repo as an SPM dependency:

```
https://github.com/marcelocantos/pigeon
```

The package provides two libraries (iOS 16+, macOS 13+):

- **PigeonCore** — pure Swift, no cryptography: opaque pairing-record
  and artifact types, credential stores, generated machines and wire
  helpers, and the deprecated, unencrypted `PigeonConn` relay pipe
  (backend side only: `register` and `listen`).
  Links on iOS without host-only vendor `.a` files.
- **Pigeon** — full stack (`PigeonCore` + `CPigeon` + ngtcp2):
  identities, pairing (`PigeonPairing`, `PigeonPairingResponder`),
  sessions (`PigeonSession`, `PigeonListener`). Every handshake and
  record runs in the C core. Supported on macOS and on iOS (device and
  Apple-silicon simulator); see "Swift / iOS (SPM)" below for the
  vendor build each needs.

```swift
// Pair once: scan the token, show the code, store the record.
let store = FileCredentialStore(url: dir.appendingPathComponent("pairing.json"))
let identity = try PigeonIdentity.loadOrCreate(in: store)
let pairing = try await PigeonPairing.initiate(token: tokenText, identity: identity)
show(try pairing.code())                       // the user compares it
try store.save(PairingArtifact(record: try await pairing.confirm()))

// Reconnect later from what the store holds.
let session = try await PigeonSession.connect(
    record: try store.load().record, identity: identity,
    datagramChannels: [DatagramChannelDef(name: "dg", channelID: 1)])
let chat = try await session.openStream(name: "chat")
try await chat.send(Data("hello".utf8))
let reply = try await chat.recv()
try await session.close()
```

## Android/Kotlin Library

Publish the Android AAR via [JitPack](https://jitpack.io) from a **pushed,
verified commit SHA** containing `jitpack.yml`. The existing v0.34.0 tag
predates this configuration and does **not** resolve as an Android AAR; do
not use it or v0.33.0 for this dependency. After publication, verify the
immutable SHA with `python3 scripts/check-android-publication.py <full-sha>`;
only then use that SHA in a consumer (Gradle):

```kotlin
// settings.gradle.kts
dependencyResolutionManagement {
    repositories {
        maven("https://jitpack.io")
    }
}

// build.gradle.kts
dependencies {
    implementation("com.github.marcelocantos:pigeon:<verified-40-character-commit-sha>")
}
```

Requires JDK 17+ / Android API 33+ (for X25519).

```kotlin
// Pair once: scan the token, show the code, store the record.
val identity = Identity.generate()
val record = pair(token, identity, confirm = { code -> userAccepts(code) })
credentialStore.save(PairingArtifact.mint(record))
credentialStore.saveIdentity(identity)

// Reconnect later. Every handshake and record runs in the C core (JNI).
connectPaired(record, identity, datagramChannels = listOf(DatagramChannelDef("dg", 1))).use { session ->
    session.openStream("chat").use { chat ->
        chat.send("hello".toByteArray())
        val reply = chat.recv()
    }
}
```

## C Client Library

Pure C client library distributed as two files: `dist/pigeon.h` + `dist/pigeon.c`.
Sessions, streams and handshakes are opaque heap objects built only from a completed handshake.

```c
#include "pigeon.h"
// Compile: clang -DPIGEON_CRYPTO_LIBSODIUM $(pkg-config --cflags --libs libsodium) pigeon.c your_app.c

// Reconnect to a paired backend over your transport's bridged primary
// stream (transport = your QUIC callbacks; record = the stored v2 record).
pigeon_noise_static_key key;
pigeon_noise_static_key_from_keypair(&key, &identity_keypair);
pigeon_session_handshake_args args = {
    .identity = &key, .record = &record, .route = "",
    .transport = &transport, .primary = primary,
};
pigeon_session *session = NULL;
pigeon_session_connect(&args, &session);

pigeon_stream *chat = NULL;
pigeon_session_open_stream(session, "chat", &chat);
pigeon_stream_send(chat, (const uint8_t *)"hello", 5);
```

Includes the Noise_IKpsk2 handshake, the v2 record layer (ChaCha20-Poly1305),
pairing and the generated state machines. `PIGEON_MAX_MSG` is the sole
build-time knob.

## Pairing Ceremony

Pairing is the v2 "pair" handshake (`docs/protocol-v2.md` section 8):

1. The responder (the device that shows the QR code, usually the backend)
   registers at the relay and gets a relay-assigned instance ID. It mints
   a token holding its static public key, a one-time 32-byte psk, an
   expiry, the instance ID and the relay URL, and shows it as a QR code. <!-- claim: token-expiry-enforced -->
2. The initiator (the device that scans it) dials that instance through
   the relay and runs `Noise_IKpsk2` with the token's psk and static key.
   Message 2 carries a fresh pairing secret from the responder.
3. Both sides show a 6-digit code derived from the final handshake hash;
   each user accepts or rejects, and each side sends a sealed verdict.
4. Only if both accepted does each side store a pairing record: the
   peer's static key and the pairing secret. The token is single use. <!-- claim: pairing-stores-only-if-both-accept, token-single-use -->

In Go the responder is `pairing.Register` / `Pairer.Accept` and the
initiator is `pairing.Initiate`; the other SDKs have the same two roles.

![Pairing ceremony state machines](docs/PairingCeremony.svg)

## Persistent Pairing

After the first pairing ceremony, save a `PairingRecord` for reconnection
without re-scanning the QR code:

```go
// After pairing (pairing.Ceremony.Confirm) — save this securely: it holds
// the pairing secret.
data, _ := record.Marshal()
os.WriteFile("pairing.rec", data, 0600)

// On reconnect — load the record for this identity and connect.
data, _ = os.ReadFile("pairing.rec")
record, _ := crypto.UnmarshalPairingRecord(data, identity.PublicKey())
session, _ := pigeon.Connect(ctx, &pigeon.ConnectArgs{
    Record:   record,
    Identity: identity,
})
defer session.Close()
```

The record holds no private key (the static key stays in the
`crypto.Identity`); it holds the peer's static key and the pairing secret,
which is the psk of every reconnect handshake. Each reconnect derives fresh
keys from both sides' ephemerals (`docs/protocol-v2.md` section 10). <!-- claim: pairing-record-holds-no-private-key -->

For the consumer-app integration path — pairing once, persisting via a
`CredentialStore`, reconnecting, and re-pairing on expiry — see the
**[Pairing Artifact Lifecycle guide](docs/pairing-lifecycle.md)**.

## Channels

Named reliable streams and datagram channels provide independent,
multiplexed communication paths over a session's connection.

```go
// Named reliable streams — both peers call Open/Accept with the same name
stream, _ := session.OpenStream(ctx, "game-state")
stream.Send(data)

peerStream, _ := session.AcceptStream(ctx, "game-state")
data, _ := peerStream.Recv(ctx)

// Datagram channels — pre-declared by name in RegisterArgs/ConnectArgs.Datagrams
video := session.Datagram("video")
video.Send(frame)
frame, _ := video.Recv(ctx)
```

Each named stream is its own QUIC stream on the session's connection (no
head-of-line blocking between streams); its name travels only inside its
first sealed record. Each datagram is sealed with an explicit sequence
number (checked against a replay window), with the channel ID inside the
ciphertext. <!-- claim: datagram-header-sealed, stream-name-sealed -->

Stream lifecycle (Go Session): `CloseWrite()` sends a sealed close record
and QUIC STREAM FIN (write half-close; the peer's `Recv` returns `io.EOF`,
while a FIN without a close record is `ErrStreamTruncated`); `Reset()` is
RESET_STREAM + STOP_SENDING; `Close()` finishes the stream in both
directions: it sends the close record and FIN if they have not gone, stops
reading, wipes the stream's keys and returns its QUIC stream slot, whether
or not the peer's direction was read to its end. Call it on every stream you
are done with: a QUIC peer may have only 100 incoming streams open, and a
stream's slot returns only once it is read to its end or closed. After the
close record the receive that reads it goes on to the stream's FIN, and
bytes after it abort the session. What a paired peer can make a session hold
is bounded: at most the QUIC allowance of 100 incoming streams open at once,
and, of the streams no `AcceptStream` has asked for, at most
`DefaultMaxBufferedStreams` (one) per name parked for `DefaultStreamRendezvous`
(two seconds), the rest reset at once
(`TestE2EWhatAPeerCanMakeASessionHold`). WebTransport Sessions and the C ngtcp2 transport emit
the same signals on a live carrier (`RegisterArgs.WebTransport`,
`pigeon_stream_close_write` / `pigeon_stream_reset`). `Session.GoAway()` refuses new streams and leaves
in-flight ones up; `Session.Close()` still aborts the connection.
Unmatched incoming names park for 2s (at most one per name) then reset.
`RegisterArgs.Streams` / `ConnectArgs.Streams`, if non-empty, allowlists
accepted names — undeclared opens reset immediately. See `STABILITY.md`. <!-- claim: record-clean-close, data-after-close-aborts, peer-held-resources-bounded, stream-allowlist -->

## Multi-service nodes

One paired node can front several independently-addressed services over a
**single pairing** — pair once with the node, then discover and join its
services by *route*. A service is a `Session` (not a multiplex over
channels), so each gets its own connection, channels, and lifecycle.

```go
// Backend: pair once, expose routes + a discovery policy.
listener, _, _ := pigeon.Register(ctx, &pigeon.RegisterArgs{
    Identity: id, Pairing: resolve, Relay: relayURL,
    Discover: func(clientID string) ([]pigeon.RouteEntry, error) {
        return []pigeon.RouteEntry{{Route: "game-a", Metadata: []byte("Space Battle")}}, nil
    },
})
for {
    s, _ := listener.Accept(ctx)
    go dispatch(s.Route(), s) // route → service
}

// Client: enumerate, then join a service by route (over the one pairing).
ctrl, _ := pigeon.Connect(ctx, &pigeon.ConnectArgs{Record: rec, Identity: cid})
routes, _ := ctrl.Enumerate(ctx)              // [{game-a, "Space Battle"}]
game, _ := pigeon.Connect(ctx, &pigeon.ConnectArgs{
    Record: rec, Identity: cid, Route: "game-a",
})
```

The route travels inside the encrypted payload of handshake message 1
(`docs/protocol-v2.md` section 6.7), so the relay cannot read which
service a client asked for (ProVerif's route-secrecy lemma;
`TestV2NoPlaintextIdentityRouteOrNameOnTheWire`), though traffic
metadata may still hint at it; route metadata is opaque application
bytes. Design and deployment shapes (in-process dispatch vs
cascading relay): [docs/multiplexing.md](docs/multiplexing.md). <!-- claim: route-secret -->

## LAN Upgrade

When both peers are on the same LAN, an established Session transparently
swaps its carrier from the relay to a direct QUIC connection. Session
identity, AEAD material, and the application API stay the same — only the
underlying transport changes (🎯T48).

```go
// Backend: start a LAN server and pass it into Register.
lan, _ := pigeon.NewLANServer("", nil) // random port, self-signed cert
defer lan.Close()

listener, _, _ := pigeon.Register(ctx, &pigeon.RegisterArgs{
    Identity: identity,
    Pairing:  lookupPairingRecord,
    Relay:    relayURL,
    LAN:      lan, // advertise direct path after each Accept
})
defer listener.Close()
session, _ := listener.Accept(ctx)
// session.LANReady() closes when the client upgrades; session.UsingLAN()
// reports whether the active carrier is the direct path.

// Client: opt into LAN upgrade.
session, _ := pigeon.Connect(ctx, &pigeon.ConnectArgs{
    Record:    pairingRecord,
    Identity:  identity,
    PreferLAN: true, // dial NewLANServer when offered
})
defer session.Close()

// Wait (optional) for the carrier swap, then use streams as usual.
select {
case <-session.LANReady():
    // Direct path is active.
case <-ctx.Done():
}
stream, _ := session.OpenStream(ctx, "chat")
stream.Send([]byte("hello over LAN"))
```

`LANServer` is a standalone QUIC listener that can serve multiple clients.
After activation the backend opens an encrypted control stream with a
challenge; the client dials the advertised address, proves the challenge,
and both sides swap their Session transport to the verified connection.
If the dial fails (peers not co-located), the Session stays on the relay.

The C client does the same from `pigeon_connect` (🎯T94). Set
`lan_wait_ms` in `pigeon_connect_args` and it waits that long after the
handshake for the offer, dials the LAN server with its certificate pinned
to the offer's hash, answers the challenge and moves the session before
`pigeon_connect` returns, so every stream the caller opens runs on the
direct path. The dial and challenge together get `lan_timeout_ms`
(default 3 s). Any failure leaves the session on the relay, and
`pigeon_connect_lan_status` says why: <!-- claim: lan-challenge-secret -->

```c
pigeon_connect_args a = { /* relay, identity, record, ... */
                          .lan_wait_ms = 1500 };
pigeon_connection *conn;
if (pigeon_connect(&a, &conn) == 0)
    printf("%s\n", pigeon_connect_lan_status(conn)); // "lan 192.168.1.5:50123"
```

After the swap the backend closes the relay connection, so a session on
the direct path ends if that path fails. A client that reconnects goes
through the relay again and gets a fresh offer.

The relay's `--lan` flag only starts a standalone listener for local
development (port / cert-hash probing). Application backends always create
their own `NewLANServer` and pass it via `RegisterArgs.LAN`.

## Fault Injection Testing

The `faultproxy` package provides a transparent UDP proxy for testing
under adverse network conditions:

```go
proxy, _ := faultproxy.New(relayAddr, &faultproxy.Profile{
    Latency:    50 * time.Millisecond,
    Jitter:     20 * time.Millisecond,
    PacketLoss: 0.05,
    Corrupt:    0.01,
})
defer proxy.Close()
// Connect to proxy.Addr() instead of the real relay.
```

Supports latency, jitter, packet loss, corruption, bandwidth
throttling, blackhole periods, sequence-aware drop (`DropAfter`,
`DropWindowStart`/`DropWindowEnd`), and programmable per-packet hooks
(`PacketHook`). A nil profile is passthrough.

## Verifying a release

Every GitHub release after v0.36.0 carries
`SHA256SUMS` over its relay tarballs, and each tarball and `SHA256SUMS`
has a GitHub build provenance attestation (Sigstore-signed, recorded with
this repository). Earlier releases have neither. <!-- claim: release-checksums-and-provenance -->

```bash
VERSION=X.Y.Z   # the release you are installing
gh release download "v$VERSION" -R marcelocantos/pigeon \
  -p "pigeon-$VERSION-linux-amd64.tar.gz" -p SHA256SUMS

# 1. The tarball is the one the release lists.
sha256sum -c --ignore-missing SHA256SUMS        # macOS: shasum -a 256 -c --ignore-missing SHA256SUMS

# 2. It was built by this repository's release workflow on a
#    GitHub-hosted runner.
gh attestation verify "pigeon-$VERSION-linux-amd64.tar.gz" -R marcelocantos/pigeon \
  --signer-workflow marcelocantos/pigeon/.github/workflows/release.yml \
  --deny-self-hosted-runners
```

Add `--source-ref "refs/tags/v$VERSION"` to step 2 to require that the
build ran for that tag. That holds for a release's own run; a release
rebuilt by hand (`workflow_dispatch`) checks out the tag but runs from
`master`, so its attestation names `master` as the source ref.

What each route lets you check:

- **Relay tarballs** (above): content and provenance, both.
- **Homebrew** (`marcelocantos/tap/pigeon`): the formula installs the
  same release tarball and Homebrew checks its sha256 on download, so
  the binary is verifiable as above (`gh attestation verify "$(brew
  --cache pigeon)" ...`) and the formula's sha256 lines can be compared
  with `SHA256SUMS`. The formula itself is written by `tapper` from the
  maintainer's machine; no attestation covers the formula's content.
- **Android AAR** (JitPack): JitPack builds it from the commit you name,
  on its own infrastructure. No checksum or attestation from this
  repository covers the AAR, and nothing proves JitPack's build matches
  the source. Name a full commit SHA (as above) and lock the artifact's
  hash with Gradle dependency verification
  (`gradle/verification-metadata.xml`), which detects a change after
  your first fetch but cannot vouch for that first fetch; or build the
  AAR from source (`android/gradlew -p android :pigeon:assembleRelease`).
- **Go module**: `go` checks every module against the public checksum
  database (sum.golang.org); `go mod verify` re-checks your cache.
- **Swift package / C amalgamation**: source at a git revision; SwiftPM
  records the revision in `Package.resolved`.

## Running the Relay Server

```bash
go build -o pigeon ./cmd/pigeon
PORT=443 ./pigeon                           # self-signed cert (development)
./pigeon --cert-out relay.pem               # ...written out for clients to trust
./pigeon --cert-san 192.168.1.20 --cert-out relay.pem  # ...also naming a LAN address
./pigeon --cert cert.pem --key key.pem      # production TLS certificate
```

The server is also deployable via Fly.io (`fly.toml` and `Dockerfile`
are included). The image is a static binary on distroless (base images
pinned by digest, no shell) running as uid 65532 with a read-only-capable
root filesystem; it writes only to `XDG_DATA_HOME` (certmagic's store,
a volume on Fly), and binds ports 443 through the binary's
`cap_net_bind_service` file capability. Locally: <!-- claim: relay-image-hardened -->

```bash
docker build -t pigeon-relay .
docker run --read-only --cap-drop ALL --cap-add NET_BIND_SERVICE \
  -e QUIC_PORT=4433 -v pigeon-data:/data/certmagic -e XDG_DATA_HOME=/data/certmagic \
  -p 443:443/udp -p 4433:4433/udp pigeon-relay
```

Map host and container ports one to one: WebTransport registration
failed when UDP 443 was published on another host port.

**Endpoints (HTTP/3 over WebTransport):**

| Route              | Description                                                  |
|--------------------|--------------------------------------------------------------|
| `GET /health`      | Liveness probe (`{"status":"ok"}`)                           |
| `GET /status`      | Process info (version, commit, uptime) as JSON               |
| `GET /pigeon`      | Single entry point; the role (register / listen / connect) is set by the greeting on the primary stream |

**Datagram parts (🎯T59):** `Datagram.Send` may emit multiple QUIC datagrams for one logical message. `Datagram.Recv` returns a `DatagramPart` (`MsgID`, `Index`, `Total`, `Payload`) for each as it arrives — no library reassembly.

Native clients use raw QUIC (ALPN `"pigeon"`) on the QUIC port instead of
WebTransport; the same greeting selects the role.

## Configuration

| Flag / Env var | Default | Description |
|----------------|---------|-------------|
| `--port` / `PORT` | `443` | WebTransport listening port (UDP + TCP) |
| `--quic-port` / `QUIC_PORT` | `4433` | Raw QUIC listening port (native clients) |
| `--domain` | — | Domain for automatic Let's Encrypt TLS (e.g. `carrier-pigeon.fly.dev`) |
| `--acme-email` | — | Email for Let's Encrypt account |
| `--cert` | — | TLS certificate file (PEM); if `--domain` is not set |
| `--key` | — | TLS private key file (PEM); used with `--cert` |
| `--cert-validity` | `365` | Self-signed certificate validity in days (use ≤14 for WebTransport `serverCertificateHashes`) |
| `--cert-out` | — | Write the generated self-signed certificate (PEM) to this file, for clients to trust explicitly ([Relay TLS](#relay-tls)) |
| `--cert-san` | — | Comma-separated extra IP addresses / DNS names for the generated self-signed certificate (it always names `localhost` and the loopback addresses), e.g. the LAN address a device dials |
| `--lan` | — | Start a LAN QUIC listener at this address (dev convenience). App backends pass `NewLANServer` via `RegisterArgs.LAN` for automatic upgrade (see [LAN Upgrade](#lan-upgrade)). |
| `PIGEON_TOKEN` | — | Bearer token required for backend registration; open if unset. Wires through the default `BearerTokenAuth` verifier; replace with any custom `pigeon.Auth` for more complex admission policies. Send the token in the `Authorization: Bearer` header; the `?token=` query form still works but is deprecated (URLs are logged by proxies) and the relay logs a warning when it sees one. | <!-- claim: bearer-token-gates-registration -->
| `--greeting-timeout` | `10s` | Time a new connection has to send its greeting (at most 4 KiB) |
| `--first-message-timeout` | `10s` | Time a client matched to a backend listen has to send its first message |
| `--max-handshaking` | `256` | Connections allowed in the greeting or key-proof phase at once |
| `--max-instances` | `1024` | Registered instances allowed |
| `--max-listens` / `--max-listens-per-instance` | `4096` / `16` | Parked backend listens allowed in total / per instance |
| `--max-waiters` / `--max-waiters-per-instance` | `1024` / `64` | Client connects allowed to wait for a listen in total / per instance |
| `--max-bridges` | `1024` | Admitted client connects (waiting or bridged) allowed |
| `--version` | — | Print version and exit |
| `--help-agent` | — | Print usage + embedded [`agents-guide.md`](agents-guide.md) |

Build-time version injection:

```bash
go build -ldflags "-X main.version=v1.0.0 -X github.com/marcelocantos/pigeon.Commit=$(git rev-parse HEAD)" ./cmd/pigeon
```

Fly deploys pass the same values as Docker build-args so `curl https://…/status` reports the running revision.

Max message frame size: 1 MiB (constant `maxMessageSize`).

## Consuming pigeon from another app

Pigeon is two surfaces: a **Go module** and a **Swift package** (`Package.swift`).
Prefer **sibling checkouts** or a **tagged GitHub dependency** over vendoring
or git submodules — same pattern as Jevons.

### Go

```bash
go get github.com/marcelocantos/pigeon@v0.33.0   # or latest tag
```

Local development (sibling clone next to your module):

```go
// go.mod
replace github.com/marcelocantos/pigeon => ../pigeon
```

Public API entry points: root package `Register` / `Connect` / `Session`,
plus `crypto`, `pairing`, `qr`, `backchannel`. See `examples/echo/`.

### Swift / iOS (SPM)

The product name is **`Pigeon`** (depends on the `CPigeon` C target).

**Path dependency** (XcodeGen / Xcode local package — best while iterating):

```yaml
# project.yml
packages:
  Pigeon:
    path: ../../pigeon   # sibling of your app repo
targets:
  YourApp:
    dependencies:
      - package: Pigeon
        product: Pigeon
```

**Versioned GitHub dependency** (release / CI pin — as in Jevons):

```yaml
packages:
  Pigeon:
    url: https://github.com/marcelocantos/pigeon
    from: 0.32.0
```

One-time on each machine that builds the C stack from source:

```bash
make build-vendor-deps       # macOS: libsodium + OpenSSL + ngtcp2 static libs
make build-vendor-deps-ios   # iOS: the same, for iphoneos + iphonesimulator
```

The vendored C sources (libsodium, OpenSSL 3.5 LTS, ngtcp2) are git
submodules pinned to release commits listed in `c/vendor/pins.txt`.
Every vendor build script (`c/vendor/build.sh`, `build-android.sh`,
`build-ios.sh`) refuses to build unless the submodule gitlink, the
checked-out commit and the pin all agree and no tracked file differs;
outside a git checkout (a Docker build) it fetches each source by its
pinned commit. `go run ./scripts/vendorosv` checks the pinned commits
against the OSV database, as `.github/workflows/vendor-scan.yml` does
weekly. <!-- claim: vendored-sources-pinned -->

`make build-vendor-deps-ios` (`bash c/vendor/build-ios.sh`) cross-compiles
the five libraries for iOS device (arm64) and the Apple-silicon simulator
(arm64) and packages each as an XCFramework under
`c/vendor/build-ios/xcframeworks/`, with one slice per SDK, so Xcode
links the right archive for the destination. `Package.swift` links them
for iOS only, and declares them only once they exist, so a checkout that
never built for iOS resolves unchanged. Needs Xcode, cmake, perl and
autotools; about ten minutes. The simulator slice is arm64 only (Apple
silicon): build simulator destinations with `ARCHS=arm64`, or pick a
concrete simulator rather than `generic/platform=iOS Simulator`.

Notes:

- `Package.swift` links those static libs with linker `unsafeFlags` and
  **absolute paths** (rooted at the package checkout via `#filePath`).
  Relative `c/vendor/…` flags resolve against the *app* CWD when Xcode
  links the consumer dylib and break path/git dependents (Orthograph,
  Jevons, …).
- iOS links the XCFrameworks from `make build-vendor-deps-ios`, with no
  `unsafeFlags` (a `binaryTarget` path is package-relative). Without them
  an iOS build of `Pigeon` fails to link; `PigeonCore` needs neither.
  `scripts/ios-device-e2e.sh` (`make ios-device-e2e`; queue it in the
  pueue `lab` group, since the device is shared) is the physical-iPhone
  oracle: pairing and an encrypted echo through a LAN
  relay whose certificate the device verifies, and system-root
  verification against the deployed relay. Jevons still pins older
  pure-Swift tags (`0.19.x`) that predate the CPigeon static stack.
- Fine for an **application** target (Xcode / XcodeGen). A pure SwiftPM
  *library* that depends on Pigeon may still be rejected by SPM’s
  unsafe-flag rules — prefer depending from the app target, or open an
  issue if you need a binary XCFramework product.
- Minimum platforms: iOS 16, macOS 13.
- Import: `import Pigeon`.

### Orthograph

Orthograph’s daemon uses the Go module; the iPad app uses the Swift
package via path `../../pigeon`. See orthograph `AGENTS.md` (Sibling
dependencies).

## Running Tests

```bash
make bullseye   # every SDK's suite, TLC, ProVerif, the C SDK E2E and the journey
make journey    # the v2 journey: every SDK through the relay binary
go test ./...   # Go: relay, cwire, pairing, protocol and E2E tests
swift test      # Swift: the C core through CPigeon, and relay E2E
```

`make journey` starts the relay binary and a Go backend, and for each of
Go, C, Swift, Kotlin (JVM) and TypeScript (node + WebAssembly) pairs,
reconnects, exchanges a stream message and a datagram each way and closes
cleanly; then, at the relay position, it replays a recorded session and
flips one byte of each handshake message, which must all be rejected.

## Protocol Code Generation

Protocol state machines are defined in YAML (`protocol/pairing.yaml`,
`protocol/session.yaml`, `protocol/pathswitch.yaml`) and used to
generate Go, Swift, Kotlin, C, TLA+ and PlantUML outputs, and the wire
helpers (`protocol/wireformats.yaml`) for every SDK including TypeScript:

```bash
go run ./cmd/protogen protocol/pairing.yaml
```

## Formal Model

Two kinds of model, with different jobs:

- **Security: ProVerif.** Protocol v2 is modelled symbolically in
  [`formal/proverif`](formal/proverif) against a Dolev-Yao attacker that
  controls the relay and the network: the pairing and session handshakes
  (`Noise_IKpsk2`, docs/protocol-v2.md sections 6-10), the same with one
  party compromised before the run, the pairing confirmation code and
  verdicts, the record layer (streams, close records, datagrams) and
  relay authentication. Its lemmas cover secrecy of the session master
  keys and the pairing secret (forward secrecy included), injective
  agreement where the backend accepts a session (so a replayed handshake
  is never accepted), no key-compromise impersonation, secrecy of the
  route, that without the token's psk nobody can pair with the
  responder, what a holder of a copied token can do with and without a
  code comparison, that a record is accepted only for the stream,
  direction and type it was sealed for, and that only the key holder
  passes relay authentication. Each lemma is also run against a mutant
  of the model that must falsify it. The models state their limits at
  the top of `formal/proverif/pigeon-v2.pvl`: perfect cryptography,
  record counters and replay windows left to TLA+, a limited set of
  compromise scenarios, and composition between the models argued rather
  than checked. <!-- claim: token-holder-pairs-unless-compared, proverif-mutants-falsify -->
- **Lifecycle: TLA+.** TLC checks honest-run invariants of the pairing
  flow (`formal/PairingCeremony.tla`), the session transport and path
  lifecycle (`formal/SessionMachine.tla`) and path switching
  (`formal/PathSwitch.tla`). Each run is paired with a mutant of its
  model, made fresh from the generated spec, that TLC must reject, and
  passes only if the run also reaches every state of every actor and the
  premise of every checked implication (`cmd/tlcgate`), so an invariant
  cannot pass because the states it talks about never happen. These
  models have no attacker; they make no security claim. <!-- claim: tlc-vacuity-gate, tlc-mutants-red -->
- **Record layer: TLA+ with an attacker.** `formal/RecordLayer.tla`
  gives the channel to an attacker that drops, duplicates, reorders,
  truncates, replays across streams, directions, sessions and between
  streams and datagrams, and injects frames it cannot authenticate.
  TLC checks that a stream delivers an in-order prefix of what was sent
  and ends cleanly only after the sender's close record, that no record
  surfaces on another stream or channel, that a stream opens once and a
  datagram is delivered at most once, and that only authentic datagrams
  move the replay window. Each property has a mutant TLC must reject,
  and the model lists its abstractions (symbolic AEAD, one direction,
  small bounds). <!-- claim: record-stream-in-order, record-no-cross-stream, record-no-cross-channel, record-stream-opened-once, record-datagram-once, record-window-authentic-only -->
- **LAN upgrade: TLA+ with an attacker.** `formal/LANPath.tla` gives the
  relay and the LAN to an attacker that withholds the offer, answers for
  the offered address, dials the backend's LAN listener itself and cuts
  any connection. TLC checks that the session never moves to a path the
  attacker terminates, that the backend's challenge never reaches the
  attacker, that a client is never left on a direct connection
  nobody serves, and that neither side loses the session to the other
  side's part in an upgrade. The last two each found a race in the Go
  backend, since fixed; each property has a mutant TLC must reject. A LAN
  path that dies between the backend's move and the client's still loses
  the session. Traffic is not modelled record by record there (that is
  `RecordLayer.tla`). <!-- claim: lan-no-attacker-path, lan-challenge-secret, lan-no-silent-path, lan-upgrade-keeps-session -->

```bash
bash scripts/formal-proverif.sh   # ProVerif lemmas and their mutants
bash scripts/ci-run-tlc.sh        # TLC models and their mutants
```

## Licence

Apache 2.0 — see [LICENSE](LICENSE).
