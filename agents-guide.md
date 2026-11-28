# Pigeon — Agent Guide

## What Is Pigeon?

Pigeon is a Go + Swift + Kotlin + C + TypeScript library for opaque authenticated WebTransport relay. It provides:

- A relay server that bridges WebTransport sessions without seeing plaintext
- E2E encryption (protocol v2: Noise_IKpsk2 + ChaCha20-Poly1305, implemented once in the C core) with a pairing ceremony
- A declarative protocol state machine framework with code generation (Go, Swift, Kotlin, C, TLA+, PlantUML; wire helpers also in TypeScript)
- A Swift package (`Pigeon`) for iOS 16+/macOS 13+
- A pure C client library (`dist/pigeon.h` + `dist/pigeon.c`) with zero heap allocations

## Go Packages

| Package | Import | Purpose |
|---------|--------|---------|
| `pairing` | `github.com/marcelocantos/pigeon/pairing` | The pairing ceremony: responder (`Register`, `Accept`) and initiator (`Initiate`) |
| `crypto` | `github.com/marcelocantos/pigeon/crypto` | Long-term identity keys, the v2 stored pairing record |
| `protocol` | `github.com/marcelocantos/pigeon/protocol` | State machine framework + pairing ceremony |
| `qr` | `github.com/marcelocantos/pigeon/qr` | Terminal QR rendering, LAN IP detection |

### crypto/

```go
// Long-term static key (never leaves the identity; ECDH runs inside it).
identity, err := crypto.NewFileIdentity("identity.json")
id := identity.InstanceID() // base64url(SHA-256(public key)[:16])

// The v2 stored pairing record (no private key; holds the pairing secret).
data, err := record.Marshal()
record, err := crypto.UnmarshalPairingRecord(data, identity.PublicKey())
```

There is no encrypted-channel API in Go: the handshake and every record
run in the C core (via `cwire`), behind `pigeon.Session`.

### protocol/

```go
p, err := protocol.LoadYAML("protocol/pairing.yaml")
m := protocol.NewMachine(actor, p)
m.RegisterGuard("guard_name", func(ctx context.Context) bool { ... })
m.RegisterAction("action_name", func(ctx context.Context) error { ... })
newState, err := m.Handle(ctx, message) // process recv trigger
newState, err := m.Step(ctx)            // fire internal trigger
```

### qr/

```go
qr.Print(os.Stdout, url) // render QR to terminal (Unicode half-blocks)
ip := qr.LanIP()         // "192.168.1.5" or "localhost" on error
```

### Root package (relay client)

The root package exposes `Register`, `Connect`, `Listener`, `Session`, `Stream`, and `Datagram`.

**`Register`** publishes a backend on the relay and returns a `*Listener` plus the stable `instanceID` to advertise. Each `listener.Accept(ctx)` call returns one `*Session` for a newly paired client.

**`Connect`** dials the backend named by a stored `*crypto.PairingRecord` and runs the v2 session handshake; it returns a `*Session` ready for I/O.

**`Session`** is the per-peer handle. It carries:
- `OpenStream(ctx, name) (*Stream, error)` — open a named reliable stream; the peer calls `AcceptStream` with the same name.
- `AcceptStream(ctx, name) (*Stream, error)` — accept a named stream opened by the peer.
- `Datagram(name) *Datagram` — retrieve a pre-declared datagram channel by name.
- `PeerID() string` — InstanceID of the remote peer.
- `GoAway() error` — drain: refuse new streams (`ErrSessionDraining`); in-flight streams stay up. Go Session only (v0.33).
- `Close() error` — send the sealed session close record, then close the QUIC connection (no drain).

**`Stream`** is a reliable, ordered message channel on the v2 record layer:
- `Send(msg []byte) error`
- `Recv(ctx context.Context) ([]byte, error)`
- `CloseWrite() error` — sealed close record + QUIC STREAM FIN (write half-close). The peer's `Recv` returns `io.EOF`; a FIN without a close record is `ErrStreamTruncated`. The peer can still reply.
- `Reset() error` — QUIC RESET_STREAM + STOP_SENDING (abort). Peer `Recv` fails; `pigeon.IsStreamReset(err)` is true.
- `Close() error` — same as `CloseWrite` (FIN), not an abort.

