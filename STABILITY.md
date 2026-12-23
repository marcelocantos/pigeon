# Stability

This document tracks pigeon's readiness for a 1.0 release — the point at which
backwards compatibility becomes a binding commitment. Once v1.0.0 ships,
breaking changes to any public surface listed below require a major version bump.

The pre-1.0 period (currently v0.x.x) exists to get the interaction surface right.

## SDK and release version lines

Pre-1.0, SDK package version fields are **not** required to equal the git release
tag. Use this table to resolve what a checkout or release artifact reports — do
not assume one number everywhere.

<!-- version-mapping-table -->

| Surface | Source | Field semantics | At immutable tag `v0.35.0` | Tracks git release tag? |
|---|---|---|---|---|
| GitHub release / Go module | Annotated tag `vX.Y.Z` | Release identity; tag name includes **`v` prefix**; Go: `go get github.com/marcelocantos/pigeon@vX.Y.Z` | `v0.35.0` | — (release line) |
| Relay binary / Homebrew | `.github/workflows/release.yml` → `-ldflags "-X main.version=…"` | Same string as the release **tag name** (with `v`) | `v0.35.0` | Yes |
| npm `@marcelocantos/pigeon` | `web/package.json` `"version"` | **SDK semver** (no `v` prefix); install from git checkout — **not published** to the public npm registry | `0.2.0` | No (independent SDK line) |
| Android AAR (local / checkout) | `android/pigeon/build.gradle.kts` `version = jitpackVersion ?: "…"` | **SDK semver** fallback when `pigeon.jitpackVersion` is unset | `0.6.0` | No (fallback literal) |
| Android AAR (JitPack) | `com.github.marcelocantos:pigeon:<tag>` | Maven coordinate uses the **git tag**; JitPack sets `pigeon.jitpackVersion` from that tag | POM/report `v0.35.0` at the tag build | Tag-driven; differs from `0.6.0` checkout fallback |

**Ahead of latest tag:** when `master` is ahead of the newest tag, `git describe --tags`
reads `v0.35.0-N-g<sha>`. SDK fields above stay at their checkout literals until
explicitly changed; the relay / Go release line advances on the next annotated
`vX.Y.Z` tag only.

**Consumer resolution:** use the git tag (or Go pseudo-version from it) for the relay
binary and Go module; use `web/package.json` / Gradle `version` only for SDK semver
inside those trees. Do not infer SDK semver from the release tag without this table.

---

## Interaction Surface Catalogue

*Snapshot as of v0.35.0.*

### Relay API (the binary's external interface)

| Route | Protocol | Response |
|-------|----------|----------|
| `GET /health` | HTTP/3 + HTTPS | `{"status":"ok"}` (liveness only) |
| `GET /status` | HTTP/3 + HTTPS | JSON process info: `service`, `status`, `version`, `commit?`, `started_at`, `uptime_sec` |
| `GET /pigeon` | WebTransport (QUIC) | Single entry point; role (register / listen / connect) is set by the greeting on the primary stream |

Supports both reliable streams (via `Send`/`Recv`) and unreliable datagrams (via `SendDatagram`/`RecvDatagram`).
Relay bridges additional streams opened by either side (for channel API).

Constraints: multiple clients may connect to the same instance ID; the relay
maintains independent bridges for each. Stream/datagram traffic is fanned
out per client.
Teardown drains (🎯T73.13): when one side's primary stream ends, the relay
FINs the other side's primary stream after the last forwarded frame and
closes both connections only once both peers have closed theirs, or one has
and the relay has read the other's primary stream to its end, or 2 s after
the first end. A graceful close record therefore reaches the peer.
Max message frame size: 1 MiB.
CORS: `Access-Control-Allow-Origin: *` on `/health` and `/status` (browser Alt-Svc priming / diagnostics).

*Stability: Stable.*

### CLI interface (the `pigeon` binary)

The v1 test helpers `cmd/crypto-peer` and `cmd/pigeon-bridge` (byte pipes over
the plaintext pairing-mode session) are removed (🎯T73.6); the Swift and Kotlin
SDKs now pair and reconnect through the C core against Go peers directly
(🎯T73.7 / 🎯T73.8), and `make journey` covers every SDK (🎯T73.13).


| Flag | Type | Default | Description |
|------|------|---------|-------------|
| `--port` | string | `""` | WebTransport listening port (overrides `PORT` env var) |
| `--quic-port` | string | `""` | Raw QUIC listening port (overrides `QUIC_PORT` env var) |
| `--cert` | string | `""` | TLS certificate file (PEM); generates self-signed if omitted |
| `--key` | string | `""` | TLS private key file (PEM) |
| `--domain` | string | `""` | Domain name for ACME (Let's Encrypt) certificate provisioning |
| `--acme-email` | string | `""` | Contact email for ACME certificate registration |
| `--lan` | string | `""` | LAN listener address for direct connections (e.g. `:0`, `localhost:44333`) |
| `--cert-validity` | int | `365` | Self-signed certificate validity in days (use ≤14 for browser `serverCertificateHashes`) |
| `--cert-out` | string | `""` | Write the generated self-signed certificate (PEM) to this file, for clients to trust explicitly |
| `--cert-san` | string | `""` | Comma-separated extra IP addresses / DNS names for the generated self-signed certificate |
| `--version` | bool | `false` | Print version and exit |
| `--help-agent` | bool | `false` | Print usage + agents-guide.md and exit |

No subcommands: the v0.19 `pair` subcommand (server-minted artifacts) was
removed in v0.21.0, and protocol v2 has no server-minted credentials.

Environment variables: `PORT` (default `443`).

Build-time version injection: `-ldflags "-X main.version=<version> -X github.com/marcelocantos/pigeon.Commit=<sha>"`.

*Stability: Stable.*

### Wire format (protocol v2 session records)

Specified byte for byte in `docs/protocol-v2.md`; every SDK seals and opens
records in the one C core. Streams (section 11): a stream's first frame is
`LE64(stream number) || type || ChaCha20-Poly1305(open body: name length ||
name)`; every later frame is `type || ciphertext || tag`, with the record
counter implicit and the type byte as associated data. A stream ends cleanly
only with a sealed close record; a FIN without one is a truncation error.
The primary stream carries message 1, message 2, the confirm record and the
session close record (section 11.4). Reserved library names
(`0x00 || "pigeon.enumerate"`, `"pigeon.lan"`, `"pigeon.goaway"`) travel
inside the sealed open record.

### Wire format (protocol v2 datagrams)

Each QUIC datagram is `LE64(sequence) || ChaCha20-Poly1305(channel ID ||
message ID || part index || part total || chunk)` with the sequence as nonce
and associated data, checked against a 64-entry replay window (section 12).
Large logical messages are split on send into independently sealed parts; the
receiver **delivers each part as it arrives** with metadata (`msg_id`,
`index`, `total`) — the library does not reassemble (🎯T59). Removed in v2:
the outer `0x00` / `0x40` prefix and the cleartext fragment header, and the
v1 AES-GCM frame `[8-byte sequence][ciphertext][tag]`.

*Stability: Fluid — protocol v2 (🎯T73), breaking, unreleased.*

### Root Go package (`github.com/marcelocantos/pigeon`)

Substantially restructured in v0.21.0, and again for protocol v2 (🎯T73).
The package exposes the multi-channel peer API
(`Register`/`Connect`/`Session`/`Stream`/`Datagram`/`Listener`), all on the C
core's v2 handshake and record layer, and the pairing pipes the `pairing`
package runs the v2 ceremony on.
`PairingArtifact`, `PairingHost`, `CredentialStore`, `IssueCredential`,
`ConnectWithArtifact`, and the old `Register(relayURL, Config)` /
`Connect(relayURL, instanceID, Config)` signatures have been removed from this
package; the artifact/credential surface lives in Swift and Kotlin SDKs only,
or is handled out-of-band.

`crypto.Identity` is a new interface (v0.21.0) providing long-term peer
identity (X25519 ECDH + Ed25519 signing) without exposing private bytes to pigeon.

```go
// --- Multi-channel peer API (new in v0.21) ---

// Identity — long-term peer identity (new in v0.21)
// crypto.Identity interface (in sub-package github.com/marcelocantos/pigeon/crypto)
type Identity interface {
    PublicKey() []byte                                     // X25519 public key (32 bytes)
    InstanceID() string                                    // stable ID derived from public key
    DeriveSharedSecret(peerPub, info []byte) ([]byte, error) // ECDH + HKDF
    ECDH(peerPub []byte) ([]byte, error)                   // raw X25519 for the Noise static key
    Sign(msg []byte) ([]byte, error)                       // Ed25519
}
func NewFileIdentity(path string) (Identity, error)        // file-backed reference implementation

// RegisterArgs / ConnectArgs — protocol v2 reconnect (🎯T73.4, breaking).
// Register and Connect run the Noise_IKpsk2 "session" handshake in the C
// core; there is no pairing mode (pairing runs on a PairingPipe).
type RegisterArgs struct {
    Identity      crypto.Identity    // required: the instance ID derives from it
    // Required. peerInstanceID is InstanceID of the client's authenticated
    // static key (never a wire field); the record must be a responder
    // record for that key.
    Pairing       func(peerInstanceID string) (*crypto.PairingRecord, error)
    Discover      func(clientID string) ([]RouteEntry, error)
    Relay         string
    TLS           *tls.Config
    Token         string
    Datagrams     map[string]uint64  // ≤ 16 channels, names 1..63 bytes; ID 0 reserved
    Streams       []string           // AcceptStream allowlist; empty = any name
    LAN           *LANServer
    WebTransport  bool               // HTTP/3 instead of raw QUIC
}
type ConnectArgs struct {
    Record        *crypto.PairingRecord // required, role initiator; dials Record.PeerInstanceID
    Identity      crypto.Identity       // required; Record.LocalStaticPublic
    Route         string                // 0..128 bytes; sealed in message 1
    Relay         string                // "" ⇒ Record.RelayURL
    TLS           *tls.Config
    Token         string
    Datagrams     map[string]uint64
    Streams       []string
    PreferLAN     bool
    LANTLS        *tls.Config           // nil ⇒ pin the offered certificate hash
    WebTransport  bool                  // HTTP/3 instead of raw QUIC
}
// ConnectArgs.InstanceID is removed (the record names the backend).
const DefaultHandshakeDeadline = 10 * time.Second // backend: from message 1's first byte
const MaxRouteLen, MaxStreamNameLen = 128, 64
var ErrHandshake, ErrUnknownPeer, ErrStreamTruncated, ErrStreamReset,
    ErrSessionAborted, ErrStreamName error
// How a session ended (Session.Err, 🎯T73.13): the peer's verified close
// record, the connection ending without one, or this side's Close.
var ErrPeerClosed, ErrSessionLost, ErrSessionClosed error

// Listener — backend-side acceptor; yields one Session per paired client,
// only after its confirm record verified. A failed handshake is returned
// from Accept as an error (ErrHandshake / ErrUnknownPeer) and frees its
// listen-pool slot.
type Listener struct { /* unexported fields */ }
func Register(ctx context.Context, args *RegisterArgs) (*Listener, string, error)
func (l *Listener) ID() string
func (l *Listener) Accept(ctx context.Context) (*Session, error)
func (l *Listener) ParkedListenCount() int
func (l *Listener) Close() error

// Connect — client-side; returns one Session to the paired backend
func Connect(ctx context.Context, args *ConnectArgs) (*Session, error)

// Session — one end-to-end encrypted peer ↔ peer association
type Session struct { /* unexported fields */ }
func (s *Session) PeerID() string // InstanceID of the authenticated peer key
func (s *Session) Route() string
func (s *Session) OpenStream(ctx context.Context, name string) (*Stream, error) // name: 1..64 bytes UTF-8, no 0x00
func (s *Session) AcceptStream(ctx context.Context, name string) (*Stream, error)
func (s *Session) Datagram(name string) *Datagram
func (s *Session) SetMaxDatagramPayload(n int) error
func (s *Session) Enumerate(ctx context.Context) ([]RouteEntry, error)
func (s *Session) LANReady() <-chan struct{}
func (s *Session) UsingLAN() bool
func (s *Session) GoAway() error // drain; signalled as a sealed library stream
func (s *Session) Done() <-chan struct{} // closed when the session ends
func (s *Session) Err() error            // nil while live; then ErrPeerClosed / ErrSessionLost / ErrSessionAborted-wrapping / ErrSessionClosed
func (s *Session) Close() error  // sealed close record; waits ≤ 1 s (closing first: for the peer's answer; answering: for the relay to close the connection); then closes the QUIC connection
// On the peer's close record a Session answers with its own close record
// (the connection stays up until Close), so the closing side's wait is
// one round trip against a Go peer.
// Removed (🎯T73.4): Session.Primary() and Stream.UnderlyingPairingRWC()
// (the plaintext pairing-mode session).

// Stream — reliable, ordered named channel on the v2 record layer
// Close / CloseWrite = sealed close record + QUIC STREAM FIN; the peer's
// Recv returns io.EOF only after the close record (a bare FIN is
// ErrStreamTruncated). Reset = QUIC RESET_STREAM + STOP_SENDING
// (ErrStreamReset). A Recv cancelled by its ctx keeps its read in place
// for the next Recv; Recv calls on one stream are serialised (F11).
// Unmatched incoming names park for DefaultStreamRendezvous (2s),
// at most DefaultMaxBufferedStreams (1) per name, then reset.
type Stream struct { /* unexported fields */ }
func (s *Stream) Name() string
func (s *Stream) Send(msg []byte) error
func (s *Stream) Recv(ctx context.Context) ([]byte, error)
func (s *Stream) CloseWrite() error
func (s *Stream) Reset() error
func (s *Stream) Close() error // same as CloseWrite (FIN)

// Datagram — unreliable, pre-declared channel; parts delivered as they arrive
type Datagram struct { /* unexported fields */ }
func (d *Datagram) Send(payload []byte) error
func (d *Datagram) Recv(ctx context.Context) (DatagramPart, error)
func (d *Datagram) Name() string
type DatagramPart struct { MsgID uint32; Index, Total uint16; Payload []byte }
func IsStreamReset(err error) bool

// --- Pairing pipes (protocol v2 pairing, 🎯T73.5) ---
// The bridged primary stream of a pairing connection: framed bytes, no
// arrival marker, no Session. The pairing package runs the v2 handshake
// over it in the C core.
type PairingListenArgs struct { Relay string; TLS *tls.Config; Token string; WebTransport bool
    Admit func(challenge, message1 []byte) bool } // required: connect admission (🎯T97.7)
type PairingListener struct { /* unexported fields */ }
func ListenPairing(ctx context.Context, args *PairingListenArgs) (*PairingListener, error) // relay-assigned P
func (l *PairingListener) InstanceID() string
func (l *PairingListener) Accept(ctx context.Context) (*PairingPipe, error) // returns at message 1's first byte
func (l *PairingListener) Close() error
type PairingDialArgs struct { Relay, InstanceID string; TLS *tls.Config; Token string; WebTransport bool }
func DialPairing(ctx context.Context, args *PairingDialArgs) (*PairingPipe, error)
func (p *PairingPipe) AdmitChallenge() []byte // the relay's R; message 1's payload (🎯T97.7)
type PairingPipe struct { /* unexported fields */ }
func (p *PairingPipe) ReadFrame() ([]byte, error) // refuses > MaxMessageSize before allocating
func (p *PairingPipe) WriteFrame(data []byte) error
func (p *PairingPipe) CloseWrite() error
func (p *PairingPipe) SetDeadline(t time.Time) error
func (p *PairingPipe) Close() error // application error 0x0
func (p *PairingPipe) Abort() error // application error 0x1 (v2 abort)
var ErrPairingPipeClosed error

// --- Relay connection config ---

// Config — relay connection config for WakeRelay (and the dials internally)
type Config struct {
    Token        string
    InstanceID   string
    TLS          *tls.Config
    WebTransport bool
    QUICPort     string
    LANServer    *LANServer
    LAN          bool
    LANTLS       *tls.Config
}

func WakeRelay(ctx context.Context, relayURL string, c Config) error // no-op for a loopback relay (🎯T73.13)
// Relay and LAN dials to a loopback address bind their UDP socket to that
// address, not the wildcard (internal/quicdial, 🎯T73.13).
// The legacy DialRelayAcceptor / DialRelayInitiator / Conn path (with
// Conn.SetChannel / SetDatagramChannel / SetPairingRecord on the v1
// crypto.Channel and PairingRecordV1) no longer exists.

// LANServer — LAN listener for direct-connect upgrade
type LANServer struct { /* unexported fields */ }
func NewLANServer(addr string, tlsConfig *tls.Config) (*LANServer, error)
func (s *LANServer) Addr() string
func (s *LANServer) CertHash() []byte
func (s *LANServer) Close() error

// Server library — WebTransport (browsers)
type WebTransportServer struct { /* unexported fields */ }
func NewWebTransportServer(addr string, tlsConfig *tls.Config, auth Auth) (*WebTransportServer, error)
func NewWebTransportServerWithHub(addr string, tlsConfig *tls.Config, auth Auth, h *hub) (*WebTransportServer, error)
func (s *WebTransportServer) SetLimits(l RelayLimits) // shared hub: applies to a QUICServer on it too
func (s *WebTransportServer) ListenAndServe() error
func (s *WebTransportServer) Serve(conn net.PacketConn) error
func (s *WebTransportServer) Close() error
func (s *WebTransportServer) Addr() net.Addr
func (s *WebTransportServer) Hub() *hub

// Server library — raw QUIC (native clients)
type QUICServer struct { /* unexported fields */ }
func NewQUICServer(addr string, tlsConfig *tls.Config, auth Auth, h *hub) *QUICServer
func (s *QUICServer) ListenAndServe(tlsConfig *tls.Config) error
func (s *QUICServer) ServeWithTLS(conn net.PacketConn, tlsConfig *tls.Config) error
func (s *QUICServer) Close() error
func (s *QUICServer) Addr() net.Addr

// Relay resource limits (🎯T72.5); a zero field takes its default
type RelayLimits struct {
    GreetingTimeout, FirstMessageTimeout, AdmitTimeout time.Duration
    MaxGreetingSize, MaxHandshaking, MaxPerSource, MaxInstances int
    MaxListens, MaxListensPerInstance, MaxWaiters, MaxWaitersPerInstance, MaxBridges int
}
func DefaultRelayLimits() RelayLimits
```

*Stability: The new multi-channel peer API (Register/Connect/Listener/Session/Stream/
Datagram/RegisterArgs/ConnectArgs) is Fluid — new in v0.21.0 and actively evolving
as T34 folds more of the Go peer library onto the C library; protocol v2 (🎯T73) is
breaking and unreleased. Config is Needs Review. WebTransportServer, QUICServer,
LANServer, and WakeRelay are Stable; RelayLimits and SetLimits are new (🎯T72.5) and Fluid.*

### `crypto/` Go package

Protocol v2 (🎯T73.6, breaking, unreleased): Go has no handshake and no AEAD
of its own; both run in the C core through `cwire`, behind `pigeon.Session`.
`crypto` keeps the long-term identity, instance IDs, the v2 stored record and
the relay-auth KDF.

```go
// Identity — long-term X25519 static key (identity.go)
type Identity interface {
    PublicKey() []byte
    InstanceID() string
    DeriveSharedSecret(peerPub, info []byte) ([]byte, error) // relay ownership proof
    ECDH(peerPub []byte) ([]byte, error)  // the Noise static-key DH; the key never leaves the identity
    Sign(msg []byte) ([]byte, error)
}
func NewFileIdentity(path string) (Identity, error)
func InstanceIDFromPublicKey(pub []byte) string

// Relay-auth KDF: X25519 + HKDF-SHA256 (docs/protocol-v2.md section 5.3)
func DeriveSessionKey(priv *ecdh.PrivateKey, peerPub *ecdh.PublicKey, info []byte) ([]byte, error)

// PairingRecord — protocol v2 stored pairing record (🎯T73.5,
// docs/protocol-v2.md section 9). No private key; Marshal is the "PGR"
// version 2 binary layout.
type Role byte
const (
    RoleInitiator Role = 0x01
    RoleResponder Role = 0x02
)
type PairingRecord struct {
    Role              Role
    LocalStaticPublic []byte // 32
    PeerStaticPublic  []byte // 32, authenticated by the handshake
    PeerInstanceID    string // InstanceIDFromPublicKey(PeerStaticPublic), checked on load
    PairingSecret     []byte // 32, the session psk
    RelayURL          string
}
func (*PairingRecord) Marshal() ([]byte, error)
func UnmarshalPairingRecord(data, localStaticPublic []byte) (*PairingRecord, error)
var ErrInvalidPairingRecord error
```

Removed (🎯T73.6): `Channel`, `NewChannel`, `NewDatagramChannel`,
`NewSymmetricChannel`, `ChannelMode` / `ModeStrict` / `ModeDatagrams`,
`Channel.Encrypt` / `Decrypt` / `SetMode` (the Go AES-256-GCM channel);
`PairingRecordV1`, `NewPairingRecordV1`, `PairingRecordV1.DeriveChannel` /
`Marshal`, `UnmarshalPairingRecordV1`; `SessionSaltLen`, `SessionSaltAck`,
`GenerateSessionSalt`; `DeriveConfirmationCode` (v2 codes come from the
handshake hash, `pairing.Ceremony.Code`); `DeriveKeyFromSecret`,
`GenerateNonce`, `GenerateSecret`; `KeyPair`, `GenerateKeyPair`. The Go
cross-language vector generator (`crypto/testvectors_test.go`) went with them,
and its fixture `c/test/vectors.json` was deleted once no SDK read it
(🎯T73.12).

*Stability: Fluid — reshaped for protocol v2 (🎯T73).*

### `protocol/` Go package

```go
// Core types
type State string
type MsgType string
type ActionID string
type GuardID string
type EventID string
type CmdID string
type TriggerKind int
type Trigger struct { Kind TriggerKind; Msg MsgType; Desc string }
type FairnessKind int // WeakFair, StrongFair
type PropertyKind int // Invariant, Liveness, LeadsTo
type VarType string   // VarString, VarInt, VarBool, VarSetString
type ChannelMode int  // ModeStrict, ModeDatagrams

type Protocol struct {
    Name         string
    Actors       []Actor
    Messages     []Message
    Events       []EventDef
    Commands     []CommandDef
    Structs      []StructDef
    Vars         []VarDef
    Guards       []GuardDef
    Operators    []Operator
    AdvActions   []AdvAction
    AdvGuard     string
    Phases       []Phase
    WireConsts   []WireConstant
    Constants    []ConstantDef
    Properties   []Property
    ChannelBound int
    OneShot      bool
}

type Actor struct {
    Name        string
    Initial     State
    Transitions []Transition
    StateIndex  map[State]*StateNode
    Roots       []*StateNode
}

type Transition struct {
    From, To State
    On       Trigger
    Guard    GuardID
    Do       ActionID
    Fairness FairnessKind
    Sends    []Send
    Updates  []VarUpdate
    Emits    []CmdID
}

// Hierarchy
type StateNode struct {
    Name        State
    Parent      *StateNode
    Children    []*StateNode
    Transitions []Transition
}
func (*StateNode) IsLeaf() bool
func (*StateNode) LeafStates() []*StateNode
func (*StateNode) AncestorChain() []*StateNode
func (*Actor) FlattenedTransitions() []Transition

// Supporting types
type EventDef struct { ID EventID; Desc string }
type CommandDef struct { ID CmdID; Desc string }
type StructDef struct { Name string; Fields []StructField; Desc string }
type StructField struct { Name string; Type VarType; Initial, Desc string }
type VarDef struct { Name string; Type VarType; Initial, Desc string }
type WireConstant struct { Name string; Value any; Type, Desc, Group string }
type ConstantDef struct { Name string; Type VarType; Values []string; Desc string }
type Phase struct { Name string; States []State; Vars []VarDef; Structs []StructDef }
type Property struct { Name string; Kind PropertyKind; Expr, FromExpr, ToExpr, Desc string }
type Machine struct { /* unexported fields */ }

// Protocol loading
func LoadYAML(path string) (*Protocol, error)
func ParseYAML(data []byte) (*Protocol, error)
func PairingCeremony() *Protocol

// Protocol validation and export
func (*Protocol) Validate() error
func (*Protocol) ExportGo(w io.Writer, pkgName, funcName string) error
func (*Protocol) ExportSwift(w io.Writer) error
func (*Protocol) ExportTLA(w io.Writer) error
func (*Protocol) ExportTLAPhase(w io.Writer, phase *Phase) error
func (*Protocol) ExportPlantUML(w io.Writer) error
func (*Protocol) ExportPlantUMLActors(w io.Writer, title string, actors []string) error
func (*Protocol) ExportKotlin(w io.Writer) error
func (*Protocol) ExportTypeScript(w io.Writer) error

// Machine runtime
func NewMachine(p *Protocol, actorName string) (*Machine, error)
func (*Machine) RegisterGuard(id GuardID, fn GuardFunc)
func (*Machine) RegisterAction(id ActionID, fn ActionFunc)
func (*Machine) HandleMessage(msg MsgType, ctx any) (State, error)
func (*Machine) HandleEvent(ev EventID) ([]CmdID, error)
func (*Machine) Step(ev EventID) (State, error)
func (*Machine) State() State
```

Removed (🎯T73.13): `protocol/session_gen.go`, a stale generated copy of the
v1 session machine (`protocol.Session()`, `SessionBackendMachine`,
`SessionClientMachine`, the v1 activation states) that no
generator wrote any more; the live session machine is the root package's
`session_gen.go`, generated from `protocol/session.yaml`.

*Stability: `Machine` API is Stable (HandleEvent is the preferred entry point;
HandleMessage/Step retained for backward compatibility). Export functions are
Needs Review — generated output format may evolve. Hierarchy types (StateNode,
FlattenedTransitions) are Needs Review — new in v0.12.0.*

### `qr/` Go package

```go
func Print(w io.Writer, url string)
func LanIP() string
```

*Stability: Stable.*

### `cwire/` Go package (cgo bridge to the C core)

Protocol v2 (🎯T73.4 / 🎯T73.6, breaking, unreleased). Sessions come only from
a handshake: `Connect(*ConnectArgs)` / `Accept(*AcceptArgs)` (the v2 session
handshake; `Accept` takes `Lookup func(peerStatic []byte) (*crypto.PairingRecord, bool)`),
`NewLoopbackSessionPair` / `NewGoSessionPair` (tests), and the pairing
ceremony (`Pairing`). `Session` / `Stream` / `Datagram` are safe for concurrent
use and expose `OpenStream`, `OpenLibraryStream`, `AcceptNextStream`,
`AcceptIncomingStream`, `DeliverLibraryStreams`, `SendDatagram`,
`RecvDatagram`, `SendClose`, `AwaitClose`, `PeerStatic`, `PeerInstanceID`, `Route`. Errors:
`ErrHandshake`, `ErrUnknownPeer`, `ErrStreamTruncated`, `ErrStreamReset`,
`ErrAuthentication`, `ErrProtocol`, `ErrSessionAborted`, `ErrExhausted`,
`ErrStreamName`, `ErrTooLarge`, `ErrClosed`, `ErrSessionLost`.
`GoTransport` gains `ResetStream`; `StreamReleaser` is optional.

Removed: `Channel`, `NewChannel`, `SessionMaterial`, `ExpandKey`,
`DeriveSessionMaterial`, `DeriveSessionChannel`, `GenerateKeypair` / `Keypair`,
`PairingRecordV1`, `PairingResolver`, `RunBackendActivation`,
`BackendActivationResult`, `RunClientActivation`, `ConnectOnTransport`,
`AcceptOnTransport`, the v1 `ConnectArgs` (`PeerInstanceID`, `DeviceID`,
`Record *PairingRecordV1`), and `DeriveConfirmationCode`.

*Stability: Fluid — internal-facing bridge, reshaped for protocol v2.*

### `pairing/` Go package

Protocol v2 pairing (🎯T73.5, breaking, unreleased; docs/protocol-v2.md
section 8). The token is binary base64url-nopad (no JSON); the handshake,
records and code run in the C core via cwire. Records are
`*crypto.PairingRecord` (v2).

```go
const DefaultTokenTTL = 5 * time.Minute
var ErrRejected, ErrTokenExpired, ErrTokenUsed, ErrHandshake, ErrNoCode, ErrDecided, ErrClosed error

type Args struct { Relay string; Identity crypto.Identity; TLS *tls.Config; Token string; TokenTTL time.Duration }
type InitiateArgs struct { Rendezvous string; Identity crypto.Identity; TLS *tls.Config }

type Pairer struct { /* unexported fields */ }
func Register(ctx context.Context, args *Args) (*Pairer, error)
func (p *Pairer) InstanceID() string
func (p *Pairer) Accept(ctx context.Context) (*Ceremony, error) // relay-assigned P + fresh token
func (p *Pairer) Close() error

func Initiate(ctx context.Context, args *InitiateArgs) (*Ceremony, error) // expiry checked before any I/O

type Ceremony struct { Token string /* responder only */; /* unexported fields */ }
func (c *Ceremony) Code(ctx context.Context) (string, error) // exists only after the handshake
func (c *Ceremony) Confirm(ctx context.Context) (*crypto.PairingRecord, error) // ErrNoCode before the code
func (c *Ceremony) Reject(ctx context.Context) error // reject verdict; nothing stored on either side
func (c *Ceremony) Close() error // before a verdict: abort
```

*Stability: Fluid — rewritten for protocol v2 in 🎯T73.5.*

### C client library (`dist/pigeon.h` + `dist/pigeon.c`)

Distributed as an amalgamated single-header/single-source pair. Requires
libsodium for crypto primitives.

**Protocol v2 reconnect (🎯T73.4, breaking, unreleased; `pigeon/connect.h`):**
the Noise_IKpsk2 "session" handshake (`docs/protocol-v2.md` section 10) on the
bridged primary stream: prologue `pigeon/v2` || `session` || InstanceID(responder
static key), psk = the v2 record's pairing secret, the route only inside message
1's encrypted payload, exact message lengths (129..257 / 48) checked before any
DH. The responder finds the record by the initiator's authenticated static key
(`pigeon_pairing_lookup_fn`) and returns a session only after the confirm record
verifies. Step API `pigeon_session_handshake_*` plus `pigeon_session_connect` /
`pigeon_session_accept`; sessions expose `pigeon_session_peer_static`,
`pigeon_session_peer_instance_id` (computed from the key) and
`pigeon_session_route`. New status `PIGEON_ERR_UNKNOWN_PEER`.
`pigeon_listener_init` takes `pigeon_listener_args` (static key + lookup) and
serves `InstanceID(identity)`; `pigeon_register` takes `pigeon_register_args`
(identity required) and `pigeon_connect` takes `pigeon_connect_args` (identity
key pair, v2 record, route). The core has no clock: it arms the
transport's `set_read_deadline` for the handshake (`PIGEON_SESSION_DEADLINE_MS`;
🎯T73.12) and fails with `PIGEON_ERR_TIMEOUT`; the ngtcp2 transport implements
it, so `pigeon_listener_accept` and `pigeon_connect` are bounded. Removed: the v1 `auth_request` / `auth_ok` activation
(`pigeon/activation.h`: `pigeon_encode_auth_*`, `pigeon_decode_auth_*`,
`pigeon_run_backend_activation`, `pigeon_run_client_activation`,
`PIGEON_AUTH_*`), `pigeon_connect_on_transport`, `pigeon_resolve_device_fn`,
`pigeon_v1_pairing_record` with `pigeon_v1_pairing_record_serialize` /
`_deserialize` and `PIGEON_V1_PAIRING_RECORD_SIZE`, and the relay-assigned-ID
(capability) path of `pigeon_register` (relay-assigned IDs are for pairing
only, section 3).