Unmatched incoming names park for `DefaultStreamRendezvous` (2s), at most `DefaultMaxBufferedStreams` (1) per name, then reset. `RegisterArgs.Streams` / `ConnectArgs.Streams`, if non-empty, is an allowlist: undeclared names reset immediately. Reserved library names (`\x00pigeon.enumerate`, `\x00pigeon.lan`, `\x00pigeon.goaway`) travel inside the sealed open record and are handled internally; applications cannot open them. This lifecycle is the Go Session surface; Swift/Kotlin/TS follow existing parity targets.

**`Datagram`** is an unreliable, unordered channel keyed by pre-agreed varint ID:
- `Send(payload []byte) error` — may emit multiple QUIC datagrams for one logical message.
- `Recv(ctx context.Context) (DatagramPart, error)` — one QUIC datagram as it arrives; no library reassembly.

```go
// Backend side.
listener, instanceID, err := pigeon.Register(ctx, &pigeon.RegisterArgs{
    Identity:  identity,          // crypto.Identity (long-term static key)
    Pairing:   lookupPairing,     // func(peerInstanceID string) (*crypto.PairingRecord, error)
    Relay:     "https://relay.example.com",
    Token:     bearerToken,       // optional; wires through BearerTokenAuth
    Datagrams: map[string]uint64{"video": 1},
    Streams:   []string{"chat"}, // optional allowlist; empty = any name
})
defer listener.Close()
// Advertise instanceID (e.g. as QR payload), then loop:
session, err := listener.Accept(ctx)
defer session.Close()

// Client side.
session, err := pigeon.Connect(ctx, &pigeon.ConnectArgs{
    Record:    pairingRecord,     // *crypto.PairingRecord from the pairing ceremony
    Identity:  identity,
    Datagrams: map[string]uint64{"video": 1},
})
defer session.Close()

// Named stream (both peers call matching Open/Accept).
stream, err := session.OpenStream(ctx, "control")
if err := stream.Send([]byte("hello")); err != nil { ... }
msg, err := stream.Recv(ctx)
// peer: stream, err := session.AcceptStream(ctx, "control")

// Datagram I/O.
video := session.Datagram("video")
video.Send(frame)
part, err := video.Recv(ctx) // part.Payload
```

## Multi-service nodes

One paired node can front several independently-addressed services over a
single pairing: pair once, then discover and join services by *route*. A
service is a `Session` (not a multiplex over channels).

- **`ConnectArgs.Route`** — client selects a service; empty = default.
  Multiple `Connect` calls with one `PairingRecord` but different routes
  yield independent concurrent Sessions.
- **`Session.Route()`** — the accepted backend Session exposes the route it
  was reached on, so the node dispatches (`route → service`).
- **`RegisterArgs.Discover func(clientID) ([]RouteEntry, error)`** — the
  node's discovery policy; `RouteEntry{Route, Metadata}` where `Metadata`
  is opaque app bytes. Visibility (Discover) is independent of
  connectability (accepting a routed `Connect`).
- **`Session.Enumerate(ctx) ([]RouteEntry, error)`** — client-side: list a
  node's visible routes (a snapshot; call again to refresh).

The route rides the end-to-end activation handshake — the relay never sees
it. Full design and deployment shapes: `docs/multiplexing.md`.

## Relay Authentication

The relay server accepts a `pigeon.Auth` hook that controls which backends and clients it admits. Both fields are optional; the zero `Auth` means "accept all" (open relay).

```go
type Auth struct {
    VerifyRegister func(ctx context.Context, req *RegisterRequest) error
    VerifyConnect  func(ctx context.Context, req *ConnectRequest) error
}
```

`Auth` is passed to `NewWebTransportServer` or `NewQUICServer` when constructing a relay. Client-side auth is separate: pass a `Token` in `ConnectArgs` / `RegisterArgs` and the relay checks it against the configured verifier.

**Built-in verifiers:**

`BearerTokenAuth(token string) Auth` — admits only registrations whose greeting token matches `token` (constant-time compare). An empty token returns the zero `Auth`. `VerifyConnect` is left unset — clients are admitted transitively by backend pairing logic.

`MutualTLSAuth(pool *x509.CertPool) Auth` — requires a TLS client certificate signed by one of the roots in `pool`. The caller must also set `tls.Config.ClientAuth = tls.RequireAndVerifyClientCert` on the server TLS config.

**`PIGEON_TOKEN`** wires through `BearerTokenAuth` by default. Adopt a custom `Auth` to replace it with any admission policy.