**Pairing-ceremony FSM (🎯T73.5, breaking, unreleased):**
`protocol/pairing.yaml` now describes the v2 pairing (message1, message2,
confirm, verdicts) with actors `responder` / `initiator`:
`pigeon_responder_machine` / `pigeon_initiator_machine`, states
`PIGEON_RESPONDER_*` / `PIGEON_INITIATOR_*` (`pigeon_acceptor_*` is gone).
`pairing_driver_fsm.h` steps them from the v2 driver
(`pigeon_pair_driver_responder_*` / `_initiator_*`,
`pigeon_pair_driver_replay_happy_path`).

**Protocol v2 pairing (🎯T73.5, breaking, unreleased; `pigeon/pairing.h`):**
tokens (`pigeon_pairing_token`, opaque, holds the psk), the Noise_IKpsk2
"pair" handshake on the bridged primary stream, the confirm record, the
confirmation code from the final handshake hash, verdict and close records,
single use and expiry, and the "PGR" version 2 `pigeon_pairing_record`
(no private key). The static key is a `pigeon_noise_static_key` (public key +
DH callback, so an identity store keeps its private key);
`pigeon_noise_initiator_new_with_static` / `_responder_new_with_static` take
it. Removed: the v1 JSON wire driver `pigeon_pair_acceptor` /
`pigeon_pair_initiator`, `pigeon_confirm_fn`, `pigeon_sas_commit` /
`pigeon_sas_commit_verify`, and the hand-rolled JSON and base64 helpers. The
v1 record went with v1 activation (🎯T73.4); `pigeon_derive_confirmation_code`
and `pigeon_pairing_pipe` (with its v1 arrival marker) were removed once Swift
and Kotlin paired through the C core (🎯T73.12).

**Protocol v2 session API (🎯T73.3, breaking, unreleased):**
`pigeon_session` and `pigeon_stream` are now opaque heap objects on the v2
record layer (`docs/protocol-v2.md` sections 7 and 11–14). A session is built
only from a finished Noise handshake (`pigeon_session_new` with a
`pigeon_noise_result`) and runs key confirmation before it exists; streams get
per-stream keys from opener-assigned numbers, carry their name inside the first
sealed record, authenticate record types and close, and report a distinct
truncation error; datagrams carry an explicit sequence checked against a
64-entry replay window, with the channel ID and fragment header inside the
ciphertext. Status codes are `PIGEON_OK` / `PIGEON_ERR_*`, and
`recv_on_stream` may return `PIGEON_TRANSPORT_STREAM_END` for a clean FIN.

**Connection control (🎯T73.12):** `pigeon_transport` gained three optional
trailing callbacks (a zeroed vtable keeps working): `set_read_deadline` (the
core arms the 10 s handshake deadline with it and reports
`PIGEON_ERR_TIMEOUT`), `abort` (called with `PIGEON_ABORT_ERROR_CODE` 0x1 on
every session, session-handshake and pairing abort) and `release_stream`
(`pigeon_stream_free` now releases its handle, so on a transport with that
hook streams must be freed before the transport is freed). 🎯T97.11 added two
more optional trailing callbacks and one return value: `set_read_cap` (a
second bound on blocked reads, which the pairing responder arms at the token's
expiry), `discard_datagrams` (the responder calls it once the confirm record
verifies, so datagrams that arrived earlier are dropped) and
`PIGEON_TRANSPORT_FRAME_TOO_LARGE` from `recv_on_stream` (a length prefix over
1 MiB aborts an established session). 🎯T97.13 added the QUIC idle timeout to
the ngtcp2 transport (`pigeon_ngtcp2_config.idle_timeout_ms`, default 60 s)
and 🎯T97.14 made a per-channel datagram receive leave other channels'
datagrams for their own receivers (`PIGEON_ERR_WRONG_CHANNEL`, -2, is gone:
nothing returns it).
`pigeon_stream_reset` no longer waits for a sender blocked in the transport.
Fuzzing builds (`c/fuzz/`, `make fuzz`) define
`PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG`, an identity AEAD that accepts any tag; it
refuses to compile without `FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION`, no
shipped build defines it (`scripts/check-fuzz-flag.sh`), and the default-build
test `record: tags are verified` fails if it is on.

Removed from the public headers (`c/include`, `dist/pigeon.h`,
`Sources/CPigeon/include`), because they take raw keys or allow a plaintext
session (🎯T73 decision 7): `pigeon_channel`, `pigeon_channel_mode`,
`pigeon_channel_init`, `pigeon_channel_init_symmetric`,
`pigeon_channel_encrypt`, `pigeon_channel_decrypt`,
`pigeon_derive_session_key`, `pigeon_diversify_key`, `pigeon_ctx`,
`pigeon_init`, `pigeon_send`, `pigeon_recv`, `pigeon_send_datagram`,
`pigeon_recv_datagram`, `pigeon_encode_datagram`, `pigeon_decode_datagram`,
`pigeon_session_init`, `pigeon_session_primary`, `pigeon_stream_bind_aead`,
`pigeon_session_close(void)` (now `pigeon_session_free`; `pigeon_session_close`
is the graceful primary close), and `pigeon_loopback_accept_with_header`. The
internal v1 AEAD (`c/src/v1_internal.h`, `c/src/v1.c`, the AES-256-GCM
channel and raw-key session-key derivation in `crypto.c`) and the legacy
`send_stream` / `recv_stream` transport callbacks were deleted once nothing
referenced them (🎯T73.12). The in-memory
`pigeon_test_session_pair` (loopback.h) is the test-only way to get a session
pair without a relay; it now runs the real session handshake on two minted
records.

**Multi-channel wire helpers (T32):**
`pigeon_uvarint_encode` and `pigeon_uvarint_decode`, and the generated relay
greeting codec (`pigeon_wire_relay_greeting_*`). Removed (🎯T73.13): the v1
stream-header and datagram-plaintext codecs (`pigeon_wire_stream_header_*`,
`pigeon_wire_datagram_plaintext_*`, `PIGEON_MAX_STREAM_HEADER`) in every SDK
(Go `EncodeStreamHeader` / `DecodeStreamHeader` / `EncodeDatagramPlaintext` /
`DecodeDatagramPlaintext`, `cwire.EncodeStreamHeader` / `DecodeStreamHeader`,
Swift `PigeonWire.encodeStreamHeader` / `decodeStreamHeader`, Kotlin
`PigeonNative.encodeStreamHeader`, TS `wireGen.ts`), and the v1 session wire
constants (outer datagram type bytes `DgConnWhole`…`DgChanFragment`,
`ChanIdSize`, the `Frame*` stream-plaintext type bytes, the stream/datagram
key-derivation suffixes and `ChannelIdHashMultiplier`). v2 carries stream
names and channel IDs only inside sealed records (docs/protocol-v2.md
sections 11.5, 12.3).

```c
// Build-time knob
#define PIGEON_MAX_MSG 1048576

// Crypto types
typedef struct { uint8_t private_key[32]; uint8_t public_key[32]; } pigeon_keypair;

// Transport abstraction
typedef struct pigeon_stream_handle pigeon_stream_handle;  // opaque
typedef struct {
    void *userdata;
    int (*send_datagram)(void *userdata, const uint8_t *data, size_t len);
    int (*recv_datagram)(void *userdata, uint8_t *buf, size_t buf_len, size_t *out_len);
    int (*open_stream)(void *userdata, pigeon_stream_handle **out_handle);
    int (*accept_stream)(void *userdata, pigeon_stream_handle **out_handle);
    int (*send_on_stream)(void *userdata, pigeon_stream_handle *handle, const uint8_t *data, size_t len);
    // 0, PIGEON_TRANSPORT_STREAM_END (clean FIN at a message boundary),
    // PIGEON_TRANSPORT_TIMEOUT (read deadline passed),
    // PIGEON_TRANSPORT_FRAME_TOO_LARGE (length prefix over 1 MiB: the core
    // aborts the session), or -1
    int (*recv_on_stream)(void *userdata, pigeon_stream_handle *handle, uint8_t *buf, size_t buf_len, size_t *out_len);
    int (*close_stream)(void *userdata, pigeon_stream_handle *handle);
    int (*reset_stream)(void *userdata, pigeon_stream_handle *handle);
    // Optional connection control (🎯T73.12); NULL = unsupported.
    int  (*set_read_deadline)(void *userdata, uint32_t timeout_ms, unsigned flags); // 0 clears
    void (*abort)(void *userdata, uint64_t app_error_code);   // core calls it with 0x1 on every abort
    void (*release_stream)(void *userdata, pigeon_stream_handle *handle); // pigeon_stream_free calls it
    int  (*set_read_cap)(void *userdata, uint32_t timeout_ms);            // 2nd read bound, 0 clears (pairing expiry, 🎯T97.11)
    void (*discard_datagrams)(void *userdata);                            // responder, once the confirm record verifies (🎯T97.11)
} pigeon_transport;
#define PIGEON_TRANSPORT_STREAM_END 1
#define PIGEON_TRANSPORT_TIMEOUT 2
#define PIGEON_TRANSPORT_FRAME_TOO_LARGE 3
#define PIGEON_TRANSPORT_DEADLINE_FROM_FIRST_BYTE 0x1u
#define PIGEON_ABORT_ERROR_CODE 0x1

// Status codes
#define PIGEON_OK 0
#define PIGEON_ERR (-1)
// -2 was PIGEON_ERR_WRONG_CHANNEL: removed (🎯T97.14), a receive no longer consumes another channel's datagram
#define PIGEON_ERR_EOF (-3)        // verified close record
#define PIGEON_ERR_TRUNCATED (-4)  // FIN without close record
#define PIGEON_ERR_RESET (-5)
#define PIGEON_ERR_AUTH (-6)       // aborts the session
#define PIGEON_ERR_PROTOCOL (-7)   // aborts the session
#define PIGEON_ERR_EXHAUSTED (-8)
#define PIGEON_ERR_ABORTED (-9)
#define PIGEON_ERR_NAME (-10)
#define PIGEON_ERR_TOO_LARGE (-11)
#define PIGEON_ERR_HANDSHAKE (-12)
#define PIGEON_ERR_SESSION_LOST (-13)
#define PIGEON_ERR_REJECTED (-14)       // pairing verdict reject
#define PIGEON_ERR_TOKEN_EXPIRED (-15)
#define PIGEON_ERR_TOKEN_USED (-16)
#define PIGEON_ERR_MALFORMED (-17)      // bad token or stored record
#define PIGEON_ERR_STATE (-18)          // call out of order
#define PIGEON_ERR_UNKNOWN_PEER (-19)   // session handshake: no record for the initiator's key
#define PIGEON_ERR_TIMEOUT (-20)        // handshake deadline passed (🎯T73.12)
#define PIGEON_ERR_ADMISSION_ENDED (-21) // listener: the register control stream ended; no more connects can be admitted (🎯T97.16)

// v2 session types (🎯T73.3)
#define PIGEON_MAX_DATAGRAM_CHANNELS 16
#define PIGEON_MAX_NAME_LEN 64           // datagram channel names, including the NUL
#define PIGEON_MAX_STREAM_NAME_LEN 64    // stream names, bytes of UTF-8
#define PIGEON_MAX_RECORD_PLAINTEXT (PIGEON_MAX_MSG - 17)
typedef struct { char name[PIGEON_MAX_NAME_LEN]; uint64_t channel_id; } pigeon_dgchannel_def;
typedef struct pigeon_session pigeon_session;   // opaque
typedef struct pigeon_stream pigeon_stream;     // opaque
typedef struct { pigeon_session *session; uint64_t channel_id; char name[PIGEON_MAX_NAME_LEN]; } pigeon_datagram;
typedef struct { uint32_t msg_id; uint16_t index; uint16_t total; } pigeon_datagram_part;
typedef struct {
    struct pigeon_noise_result *handshake;
    const pigeon_transport *transport;
    pigeon_stream_handle *primary;
    const pigeon_dgchannel_def *datagrams;
    size_t datagram_count;
} pigeon_session_args;

// Callback types (unchanged)
typedef bool (*pigeon_guard_fn)(void *ctx);
typedef int  (*pigeon_action_fn)(void *ctx);
typedef void (*pigeon_change_fn)(const char *var_name, void *ctx);

// Generated state machines (pairing ceremony — responder/initiator roles)
typedef struct { pigeon_responder_state state; /* vars */ pigeon_action_fn actions[PIGEON_ACTION_COUNT]; pigeon_change_fn on_change; void *userdata; } pigeon_responder_machine;
typedef struct { pigeon_initiator_state state; /* vars */ pigeon_action_fn actions[PIGEON_ACTION_COUNT]; pigeon_change_fn on_change; void *userdata; } pigeon_initiator_machine;

// Crypto API
int  pigeon_generate_keypair(pigeon_keypair *kp);
int  pigeon_frame_message(const uint8_t *payload, size_t len, uint8_t *buf, size_t buf_len);
uint32_t pigeon_read_frame_length(const uint8_t *buf);

// Wire helpers
#define PIGEON_MAX_VARINT_LEN 10
int pigeon_uvarint_encode(uint64_t v, uint8_t *buf, size_t buf_len);
int pigeon_uvarint_decode(const uint8_t *buf, size_t buf_len, uint64_t *out);

// v2 session API (🎯T73.3)
int  pigeon_session_new(const pigeon_session_args *args, pigeon_session **out);
int  pigeon_session_close(pigeon_session *s);          // primary close record + FIN
int  pigeon_session_await_close(pigeon_session *s);
void pigeon_session_free(pigeon_session *s);
bool pigeon_session_aborted(const pigeon_session *s);
uint64_t pigeon_session_datagrams_dropped(const pigeon_session *s);
int  pigeon_session_set_max_datagram_payload(pigeon_session *s, size_t max);
int  pigeon_session_open_stream(pigeon_session *s, const char *name, pigeon_stream **out_stream);
int  pigeon_session_accept_incoming_stream(pigeon_session *s, const char *name, pigeon_stream **out_stream);
int  pigeon_session_accept_next_stream(pigeon_session *s, pigeon_stream **out_stream);
const char *pigeon_stream_name(const pigeon_stream *st);
int  pigeon_stream_send(pigeon_stream *st, const uint8_t *msg, size_t msg_len);
int  pigeon_stream_recv(pigeon_stream *st, uint8_t *buf, size_t buf_len);
int  pigeon_stream_close_write(pigeon_stream *st);
int  pigeon_stream_close(pigeon_stream *st);
int  pigeon_stream_reset(pigeon_stream *st);
void pigeon_stream_free(pigeon_stream *st);
int  pigeon_session_get_datagram(pigeon_session *s, const char *name, pigeon_datagram *out);
int  pigeon_datagram_send(pigeon_datagram *d, const uint8_t *payload, size_t payload_len);
int  pigeon_datagram_recv(pigeon_datagram *d, uint8_t *buf, size_t buf_len, pigeon_datagram_part *part);
int  pigeon_session_peer_static(const pigeon_session *s, uint8_t out[32]);
const char *pigeon_session_peer_instance_id(const pigeon_session *s);   // InstanceID(peer static)
const char *pigeon_session_route(const pigeon_session *s);

// Pairing ceremony FSM (generated from protocol/pairing.yaml)
void pigeon_responder_machine_init(pigeon_responder_machine *m);
int  pigeon_responder_handle_message(pigeon_responder_machine *m, pairing_ceremony_msg_type msg);
int  pigeon_responder_step(pigeon_responder_machine *m, pairing_ceremony_event_id event);
void pigeon_initiator_machine_init(pigeon_initiator_machine *m);
int  pigeon_initiator_handle_message(pigeon_initiator_machine *m, pairing_ceremony_msg_type msg);
int  pigeon_initiator_step(pigeon_initiator_machine *m, pairing_ceremony_event_id event);

// Noise static key held by an identity store (noise.h, 🎯T73.5)
typedef int (*pigeon_noise_dh_fn)(void *userdata, const uint8_t peer_public[32], uint8_t out[32]);
typedef struct { uint8_t public_key[32]; pigeon_noise_dh_fn dh; void *userdata; } pigeon_noise_static_key;
int pigeon_noise_initiator_new_with_static(pigeon_noise_handshake **out, const pigeon_noise_static_key *s,
                                           const uint8_t responder_static_public[32],
                                           const uint8_t *prologue, size_t prologue_len);
int pigeon_noise_responder_new_with_static(pigeon_noise_handshake **out, const pigeon_noise_static_key *s,
                                           const uint8_t *prologue, size_t prologue_len);

// Protocol v2 pairing (pairing.h, 🎯T73.5; docs/protocol-v2.md section 8)
#define PIGEON_PAIRING_TOKEN_MAX_LEN 394
#define PIGEON_PAIRING_TOKEN_TEXT_CAP 527   // base64url-nopad + NUL
#define PIGEON_PAIRING_CODE_LEN 6
#define PIGEON_PAIRING_DEADLINE_MS 10000    // enforced by the transport
#define PIGEON_PAIRING_RECORD_MAX_LEN 379
typedef struct pigeon_pairing_token pigeon_pairing_token;   // opaque; holds the psk
typedef struct { const uint8_t *responder_static_public; const char *relay_instance_id;
                 const char *relay_url; uint64_t expiry; } pigeon_pairing_token_args;
int  pigeon_pairing_token_new(const pigeon_pairing_token_args *args, pigeon_pairing_token **out);
int  pigeon_pairing_token_decode(const uint8_t *in, size_t in_len, pigeon_pairing_token **out);
int  pigeon_pairing_token_decode_text(const char *text, size_t text_len, pigeon_pairing_token **out);
int  pigeon_pairing_token_encode(const pigeon_pairing_token *t, uint8_t *out, size_t cap, size_t *out_len);
int  pigeon_pairing_token_encode_text(const pigeon_pairing_token *t, char *out, size_t cap);
uint64_t pigeon_pairing_token_expiry(const pigeon_pairing_token *t);
bool pigeon_pairing_token_expired(const pigeon_pairing_token *t, uint64_t now);
bool pigeon_pairing_token_used(const pigeon_pairing_token *t);
const char *pigeon_pairing_token_relay_instance_id(const pigeon_pairing_token *t);
const char *pigeon_pairing_token_relay_url(const pigeon_pairing_token *t);
int  pigeon_pairing_token_responder_static(const pigeon_pairing_token *t, uint8_t out[32]);
void pigeon_pairing_token_free(pigeon_pairing_token *t);
typedef struct { uint8_t role; uint8_t local_static_public[32]; uint8_t peer_static_public[32];
                 char peer_instance_id[23]; uint8_t pairing_secret[32]; char relay_url[256];
} pigeon_pairing_record;   // v2, "PGR" version 2
int  pigeon_pairing_record_encode(const pigeon_pairing_record *r, uint8_t *out, size_t cap, size_t *out_len);
int  pigeon_pairing_record_decode(const uint8_t *in, size_t in_len, const uint8_t local_static_public[32],
                                  pigeon_pairing_record *out);
void pigeon_pairing_record_wipe(pigeon_pairing_record *r);
void pigeon_noise_static_key_from_keypair(pigeon_noise_static_key *out, const pigeon_keypair *kp);
typedef struct pigeon_pairing pigeon_pairing;   // opaque
typedef struct { pigeon_pairing_token *token; const pigeon_noise_static_key *identity;
                 const pigeon_transport *transport; pigeon_stream_handle *primary;
                 const uint8_t *challenge; } pigeon_pairing_args;   // challenge: initiator, 🎯T97.7
int  pigeon_pairing_initiator_new(const pigeon_pairing_args *args, pigeon_pairing **out);
int  pigeon_pairing_responder_new(const pigeon_pairing_args *args, pigeon_pairing **out);
int  pigeon_pairing_write_message1(pigeon_pairing *p);   // initiator
int  pigeon_pairing_read_message1(pigeon_pairing *p);    // responder (writes message 2)
int  pigeon_pairing_read_message2(pigeon_pairing *p);    // initiator (sends confirm)
int  pigeon_pairing_read_confirm(pigeon_pairing *p);     // responder (consumes the psk)
int  pigeon_pairing_handshake(pigeon_pairing *p);        // the side's two steps
int  pigeon_pairing_code(const pigeon_pairing *p, char out[7]);  // PIGEON_ERR_STATE before the handshake
int  pigeon_pairing_peer_static(const pigeon_pairing *p, uint8_t out[32]);
int  pigeon_pairing_send_verdict(pigeon_pairing *p, bool accept);
int  pigeon_pairing_read_verdict(pigeon_pairing *p);
int  pigeon_pairing_close(pigeon_pairing *p);
int  pigeon_pairing_await_close(pigeon_pairing *p);
int  pigeon_pairing_finish(pigeon_pairing *p, bool accept, pigeon_pairing_record *out);
int  pigeon_pairing_get_record(const pigeon_pairing *p, pigeon_pairing_record *out);
bool pigeon_pairing_aborted(const pigeon_pairing *p);
void pigeon_pairing_free(pigeon_pairing *p);
typedef struct { pigeon_pairing_token *token; const pigeon_noise_static_key *identity; } pigeon_pairing_admit_args;
int  pigeon_pairing_admit_check(void *admit_args, const uint8_t challenge[32],
                                const uint8_t *message1, size_t message1_len);   // 🎯T97.7

// Protocol v2 reconnect (connect.h, 🎯T73.4; docs/protocol-v2.md section 10)
#define PIGEON_SESSION_ROUTE_MAX 128
#define PIGEON_SESSION_DEADLINE_MS 10000    // enforced by the transport
typedef int (*pigeon_pairing_lookup_fn)(void *userdata, const uint8_t peer_static_public[32],
                                        pigeon_pairing_record *out_record);
typedef struct {
    const pigeon_noise_static_key *identity;
    const pigeon_pairing_record *record; const char *route;        // initiator
    const uint8_t *challenge;                                      // initiator: the relay's R (🎯T97.7)
    pigeon_pairing_lookup_fn lookup; void *lookup_userdata;        // responder
    const pigeon_transport *transport; pigeon_stream_handle *primary;
    const pigeon_dgchannel_def *datagrams; size_t datagram_count;
} pigeon_session_handshake_args;
typedef struct pigeon_session_handshake pigeon_session_handshake;   // opaque
int  pigeon_session_handshake_initiator_new(const pigeon_session_handshake_args *a, pigeon_session_handshake **out);
int  pigeon_session_handshake_responder_new(const pigeon_session_handshake_args *a, pigeon_session_handshake **out);
int  pigeon_session_handshake_write_message1(pigeon_session_handshake *hs);   // initiator
int  pigeon_session_handshake_read_message1(pigeon_session_handshake *hs);    // responder (writes message 2)
int  pigeon_session_handshake_read_message2(pigeon_session_handshake *hs, pigeon_session **out); // sends confirm
int  pigeon_session_handshake_read_confirm(pigeon_session_handshake *hs, pigeon_session **out);  // key confirmation
void pigeon_session_handshake_free(pigeon_session_handshake *hs);
int  pigeon_session_connect(const pigeon_session_handshake_args *a, pigeon_session **out);
int  pigeon_session_accept(const pigeon_session_handshake_args *a, pigeon_session **out);

// Connect admission (🎯T97.7; docs/protocol-v2.md section 5.5)
#define PIGEON_ADMIT_CHALLENGE_LEN 32
#define PIGEON_ADMIT_VERDICT_LEN 9
typedef int (*pigeon_admit_fn)(void *userdata, const uint8_t challenge[32],
                               const uint8_t *message1, size_t message1_len);
typedef struct { const pigeon_noise_static_key *identity; pigeon_pairing_lookup_fn lookup;
                 void *lookup_userdata; } pigeon_session_admit_args;
int  pigeon_session_admit_check(void *admit_args, const uint8_t challenge[32],
                                const uint8_t *message1, size_t message1_len);
int  pigeon_admission_serve(const pigeon_transport *t, pigeon_stream_handle *control,
                            pigeon_admit_fn check, void *userdata);
const uint8_t *pigeon_ngtcp2_transport_admit_challenge(const pigeon_ngtcp2_transport *t);

typedef struct pigeon_listener pigeon_listener;   // opaque
typedef int (*pigeon_listen_dialer)(void *userdata, pigeon_transport *out_transport,
                                    pigeon_stream_handle **out_primary, void **out_owner);
typedef struct {
    const pigeon_transport *control; pigeon_stream_handle *control_primary; // admission thread
    const pigeon_noise_static_key *identity;
    pigeon_listen_dialer dial_listen; void *dial_userdata;
    pigeon_listen_owner_fn owner_close, owner_free;
    pigeon_pairing_lookup_fn lookup; void *lookup_userdata;
    const pigeon_dgchannel_def *datagrams; size_t datagram_count;
} pigeon_listener_args;
int  pigeon_listener_init(const pigeon_listener_args *args, pigeon_listener **out);
const char *pigeon_listener_instance_id(const pigeon_listener *l);   // InstanceID(identity)
int  pigeon_listener_accept(pigeon_listener *l, pigeon_session **out_session);
void pigeon_listener_close(pigeon_listener *l);

// ngtcp2 conveniences (listener_ngtcp2.c)
// 🎯T72.2: relay certificate checks; the zero value verifies.
typedef struct { const char *ca_file, *ca_pem; bool insecure_skip_verify; } pigeon_tls_config;
typedef struct { const char *relay_host, *relay_port, *instance_id; const pigeon_keypair *identity;
                 const char *token; pigeon_tls_config tls; pigeon_pairing_lookup_fn lookup;
                 void *lookup_userdata; const pigeon_dgchannel_def *datagrams;
                 size_t datagram_count; } pigeon_register_args;
int  pigeon_register(const pigeon_register_args *a, pigeon_listener **out, char *out_id, size_t cap);
typedef struct pigeon_connection pigeon_connection;   // opaque
typedef struct { const char *relay_host, *relay_port, *token; const pigeon_keypair *identity;
                 const pigeon_pairing_record *record; const char *route; pigeon_tls_config tls;
                 const pigeon_dgchannel_def *datagrams; size_t datagram_count; } pigeon_connect_args;
int  pigeon_connect(const pigeon_connect_args *a, pigeon_connection **out);
pigeon_session *pigeon_connect_session(pigeon_connection *c);
void pigeon_connect_close(pigeon_connection *c);
```