**`RegisterRequest` / `ConnectRequest`** expose the live transport handle for verifiers: `Token`, `InstanceID`, `TLS` (negotiated state + peer certs), `QUICConn` (raw QUIC; nil for WebTransport), and `HTTPRequest` (WebTransport upgrade request; nil for raw QUIC).

**Custom verifier example** (fingerprint allowlist):

```go
allowlist := map[string]bool{
    "AA:BB:CC:...": true,
}
auth := pigeon.Auth{
    VerifyRegister: func(ctx context.Context, req *pigeon.RegisterRequest) error {
        if req.TLS == nil || len(req.TLS.PeerCertificates) == 0 {
            return pigeon.ErrUnauthorized
        }
        fp := fingerprintSHA256(req.TLS.PeerCertificates[0])
        if !allowlist[fp] {
            return pigeon.ErrUnauthorized
        }
        return nil
    },
}
```

See [docs/DESIGN.md §2](docs/DESIGN.md) for the broader threat model that motivates these hooks.

## Relay Endpoints

| Route | Description |
|-------|-------------|
| `GET /health` | Liveness probe `{"status":"ok"}` (HTTP/3 and HTTPS) |
| `GET /status` | Process diagnostic: service, status, version, commit, started_at, uptime_sec |

**Datagram parts (🎯T59):** `Datagram.Send` may emit multiple QUIC datagrams for one logical message. `Datagram.Recv` returns `DatagramPart{MsgID, Index, Total, Payload}` per QUIC datagram as it arrives — no library reassembly. Whole messages have `Total=1`, `Index=0`.
| `GET /pigeon` | Single WebTransport entry point; the role (register / listen / connect) is set by the greeting on the primary stream |

Native clients use raw QUIC (ALPN `"pigeon"`) instead of WebTransport; the
same greeting variant (register / listen / connect) selects the role.

Multiple clients can connect to the same instance ID. The backend parks a
pool of listen connections at the relay; the relay matches each client to a
parked listen and bridges the two QUIC connections end-to-end, so backends
serve many peers concurrently — each over its own opaque pipe.

## Swift (SPM)

```
https://github.com/marcelocantos/pigeon
```

Products: `Pigeon` (full stack) and `PigeonCore` (pure Swift, no key
handling). Platforms: iOS 16+, macOS 13+. Every handshake and record runs
in the C core through `CPigeon`; there is no Swift crypto.

```swift
// Pair: scan the token, show the code, store the record.
let identity = try PigeonIdentity.loadOrCreate(in: store)
let pairing = try await PigeonPairing.initiate(token: tokenText, identity: identity)
show(try pairing.code())
try store.save(PairingArtifact(record: try await pairing.confirm()))

// Reconnect from the stored record.
let session = try await PigeonSession.connect(record: try store.load().record, identity: identity)
let chat = try await session.openStream(name: "chat")
try await chat.send(Data("hello".utf8))
```

## C Client Library

Distributed as two files: `dist/pigeon.h` + `dist/pigeon.c`. Compile with
`-DPIGEON_CRYPTO_LIBSODIUM` and link `-lsodium`.

```c
// Reconnect to a paired backend (pigeon/connect.h): the v2 session
// handshake over the transport's bridged primary stream.
pigeon_keypair kp;                 // this client's static key pair
pigeon_noise_static_key key;
pigeon_noise_static_key_from_keypair(&key, &kp);
pigeon_session_handshake_args args = {
    .identity = &key, .record = &record /* stored v2 record */, .route = "",
    .transport = &transport /* user-provided QUIC callbacks */, .primary = primary,
};
pigeon_session *s = NULL;
pigeon_session_connect(&args, &s);

// Streams and datagrams on the v2 record layer.
pigeon_stream *st = NULL;
pigeon_session_open_stream(s, "chat", &st);
pigeon_stream_send(st, (const uint8_t *)"hello", 5);
```

`PIGEON_MAX_MSG` (default 1 MiB) is the sole build-time knob. The
generated pairing state machines are included.

## Pairing Ceremony Flow

Protocol v2 pairing (`docs/protocol-v2.md` section 8) is one
`Noise_IKpsk2_25519_ChaChaPoly_SHA256` handshake with purpose `pair`:

```
Responder (shows QR)          Relay                  Initiator (scans QR)
--------------------          -----                  --------------------
register (relay assigns P) ──→
park listens on P ──────────→
show QR: static key, psk,
  expiry, P, relay URL
                                                     decode token, check expiry
                                       ←── connect:P
                              bridge
           ←──────────────── message 1 (e, es, s, ss) ────
           ─── message 2 (e, ee, se, psk; pairing secret) ──→
           ←──────────────── confirm record ──────────────
show code (6 digits)                                 show code (6 digits)
user accepts                                         user accepts
           ←────────── sealed verdicts, both ways ─────────→
store record {peer static key, pairing secret}       store record
           ←────────── close records, both ways ───────────→
```

The relay forwards bytes it cannot read. The psk and the responder's
static key from the QR authenticate the pairing; the confirmation code
(from the final handshake hash) tells the user the device in their hand
is the one that paired. The token is single use and expires.

In Go: `pairing.Register` + `Pairer.Accept` (responder, `Ceremony.Token`,
`Code`, `Confirm` / `Reject`) and `pairing.Initiate` (initiator).

## Persistent Pairing

After the first pairing ceremony, save a `PairingRecord` for reconnection
without repeating the ceremony:

```go
// After pairing (pairing.Ceremony.Confirm) — save securely (Keychain, a
// 0600 file): the record holds the pairing secret.
data, _ := record.Marshal()

// On reconnect — load the record for this identity and connect.
record, _ := crypto.UnmarshalPairingRecord(data, identity.PublicKey())
session, _ := pigeon.Connect(ctx, &pigeon.ConnectArgs{
    Record:   record,
    Identity: identity,
})
defer session.Close()
```

The record holds no private key; each reconnect derives fresh keys from
both sides' ephemerals and the pairing secret (`docs/protocol-v2.md`
section 10).

## Pairing Artifact Lifecycle

Each device generates its own static key, which never leaves it; a
pairing record comes only out of a pairing handshake between the two
devices. Swift and Kotlin wrap the record in a `PairingArtifact` (an
expirable envelope, default TTL 30 days, no private key and no token)
and persist it with a `CredentialStore` (`FileCredentialStore`,
`KeychainCredentialStore` in Swift, `AndroidKeystoreCredentialStore` in
Kotlin); Go stores `record.Marshal()` itself. The v1 server-minted
artifacts (`PairingHost`, `pigeon pair`, `ConnectWithArtifact`) are gone.
The integration guide is
**[docs/pairing-lifecycle.md](docs/pairing-lifecycle.md)**.

## Common Commands

```bash
make bullseye                             # every SDK, TLC, ProVerif, C E2E and the journey
make journey                              # every SDK pairs, reconnects and closes through the relay binary
go test ./...                             # all Go tests (relay, cwire, pairing, protocol, qr, E2E)
swift test                                # Swift tests
go build -o pigeon ./cmd/pigeon               # build relay binary
make generate && make amalgamate          # regenerate state machine code, then dist/
bash scripts/formal-proverif.sh           # ProVerif: v2 handshake security lemmas and mutants
cd formal && ./tlc PairingCeremony        # TLA+ lifecycle model (no attacker)
PORT=443 ./pigeon                           # run relay server (self-signed cert)
./pigeon --cert cert.pem --key key.pem      # run with real TLS certificate
```

## Configuration

| Flag/Env | Default | Description |
|----------|---------|-------------|
| `--port` / `PORT` | `443` | WebTransport listening port (UDP) |
| `--quic-port` / `QUIC_PORT` | `4433` | Raw QUIC listening port (native clients) |
| `--domain` | — | Domain for automatic Let's Encrypt TLS |
| `--acme-email` | — | Email for Let's Encrypt account |
| `--cert` | — | TLS certificate file (PEM); if omitted, generates self-signed |
| `--key` | — | TLS private key file (PEM) |
| `--cert-validity` | `365` | Self-signed certificate validity in days (use ≤14 for WebTransport `serverCertificateHashes`) |
| `--lan` | — | Start a LAN QUIC listener at this address (dev convenience). App backends pass `NewLANServer` via `RegisterArgs.LAN`; clients set `ConnectArgs.PreferLAN` (🎯T48). |
| `--version` | — | Print version and exit |
| `--help-agent` | — | Print this guide |
| `PIGEON_TOKEN` | — | Bearer token for backend registration auth. Wires through the default `BearerTokenAuth` verifier; replace with any custom `pigeon.Auth` for more complex admission policies. |

Build-time version injection: `-ldflags "-X main.version=<version> -X github.com/marcelocantos/pigeon.Commit=<sha>"`.