*Stability: Fluid — substantially extended in v0.21.0 (multi-channel session API,
wire helpers, PairingRecord serialisation, FSM restructuring). The v1 C pairing
wire driver of v0.22.0 is replaced by the v2 pairing (🎯T73.5), Fluid until the
rest of 🎯T73 lands.
The v2 session API (🎯T73.3) replaced the raw-key `pigeon_channel_*` primitives
and the plaintext session mode; it is Fluid until the rest of 🎯T73 lands. No project-version macros yet
(only protocol-version `PIGEON_PR_VERSION`).*

### C QUIC transport (`c/`, ngtcp2 backend)

Native QUIC transport for C clients (added v0.17, T11.4). Built via CMake
under `c/`, vendoring ngtcp2 and OpenSSL as submodules under `c/vendor/`.
Provides the `pigeon_transport` callbacks the session API runs on, so C apps can connect over raw QUIC without implementing the
QUIC stack themselves.

Extended in v0.21.0 (T32 step 3) with multi-stream support, and reworked in
🎯T73.12: one slot table (`PIGEON_NGTCP2_MAX_SLOTS` = primary +
`PIGEON_NGTCP2_MAX_PEER_STREAMS` (16, exactly what the peer is advertised and
topped up as slots free) + `PIGEON_NGTCP2_MAX_LOCAL_STREAMS` (16)); handles
carry a generation; receive buffers grow on demand to
`PIGEON_NGTCP2_STREAM_WINDOW` (256 KiB) and credit returns as the application
reads; sent frames are retained until acknowledged; `poll()` replaces
`select()`; the transport implements `set_read_deadline`, `abort` and
`release_stream`. Removed: `PIGEON_NGTCP2_MAX_EXTRA_STREAMS`,
`PIGEON_NGTCP2_STREAM_BUF`, `PIGEON_NGTCP2_RECV_BUF`, the legacy
`recv_buf` / `primary_slot_idx` / `extra_streams` fields (the struct is under
5 KiB, from about 1.1 MiB). `accept_stream` still returns -1 after 5 s with no
stream (callers retry); `recv_datagram` now blocks until a datagram, a close,
an abort or the deadline. The public init/close API is unchanged.

Relay TLS (🎯T72.2): `pigeon_ngtcp2_config`'s `int verify_peer` and
`const char *ca_cert_file` are replaced by `pigeon_tls_config tls`, whose zero
value verifies the relay's chain and host (Apple: Security framework; Android:
the system CA directory; elsewhere: the system CA bundle) before the greeting.
Apple builds link `-framework Security -framework CoreFoundation`.


```c
int  pigeon_ngtcp2_transport_init(pigeon_ngtcp2_transport *t, const pigeon_ngtcp2_config *cfg);
void pigeon_ngtcp2_transport_close(pigeon_ngtcp2_transport *t);
pigeon_transport *pigeon_ngtcp2_as_transport(pigeon_ngtcp2_transport *t); // inline helper
```

A graceful close lingers (🎯T73.13): when this side has ended its primary
stream (`pigeon_session_close`), `pigeon_ngtcp2_transport_close` (and so
`pigeon_connect_close`, Swift session release and Kotlin `Session.close`)
first waits up to 1 s: for the peer's end of the primary stream if this side
ended first, or for the relay to close the connection if this side answered
the peer's end, so the relay reads the close record before the
CONNECTION_CLOSE. The transport's stream slot gains `fin_first`.

Also added in v0.21.0: the loopback transport (`c/include/pigeon/loopback.h`) for
in-process unit tests without a QUIC stack, shared with Go (cwire/), Swift (CPigeon),
and Kotlin (JNI):

```c
pigeon_loopback_endpoint *pigeon_loopback_new(void);
void pigeon_loopback_pair(pigeon_loopback_endpoint *a, pigeon_loopback_endpoint *b);
void pigeon_loopback_fill_transport(pigeon_transport *t, pigeon_loopback_endpoint *e);
void pigeon_loopback_free(pigeon_loopback_endpoint *e);
// 🎯T73.12: the abort hook closes both endpoints; the deadline is recorded.
bool     pigeon_loopback_aborted(const pigeon_loopback_endpoint *e, uint64_t *app_error_code);
uint32_t pigeon_loopback_read_deadline(const pigeon_loopback_endpoint *e, unsigned *flags);
// TEST ONLY (🎯T73.3): a full in-memory Noise session handshake between two
// connected transports, yielding both v2 sessions. No caller supplies keys.
typedef struct { const pigeon_transport *initiator, *responder;
    const pigeon_dgchannel_def *datagrams; size_t datagram_count; } pigeon_test_session_pair_args;
int  pigeon_test_session_pair(const pigeon_test_session_pair_args *args,
                              pigeon_session **out_initiator, pigeon_session **out_responder);
```

*Stability: Fluid — API and callback contracts still settling before 1.0.*

### `protocol/` C code generator

```go
func (*Protocol) ExportCHeader(w io.Writer) error
func (*Protocol) ExportCImpl(w io.Writer) error
```

*Stability: Fluid — new in v0.16.0.*

### Swift `Pigeon` package (SPM)

🎯T73.7 moved Swift onto the C core for all handshake and AEAD work.
Swift has no cryptography of its own: no CryptoKit, no AES-GCM channel, no
HKDF, no session-salt handshake and no v1 JSON pairing. Pairing runs the
C core's Noise_IKpsk2 "pair" handshake (`pigeon/pairing.h`), reconnect runs
its "session" handshake (`pigeon/connect.h`), and every stream record and
datagram is sealed by the C record layer. Swift binds the same C entry
points as Go's `cwire` (`pigeon_pairing_*`, `pigeon_session_connect`,
`pigeon_session_accept`), over `Ngtcp2Transport`. Breaking change: every
v1 Swift type below "Removed" is gone, not deprecated.

**Product split.**

* `PigeonCore` (pure Swift, iOS without the vendored static libs) holds no
  code that touches keys: value types that carry OPAQUE bytes the C core
  produced (`PairingRecord`, `PairingArtifact`, `StoredIdentity`), the
  credential stores, the generated machines and wire helpers, and the
  legacy `PigeonConn` relay pipe (backend side only: `register` and
  `listen`), which is not end-to-end encrypted.
* `Pigeon` (CPigeon + ngtcp2; re-exports `PigeonCore`) holds everything
  that touches keys: `PigeonIdentity`, pairing tokens and ceremonies,
  sessions, listeners and transports.

**Identity.** The long-term X25519 key is generated by the C core
(`pigeon_generate_keypair`) and held in one heap allocation that is wiped
on release. Swift stores and reloads only its 32 private bytes
(`StoredIdentity`) through a `CredentialStore`, separately from the
pairing artifact. No public Swift API takes session keys.

```swift
// --- PigeonCore: opaque values and storage ---

public let defaultPairingTTL: TimeInterval  // 30 days

public enum PairingError: LocalizedError, Equatable {
    case expired(at: Date); case missingField(String); case malformedText
}

// The C core's "PGR" v2 record (docs/protocol-v2.md section 9). No private
// key; holds the pairing secret. JSON: base64 string.
public struct PairingRecord: Codable, Sendable, Equatable {
    public let encoded: Data
    public init(encoded: Data)
}

// The identity's private key as stored bytes (PigeonIdentity.stored()).
public struct StoredIdentity: Sendable {
    public let secret: Data
    public init(secret: Data)
}

// JSON {"record","issued_at","expires_at"}; toText = base64url-nopad(JSON).
// Carries no private key (and no token field; v1's is gone).
public struct PairingArtifact: Codable, Sendable {
    public var record: PairingRecord
    public var issuedAt: Date
    public var expiresAt: Date?
    public init(record: PairingRecord, issuedAt: Date = Date(), ttl: TimeInterval = defaultPairingTTL)
    public func isExpired(now: Date = Date()) -> Bool
    public func toJSON() throws -> Data
    public static func fromJSON(_ data: Data) throws -> PairingArtifact
    public func toText() throws -> String
    public static func fromText(_ text: String) throws -> PairingArtifact
}

public enum CredentialStoreError: LocalizedError { case noCredential; case backingStore(String) }

public protocol CredentialStore {
    func save(_ artifact: PairingArtifact) throws
    func load() throws -> PairingArtifact
    func delete() throws
    func isExpired() throws -> Bool
    func saveIdentity(_ identity: StoredIdentity) throws   // new in 🎯T73.7
    func loadIdentity() throws -> StoredIdentity
    func deleteIdentity() throws
}

// Two kSecClassGenericPassword items (AfterFirstUnlockThisDeviceOnly).
public final class KeychainCredentialStore: CredentialStore {
    public init(service: String, account: String = "pigeon-pairing-artifact",
                identityAccount: String = "pigeon-identity")
}
// Each file is created 0600 by open(O_CREAT|O_EXCL) and renamed into place
// (never write-then-chmod); the directory is created 0700.
public final class FileCredentialStore: CredentialStore {
    public init(url: URL, identityURL: URL? = nil)   // default <url>.identity
}

// Deprecated, NOT end-to-end encrypted: relay greeting + raw framed bytes.
// 🎯T73.7 removed connect(artifact:), the session-salt handshake and the
// listen key proof rather than keep a second Swift crypto stack; 🎯T97.16
// removed connect(host:port:instanceID:quicOptions:), which cannot produce
// the handshake message 1 that connect admission needs. Only the backend
// side (register, listen) remains.
@available(*, deprecated)
public final class PigeonConn: @unchecked Sendable {
    public let instanceID: String
    public let listenCapability: Data?
    public static func register(host:port:token:quicOptions:) async throws -> PigeonConn
    public static func listen(host:port:instanceID:token:listenCapability:quicOptions:) async throws -> PigeonConn
    public func send(_ data: Data) async throws
    public func recv() async throws -> Data
    public func sendDatagram(_ data: Data) async throws
    public func recvDatagram() async throws -> Data
    public func close()
    public static func wakeRelay(host:port:) async
}

// --- Pigeon: identity, pairing, sessions (all crypto in the C core) ---

public enum PigeonPairingError: LocalizedError, Equatable {
    case invalidIdentity; case malformedToken; case malformedRecord
    case tokenExpired; case tokenUsed; case rejected; case handshakeFailed
    case outOfOrder; case invalidRelayURL(String); case failed(Int32)
}

public final class PigeonIdentity: @unchecked Sendable {
    public let publicKey: Data
    public let instanceID: String                    // InstanceID(publicKey)
    public static func generate() throws -> PigeonIdentity
    public convenience init(stored: StoredIdentity) throws
    public func stored() -> StoredIdentity
    public static func loadOrCreate(in store: CredentialStore) throws -> PigeonIdentity
    public func peer(of record: PairingRecord) throws -> PairedPeer   // C decode + check
}

public struct PairedPeer: Sendable, Equatable {
    public let isInitiator: Bool
    public let peerInstanceID: String
    public let peerStaticPublic: Data
    public let relayURL: String
}

// Opaque C token; the psk never leaves C. Single use.
public final class PigeonPairingToken: @unchecked Sendable {
    public convenience init(text: String) throws
    public func text() throws -> String              // .tokenUsed once consumed
    public var expiry: Date { get }
    public func isExpired(now: Date = Date()) -> Bool
    public var isUsed: Bool { get }
    public var relayInstanceID: String { get }
    public var relayURL: String { get }
    public var responderStaticPublic: Data { get }
}

public final class PigeonPairing: @unchecked Sendable {
    // Initiator: decode, refuse expired before I/O, dial connect:P, handshake.
    public static func initiate(token: String, identity: PigeonIdentity,
                                tls: RelayTLS = RelayTLS(),
                                timeoutMs: Int32 = 0) async throws -> PigeonPairing
    public func handshake() async throws
    public func code() throws -> String              // .outOfOrder before the handshake
    public func peerStaticPublic() throws -> Data
    public func confirm() async throws -> PairingRecord   // .rejected if the peer said no
    public func reject() async throws
    public func close()
}

public final class PigeonPairingResponder: @unchecked Sendable {
    public let tokenText: String
    public let instanceID: String                    // relay-assigned P
    public static func register(relayURL: String, identity: PigeonIdentity,
                                ttl: TimeInterval = 300, relayToken: String? = nil,
                                tls: RelayTLS = RelayTLS(),
                                timeoutMs: Int32 = 0) async throws -> PigeonPairingResponder
    public func accept() async throws -> PigeonPairing   // one attempt; retry until used/expired
    public func close()
}

public final class PigeonListener: @unchecked Sendable {
    public let instanceID: String                    // InstanceID(identity)
    public static func register(relayURL: String, identity: PigeonIdentity,
                                relayToken: String? = nil,
                                datagramChannels: [DatagramChannelDef] = [],
                                tls: RelayTLS = RelayTLS(),
                                timeoutMs: Int32 = 0,
                                pairing: @escaping @Sendable (String) -> PairingRecord?)
        async throws -> PigeonListener
    public func accept() async throws -> PigeonSession   // after the confirm record verifies
    public func close()
}

public protocol PigeonTransport: AnyObject {
    func withCTransport<R>(_ body: (UnsafePointer<pigeon_transport>) -> R) -> R
    var box: AnyObject { get }
}
public final class LoopbackTransport: PigeonTransport, @unchecked Sendable {
    public init()
    public static func pair(_ a: LoopbackTransport, _ b: LoopbackTransport)
}
public final class Ngtcp2Transport: PigeonTransport, @unchecked Sendable {
    public init(host:port:role:tls:timeoutMs:) throws   // 🎯T72.2: tls replaced verifyPeer/caCertFile
    public let instanceID: String
    public let listenCapability: Data?
    public func primaryHandle() throws -> OpaquePointer
    public func close()
}

public struct DatagramChannelDef: Sendable, Hashable {
    public var name: String; public var channelID: UInt64
    public init(name: String, channelID: UInt64)
}

public enum PigeonSessionError: LocalizedError {
    case sessionInit(Int32); case openStream(Int32); case acceptStream(Int32)
    case unknownDatagramChannel(String); case streamSend(Int32); case streamRecv(Int32)
    case streamClose(Int32); case datagramSend(Int32); case datagramRecv(Int32)
    case nameTooLong(String); case channelInit; case bufferTooSmall(Int)
    case connectFailed(Int32); case noPrimary; case endOfStream; case truncated
    case unknownPeer; case close(Int32)
}

// A session exists only after a handshake; no initialiser takes keys.
public final class PigeonSession: @unchecked Sendable {
    public static func connect(record: PairingRecord, identity: PigeonIdentity,
                               route: String = "", relayURL: String? = nil,
                               datagramChannels: [DatagramChannelDef] = [],
                               tls: RelayTLS = RelayTLS(),
                               timeoutMs: Int32 = 0) async throws -> PigeonSession
    // TEST ONLY: full in-memory Noise handshake (pigeon_test_session_pair).
    public static func handshakePair(initiator: PigeonTransport, responder: PigeonTransport,
                                     datagramChannels: [DatagramChannelDef] = []) throws
        -> (initiator: PigeonSession, responder: PigeonSession)
    public var isAborted: Bool { get }
    public var peerInstanceID: String { get }
    public var peerStaticPublic: Data { get }
    public var route: String { get }
    public func openStream(name: String) async throws -> PigeonStream
    public func acceptStream(name: String) async throws -> PigeonStream
    public func datagram(named name: String) throws -> PigeonDatagram
    public func close() async throws                 // close record + FIN
    public func awaitClose() async throws
}

public final class PigeonStream: @unchecked Sendable {
    public var name: String { get }
    public func send(_ data: Data) async throws
    public func recv() async throws -> Data          // throws .endOfStream / .truncated
    public var messages: AsyncThrowingStream<Data, Error> { get }
    public func close() throws
    public func reset() throws
}

public final class PigeonDatagram: @unchecked Sendable {
    public struct Part: Sendable { msgID, index, total, payload }
    public func send(_ payload: Data) async throws
    public func recv() async throws -> Part?         // never nil now; another channel's datagram is held for its receiver
}

// Generated machines: PairingCeremonyResponderMachine / InitiatorMachine (v2),
// SessionBackend/Client/RelayMachine, PathSwitch*Machine.
```

**Removed in 🎯T73.7** (no replacement in Swift; the C core does the work):
`E2EKeyPair`, `E2EChannel`, `ChannelMode`, `deriveSessionKeyFromRaw`,
`generateNonce`, `generateSecret`, `deriveKeyFromSecret`, `sasCommit`,
`sasCommitVerify`, `deriveConfirmationCode`, the session-salt API
(`sessionSaltLen`, `sessionSaltAck`, `generateSessionSalt`,
`initiateSessionSalt`, `acceptSessionSalt`, `PairingError.sessionSaltHandshake`),
`E2ECryptoError`, the v1 `PairingRecord` (with its private key and
`deriveChannel`), `PairingArtifact.token`, `PigeonConn.connect(artifact:)`,
`PigeonConn.listen(identity:)`, `RelayAuth`, `PairingWireTransport`,
`InMemoryPairingTransport`, `PairingIdentity`, the v1 `PairingToken`,
`pairAcceptor`, `pairInitiator`, `PairingCeremonyResult`,
`PairingCeremonyError`, `PairingCeremonyV1AcceptorMachine` /
`PairingCeremonyV1InitiatorMachine`, and `PigeonPairingPipe` (Swift no
longer calls `pigeon_pairing_pipe_*` or `pigeon_derive_confirmation_code`).

**Residue.** The handshake deadline (`PIGEON_PAIRING_DEADLINE_MS`,
`PIGEON_SESSION_DEADLINE_MS`) is now armed by the C core on the ngtcp2
transport (🎯T73.12), so a silent peer fails `PigeonPairing.initiate`,
`PigeonPairingResponder.accept` and `PigeonSession.connect` with
`handshakeFailed` / `connectFailed(-20)` after 10 s; there is no Swift-level
test of it yet (the C and csdke2e tests cover the core and transport).

**Relay TLS (🎯T72.2, pre-1.0 breaking change).** Every relay dial takes
`tls: RelayTLS` in place of `verifyPeer: Bool = false, caCertFile: String?`.
The default verifies the relay's chain (Security framework, system trust
settings) and host before the greeting is sent; `RelayTLS(caCertFile:)` /
`RelayTLS(caCertPEM:)` trust a private relay's certificate instead;
`RelayTLS(insecureSkipVerify: true)` is the explicit development opt-out.

```swift
public struct RelayTLS: Sendable, Equatable {
    public var caCertFile: String?; public var caCertPEM: String?; public var insecureSkipVerify: Bool
    public init(caCertFile: String? = nil, caCertPEM: String? = nil, insecureSkipVerify: Bool = false)
}
```

*Stability: Fluid — the whole Swift surface changed in 🎯T73.7 (pre-1.0
breaking change). Generated state machines are Needs Review — names track
YAML actor names.*

### Kotlin/JVM `Pigeon` library (`android/pigeon/`)

Kotlin/JVM package consumed via JitPack as
`com.github.marcelocantos:pigeon:<tag>`. Requires JDK 17+ /
Android API 33+.

Protocol v2 (🎯T73.8): Kotlin does no handshake or AEAD work of its own.
Pairing (Noise_IKpsk2 "pair", the code, verdicts, the "PGR" record), the
session handshake (Noise_IKpsk2 "session") and the record layer all run in
the C core through `libpigeon-jni` (`c/jni/pigeon_jni.c`), the same entry
points Go's `cwire` binds. Removed with v1: `E2EKeyPair`, `E2EChannel`,
`Hkdf`, `deriveConfirmationCode`, the v1 `PairingRecord` (it held the
private key), the session-salt handshake (`connectWithArtifact`,
`initiateSessionSalt` / `acceptSessionSalt`), `Channel`, `PigeonConn` /
`QuicTransport` / `register` / `listen` / `connect` / `RelayAuth`, the
`RelayClientSession` / `pairInitiator` v1 client, the recursive JSON
parser, and the JNI `connectionActivate`, v1 channel, pairing-pipe and
confirmation-code entry points. The only JCA crypto left in `src/main` is
`AndroidKeystoreCredentialStore`'s Keystore wrapping key.

```kotlin
// --- com.marcelocantos.pigeon ---
class PigeonException(message: String, val code: Int) : RuntimeException  // code = PIGEON_ERR_*
// constants: EOF, TRUNCATED, RESET, REJECTED, TOKEN_EXPIRED, TOKEN_USED,
// MALFORMED, HANDSHAKE, UNKNOWN_PEER, ... (pigeon.h values)

// --- com.marcelocantos.pigeon.crypto ---
class Identity {                       // the long-term X25519 static key (C-generated)
    val publicKey: ByteArray
    val instanceID: String             // InstanceID(publicKey)
    fun exportPrivateKey(): ByteArray  // for a CredentialStore
    companion object { fun generate(): Identity; fun fromPrivateKey(b: ByteArray): Identity }
}
class PairingRecord {                  // opaque "PGR" v2 bytes, decoded and checked by the C core
    enum class Role { INITIATOR, RESPONDER }
    val role: Role; val peerInstanceID: String; val relayURL: String
    val localStaticPublic: ByteArray; val peerStaticPublic: ByteArray
    fun toBytes(): ByteArray
    companion object { fun fromBytes(bytes: ByteArray): PairingRecord }
}
val DEFAULT_PAIRING_TTL: java.time.Duration  // 30 days
class PairingExpiredException(val expiresAt: Instant) : Exception
data class PairingArtifact(val record: PairingRecord, val issuedAt: Instant, val expiresAt: Instant?) {
    fun isExpired(now: Instant = Instant.now()): Boolean
    fun checkNotExpired(now: Instant = Instant.now())
    fun toJson(): String               // {"record":"<base64 PGR>","issued_at":..,"expires_at":..} (Swift's shape)
    fun toText(): String               // base64url-nopad(json); no private key, no token
    companion object { fun mint(...); fun fromJson(json: String); fun fromText(text: String) }
}
class NoCredentialException : Exception
interface CredentialStore {
    fun save(artifact: PairingArtifact); fun load(): PairingArtifact; fun delete(); fun isExpired(): Boolean
    fun saveIdentity(identity: Identity); fun loadIdentity(): Identity; fun deleteIdentity()
}
class AndroidKeystoreCredentialStore(context: Context, name: String = "pigeon") : CredentialStore  // default on Android
class FileCredentialStore(path: File, identityPath: File = File(path.path + ".identity")) : CredentialStore  // desktop JVM

// --- com.marcelocantos.pigeon.peer ---
// 🎯T72.2: verifies by default (system CA directory on Android); caCertFile / caCertPem
// trust a private relay; insecureSkipVerify is the explicit opt-out. Replaced verifyPeer.
data class RelayTLS(val caCertFile: String? = null, val caCertPem: String? = null,
                    val insecureSkipVerify: Boolean = false, val timeoutMs: Int = 0)
suspend fun pair(token: String, identity: Identity, confirm: suspend (code: String) -> Boolean,
                 tls: RelayTLS = RelayTLS()): PairingRecord          // v2 initiator
suspend fun connectPaired(record: PairingRecord, identity: Identity, route: String = "",
                          tls: RelayTLS = RelayTLS(),
                          datagramChannels: List<DatagramChannelDef> = emptyList()): Session
const val MAX_ROUTE_BYTES = 128

data class DatagramChannelDef(val name: String, val id: Long)
class Session : AutoCloseable {
    val peerInstanceID: String
    suspend fun openStream(name: String): Stream;  fun openStreamBlocking(name: String): Stream
    suspend fun acceptStream(): Stream?;           fun acceptStreamBlocking(): Stream?
    fun getDatagram(name: String): Datagram
    override fun close()               // children first, then close record, then the connection
    companion object {                 // TEST ONLY: in-memory Noise handshake
        fun loopbackPair(datagramChannels: List<DatagramChannelDef> = emptyList()): Pair<Session, Session>
        fun handshakePair(initiator: JniQuicTransport, responder: JniQuicTransport,
                          datagramChannels: List<DatagramChannelDef> = emptyList()): Pair<Session, Session>
    }
}
class Stream : AutoCloseable {
    val name: String
    suspend fun send(msg: ByteArray); fun sendBlocking(msg: ByteArray)
    suspend fun recv(): ByteArray;    fun recvBlocking(): ByteArray   // PigeonException(EOF) after a close record
    val incoming: Flow<ByteArray>     // completes on EOF
    fun closeWrite()
    override fun close()              // graceful when idle; resets when a call is in flight
}
class Datagram : AutoCloseable {
    val name: String
    suspend fun send(payload: ByteArray); fun sendBlocking(payload: ByteArray)
    suspend fun recv(): ByteArray;        fun recvBlocking(): ByteArray
    override fun close()
}
interface JniQuicTransport : AutoCloseable {  // JVM-callback transport vtable
    fun openStream(): Long; fun acceptStream(): Long
    fun sendOnStream(handle: Long, data: ByteArray); fun recvOnStream(handle: Long): ByteArray
    fun closeStream(handle: Long)
    fun resetStream(handle: Long)     // must wake a blocked recvOnStream (new in 🎯T73.8)
    fun sendDatagram(data: ByteArray); fun recvDatagram(): ByteArray
}

// Generated machines mirror Swift/Go names with PascalCase PairingCeremony*
// (v2 responder/initiator as of 🎯T73.5)
```

**Native lifetime (audit M8).** Every native handle (connection, session,
stream, datagram) is refcounted by `peer.NativeRef`: the owner's reference,
one per call in flight, one per live child. `close()` refuses new calls at
once and drops the owner's reference; the native free runs on whichever
thread drops the last one, so nothing is freed under a running call or
before its children. To unblock a call parked in the transport, `Stream.close()`
resets the stream (the C core's `pigeon_stream_reset` takes no receive lock),
and `Session.close()` closes its children first and then, if anything is
still in flight, shuts its connection down (`connectionShutdown`:
`pigeon_ngtcp2_transport_close` without freeing). Over a test
`JniQuicTransport` nothing can wake a parked `recvDatagram` / `acceptStream`
but the application closing its transport; the memory goes when that call
returns. Test: `CloseWhileRecvTest` (1000 iterations, `-Xcheck:jni`,
`MallocScribble`); with the guard disabled it crashes in
`pigeon_stream_recv`.

**Deadlines.** The C core has no clock: `pair` and `connectPaired` bound
each handshake with a 10-second timer that shuts the connection down. A
reject waits up to 10 seconds for the peer to read it. The verdict wait on
accept has no deadline (it is the users' time).

**Credential storage.** `AndroidKeystoreCredentialStore` seals the artifact
JSON and the identity with an AES-256-GCM key generated inside the Android
Keystore, in `noBackupFilesDir/pigeon/`, with the store name and secret kind
as AAD; it is **untested off-device** (the JVM tests only compile it).
`FileCredentialStore` creates a temporary file owner-only (0600) before
writing, syncs it, and atomically renames it over the target.

*Stability: the whole Kotlin surface is Fluid — rewritten for protocol v2
in 🎯T73.8. The live JVM tests (`GoBackendPairingTest`,
`NativeConnectionLifecycleTest`) pair with and reconnect to the Go v2
backend (`cmd/pigeon-android-fixture`) through a private local relay over
the desktop JNI ngtcp2 build; the Android ABIs and the Keystore store still
need the device instrumentation oracle (`pigeon-host` `DeviceEchoTest`).
Generated state machines are Needs Review.*

### `web/` TypeScript package (`@marcelocantos/pigeon`)

Protocol v2 web client (🎯T73.9). The handshake, every key, the record
layer, the replay windows, the pairing token and the stored record are the
C core's (`dist/pigeon.c` + libsodium), compiled to WebAssembly; the package
has no handshake, KDF or AEAD code of its own. `web/wasm/pigeon_wasm.c`
gives the core an in-memory transport: TypeScript pushes whole frames read
from WebTransport, calls the core's own pairing, session-handshake and
session steps (which find their input already queued), and writes out what
the core queued. The core holds the keys it works with and TypeScript
holds opaque handles to them, but two blobs do cross into JavaScript for
the application to persist: `Identity.export()` returns the private key
and `PairingCeremony.confirm()` returns the pairing record with its
pairing secret. The application must protect both; IndexedDB under the
origin is readable by every script that origin runs. The client is the
initiator only (it scans QR codes and connects
to backends). All exports go through `index.ts`.

```typescript
// --- core.ts ---
export class Identity {                    // long-term X25519 static key, inside WASM
    static async generate(): Promise<Identity>
    static async load(blob: Uint8Array): Promise<Identity>   // "PGI" v2 blob
    export(): Uint8Array                   // opaque blob (holds the private key: store protected)
    readonly publicKey: Uint8Array         // 32 bytes
    readonly instanceID: string            // base64url(SHA-256(pub)[:16])
    dispose(): void                        // wipes the key
}
export class PigeonError extends Error { readonly code: number }
export const Status: { OK: 0, ERR: -1, ..., EOF: -3, TRUNCATED: -4, RESET: -5,
    AUTH: -6, PROTOCOL: -7, ..., REJECTED: -14, TOKEN_EXPIRED: -15,
    TOKEN_USED: -16, MALFORMED: -17, STATE: -18, UNKNOWN_PEER: -19 }  // = PIGEON_ERR_*

// --- relay.ts ---
export interface PairArgs { token: string; identity: Identity; dial?: Dialer;
    serverCertificateHashes?: WebTransportHash[]; }
export async function pair(args: PairArgs): Promise<PairingCeremony>
export class PairingCeremony {
    readonly code: string                  // 6 digits, from the final handshake hash
    async confirm(): Promise<Uint8Array>   // the stored record ("PGR" v2), opaque
    async reject(): Promise<void>
    close(): void
}
export interface ConnectArgs { identity: Identity; record: Uint8Array; route?: string;
    relayURL?: string; datagrams?: Map<string, bigint>; streams?: string[];
    dial?: Dialer; serverCertificateHashes?: WebTransportHash[]; }
export async function connect(args: ConnectArgs): Promise<Session>
export type SessionEnd = "closed" | "peer-closed" | "lost" | "aborted"
export class Session {
    readonly peerID: string                // InstanceID of the authenticated peer key
    readonly ended: Promise<SessionEnd>
    readonly isEnded: boolean
    readonly datagramsDropped: number
    async openStream(name: string): Promise<Stream>
    acceptStream(name: string): Promise<Stream>
    datagram(name: string): Datagram
    setMaxDatagramPayload(max: number): void
    async close(): Promise<void>           // primary close record; waits ≤ 1 s for the peer's
                                           // close record or the primary's end; then close code 0
}
export class Stream {
    readonly name: string
    async send(msg: Uint8Array): Promise<void>
    recv(): Promise<Uint8Array | null>     // null = verified close record;
                                           // PigeonError TRUNCATED / RESET otherwise
    async closeWrite(): Promise<void>      // close record, then FIN
    close(): Promise<void>                 // = closeWrite
    reset(): void
}
export interface DatagramPart { msgID: number; index: number; total: number; payload: Uint8Array }
export class Datagram {
    readonly name: string; readonly id: bigint; dropped: number
    send(payload: Uint8Array): void
    recv(): Promise<DatagramPart>
}
export async function wakeRelay(relayURL: string): Promise<void>
export const HANDSHAKE_DEADLINE_MS = 10_000, FIRST_FRAME_DEADLINE_MS = 10_000,
    MAX_PENDING_INCOMING = 16, STREAM_RENDEZVOUS_MS = 2_000,
    MAX_BUFFERED_PER_NAME = 1, MAX_BUFFERED_STREAMS = 8, MAX_DATAGRAM_QUEUE = 64

// --- transport.ts ---
export interface PigeonTransport { /* the subset of WebTransport the SDK uses */ }
export interface PigeonBidiStream { readable: ReadableStream<Uint8Array>;
    writable: WritableStream<Uint8Array>; }
export type Dialer = (url: string) => Promise<PigeonTransport>
export interface WebTransportDialerOptions { serverCertificateHashes?: WebTransportHash[] }
export function webTransportDialer(opts?: WebTransportDialerOptions): Dialer
```

Bounds: each peer-opened stream reads its first frame on its own, so one
that never completes it cannot stall the others; at most
`MAX_PENDING_INCOMING` may be reading a first frame, and each has
`FIRST_FRAME_DEADLINE_MS`. Un-accepted streams are parked per name
(`MAX_BUFFERED_PER_NAME`, `MAX_BUFFERED_STREAMS` in total) for
`STREAM_RENDEZVOUS_MS`, then reset. Each datagram channel queues at most
`MAX_DATAGRAM_QUEUE` undelivered parts.

Build: `make wasm` builds `web/src/wasm/pigeon_core.{mjs,wasm}` (shipped)
and `pigeon_vectors.{mjs,wasm}` (test only, with `PIGEON_NOISE_TEST_HOOKS`)
with emscripten `EMSCRIPTEN_VERSION` from the Makefile and the vendored
libsodium's committed tree. The artifacts are committed, so `npm test`
needs no emscripten; `web/src/wasm/manifest.json` records the sha256 of
every input and artifact, `wasm.test.ts` fails when an input changed
without a rebuild, and `make wasm-check` rebuilds and compares byte for
byte. Tests (`npm test`, `make test-web`): the manifest drift check, the
published Noise vectors (`c/test/noise_vectors.txt`) through the WASM core,
and interop with the Go SDK (`interop.test.ts`: pair with a Go pairing
responder, reconnect to a Go backend through a relay, streams both ways,
datagrams, a stalled peer stream, a stripped close record reported as
truncation) via `cmd/pigeon-web-fixture`, whose TCP bridge stands in for
WebTransport in node. `web/journey/client.ts` is the SDK's client in the
journey (`make journey`), through the same bridge (`pigeon-web-fixture
-bridge-to <relay>`) to the real relay binary. `wireGen.ts` (the relay
greeting) is the only generated module: protogen no longer emits
`*Machine.ts`, which the SDK never used (removed in 🎯T73.13 with their
test).

*Stability: Fluid — the v2 API is new (breaking from the v1 E2EChannel /
salt-handshake client, removed) and npm publication is still being shaped.
The browser Playwright suite (`web/e2e`) checks only relay-level
WebTransport behaviour, not the SDK.*

### The journey (`make journey`, `cmd/pigeon-journey`; testing only)

The owner-visible v2 journey (🎯T73.13), a `make bullseye` step and a CI job
(`journey`, which deploy needs). It starts the relay binary on loopback, a Go
backend (`pigeon.Register`) and pairing responder (`pairing.Register`), then
runs one client per SDK as its own process: Go (`pigeon-journey client-go`),
C (`c/test/journey/journey_client.c`), Swift (`journey-client-swift`, SPM),
Kotlin (`JourneyClientTest` on the JVM through gradle) and TypeScript
(`web/journey/client.ts` on node, over `pigeon-web-fixture -bridge-to`). Client
contract: `PIGEON_JOURNEY_DIR` holds `token`; the client writes `code`, waits
for `ready`, writes `result` (`JOURNEY-RESULT sdk= code= peer= stream=ok
datagram=ok close=ok`) and exits 0. Then, at the relay position (a front relay
that terminates the client's QUIC and forwards to the real relay), a recorded
genuine session is replayed as a fresh connection and one byte of handshake
message 1, then message 2, is flipped. Every SDK must pass; there is no skip.

*Stability: Fluid — test harness.*

### `faultproxy/` Go package (testing only)

```go
type Proxy struct { /* unexported fields */ }
type Profile struct { /* see source */ }
type Action int   // Forward, Drop
type Stats struct { /* atomic counters */ }

func New(target string, profile *Profile) (*Proxy, error) // nil profile = passthrough
func (*Proxy) Addr() string
func (*Proxy) GetStats() *Stats
func (*Proxy) PacketCount() int
func (*Proxy) UpdateProfile(profile *Profile) // nil resets to zero; does not accumulate
func (*Proxy) Close() error
```

*Stability: Fluid — testing utility, API may evolve freely.*

---

## Gaps and Prerequisites for 1.0

- **Root Go package API (protocol v2)**: `Register`/`Connect` take
  `RegisterArgs`/`ConnectArgs` and run the v2 handshake in the C core through
  cwire (🎯T73.4–🎯T73.6); the shape changed again with v2 and must settle
  before 1.0.
- **Actor names in pairing.yaml**: The acceptor/initiator rename (v0.21.0) from
  `server/app/cli` decomposition is breaking for generated code consumers. The
  generated Swift/Kotlin/C machine names changed accordingly. Must verify no
  further actor renames are needed.
- **`protocol.ExportGo` output format** is not yet documented as stable; the
  generated code structure may change if the generator is improved.
- **Hierarchy API** (`StateNode`, `FlattenedTransitions`) is new in v0.12.0 and
  may evolve — the PlantUML rendering of hierarchy is not yet complete.
- **No published Go module docs** until the first tag is pushed (pkg.go.dev
  indexes on tags).
- **No protocol framework usage example** (`Example_test.go` in `protocol/`).
- **C library API stabilisation**: Substantially extended in v0.21.0 (session API,
  wire helpers, FSM restructuring); surface is Fluid and needs real-world usage
  feedback before freezing. No project-version macros yet (only protocol-version
  `PIGEON_PR_VERSION`).
- **C QUIC transport (ngtcp2) stabilisation**: Multi-stream callback slots added in
  v0.21.0; transport callback contracts and CMake build layout still settling.
- **Swift and Kotlin v2 surfaces**: both run the C core over the ngtcp2
  transport (🎯T73.7, 🎯T73.8) and pass `make journey`; the APIs are new and
  have no production consumer yet. The deprecated, unencrypted Swift
  `PigeonConn` relay pipe (its `register` and `listen`; `connect` is gone, 🎯T97.16) remains and should be removed before 1.0.
- **TypeScript/web package**: Module layout and npm publication still being shaped.
  The v2 SDK (WASM core, 🎯T73.9) has no browser end-to-end test yet: the
  Playwright suite exercises the relay only, and SDK interop runs in node over
  the fixture's TCP bridge.
- **PairingArtifact / CredentialStore (Swift and Kotlin)**: Wire format is stable
  since v0.19.0; the API surface has had minor changes. Needs at least one
  production consumer before freezing.
- **Web package PairingArtifact parity**: The web/TypeScript SDK does not have
  PairingArtifact / CredentialStore equivalents (browser deploy story is QR-only).
  Revisit when the web package stabilises.
- **Settling period** (see below): 2-month minimum required after last breaking
  change before 1.0 eligibility.

## Out of Scope for 1.0

- TLS termination at the relay (intended to run behind a proxy or on Fly.io)
- Multi-instance relay (clustering, state sharing)
- Protocol hot-reload without restart
- Bidirectional streaming beyond the current single-client-per-instance model

---

## 1.0 Readiness

**Not yet eligible.** v0.21.0 contains multiple breaking changes: the root Go
package renamed `Register`/`Connect` (old form removed), removed `PairingArtifact`/
`PairingHost`/`CredentialStore`/`ConnectWithArtifact` from the Go package, and
restructured the C pairing-ceremony FSM actor names (server/app/cli → acceptor/
initiator). These resets the settling clock to 2026-05-01.

Protocol v2 (🎯T73, unreleased) is a breaking wire and API change in every SDK
and restarts the settling clock when it ships. Several surfaces are Fluid with
no production consumer yet.

With a 2-month minimum settling period after the last breaking change, earliest
1.0 eligibility is 2026-07-01, provided all gaps above are resolved.
