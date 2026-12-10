# Relay and Go review, 2026-12-10 (🎯T97.10)

Reviewer: Grok 4.7 (trial, narrow pass). The code under review was written by Claude models. This pass covers the relay (`cmd/pigeon`, `quicserver.go`, `webtransport.go`, `auth.go`, `relayauth.go`, the hub and `RelayLimits`) and the Go client (`api.go`, `pigeon.go`, `transport.go`, TLS defaults, `cwire/`, `crypto/`, `pairing/`'s relay-facing edge), plus the direct-path upgrade in `lan_upgrade.go`, `lan.go`, and the C client's offer, pin and activation in `c/src/listener_ngtcp2.c` and `c/src/ngtcp2_transport.c` (commit `abb97f5`). `docs/protocol-v2.md` is the norm. The December TCP-tunnel note and the C-core review were not repeated; their fixes were re-read where this slice touches them.

Adversaries considered: an unpaired party who can reach the relay's ports; a party on the LAN; the relay itself, hostile to the Go and C clients.

## Summary

Two defects. A party who can reach a `LANServer` (the backend's direct-path listener, or `pigeon --lan`) can hold one goroutine and a 1 MiB buffer per connection with no cap, past the 10-second budget that only wraps `AcceptStream`. A key-holder whose control connection has already died leaks listen-ceiling slots permanently if a new registration of the same ID is published before the old handler unregisters; an unpaired party cannot take that path, and one peer's bytes are not delivered onto another peer's bridge. Register and listen authentication, instance-ID checks, the cgo boundary, and the LAN certificate pin (checked before any session bytes on the new path) held up under this pass. The pre-authentication gap on both UDP listeners and the TCP tunnel is the open target 🎯T97.7 and is recorded in the tables, not refiled.

## Findings

### Medium

#### M1. A LAN connection is accepted without a cap, and the verify read has no deadline

- **Adversary.** A party on the LAN, or anyone who can send UDP to a `LANServer`. That includes the relay process when it is started with `--lan`.
- **Impact.** `acceptLoop` starts a goroutine per accepted QUIC connection. `handleConn`'s 10-second context is passed only to `AcceptStream`. `readMessage` then allocates a buffer of the declared length, up to `MaxMessageSize` (1 MiB), and blocks in `ReadFull` with no deadline. The listener's `KeepAlivePeriod` is 10s and its `MaxIdleTimeout` is 60s; quic-go sends that keep-alive (or at least every half of the idle timeout), and a stack that ACKs it never goes idle. Each such peer holds a goroutine, a QUIC connection and up to 1 MiB until the peer leaves or the process stops. The pending upgrade of a real client is not consumed: the same test completed a genuine `dialLAN` while eight stalled peers were held, and the log recorded `LAN connection verified`. A failed or hostile attempt does not move the relay session.
- **Grade.** Reproduced. The test shows eight connections, each advertising a 1,048,576-byte body and then writing nothing, all still open 12 seconds later. That is past the 10-second budget. Survival past the 60-second idle timeout is Read, from the keep-alive configuration and quic-go's contract; this pass did not wait out 60 seconds.
- **Sites.**

```168:188:lan.go
func (s *LANServer) acceptLoop() {
	for {
		conn, err := s.listener.Accept(context.Background())
		if err != nil {
			return
		}
		go s.handleConn(conn)
	}
}

func (s *LANServer) handleConn(conn *quic.Conn) {
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()

	stream, err := conn.AcceptStream(ctx)
```

`readMessage` is the next call (`lan.go:188`) and does not take `ctx`. It allocates the declared length and then blocks:

```149:161:webtransport.go
func readMessage(stream io.Reader) ([]byte, error) {
	var hdr [4]byte
	if _, err := io.ReadFull(stream, hdr[:]); err != nil {
		return nil, err
	}
	length := binary.BigEndian.Uint32(hdr[:])
	if length > maxMessageSize {
		return nil, fmt.Errorf("message too large: %d > %d", length, maxMessageSize)
	}
	buf := make([]byte, length)
	if _, err := io.ReadFull(stream, buf); err != nil {
```

The listener that keeps the connection up:

```89:94:lan.go
	listener, err := quic.ListenAddr(addr, tlsConfig, &quic.Config{
		EnableDatagrams:      true,
		MaxIdleTimeout:       60 * time.Second,
		KeepAlivePeriod:      10 * time.Second,
		HandshakeIdleTimeout: 30 * time.Second,
	})
```

quic-go, `interface.go:156`: "KeepAlivePeriod defines whether this peer will periodically send a packet to keep the connection alive." `cmd/pigeon/main.go:418` starts the same `NewLANServer` when `--lan` is set. Nothing registers a pending entry on that process-wide listener, so those connections can only stall or fail the lookup; they still occupy the process.

- **Reproduction.** From the module root. The test is `//go:build ignore` and package `pigeon`, so the command strips the tag, runs it, and deletes the copy:

```bash
sed '/^\/\/go:build ignore$/d' docs/audit/regression-2026-12/lan_stall_test.go > lan_stall_audit_test.go
GOWORK=off go test -count=1 -run TestLANStalledHeaderHoldsConnection -timeout 90s .
rm -f lan_stall_audit_test.go
```

Observed (2026-12-10): exit 1.

```
--- FAIL: TestLANStalledHeaderHoldsConnection (12.03s)
    lan_stall_audit_test.go:116: 8/8 stalled LAN connections still open 12s after a 1048576-byte length header; acceptLoop has no cap and readMessage has no deadline
FAIL
```

Before the failure the server logged `LAN connection verified` for the real client.

- **Suggested fix.** Apply the 10-second deadline to the verify read (`SetReadDeadline` from that context, cleared only after a matching challenge). Cap `acceptLoop` with a small semaphore and close the connection when the cap is full. Leave `KeepAlivePeriod` at 0 until the challenge matches, so an unverified peer cannot refresh the idle timeout.

### Low

#### L1. Replacing a dead instance never returns its parked listen slots

- **Adversary.** A party that can pass relay-auth for the instance ID: the owner reconnecting, or anyone holding that static key. An unpaired party cannot. `register` refuses a live instance (`session.go:129`), a key-derived ID requires a proof (`relayauth.go:183`), and a relay-assigned ID is 32 fresh hex characters, so a stranger's register does not collide with it.
- **Impact.** Listens parked while the old instance was live stay in its channel. `unregister` drops them only when the pointer still owns the map slot. After a takeover it does not, and nothing else releases the gauge: closing the parked connection does not, because the hub is no longer watching it. Each win leaks up to `listenPoolSize` (4) slots for the life of the process. Repeated wins can exhaust `MaxListens` (4096) and refuse every later listen. The new instance's clients are matched against the new channel, so the orphaned listen is not bridged to them. The network window is the gap between the control connection's context becoming done and the handler's `defer unregister` (`quicserver.go:232`, `webtransport.go:306`). That is a scheduler race after the control connection closes. A new register still has to finish its proof first, so a remote attempt usually loses. The state machine the takeover path is written to allow does leak, and one win is permanent.
- **Grade.** Reproduced, as a direct call of that order. A live QUIC race was not attempted.
- **Sites.**

```125:136:session.go
func (h *hub) register(inst *instance) error {
	h.mu.Lock()
	defer h.mu.Unlock()
	cur, ok := h.instances[inst.id]
	if ok && cur.ctx.Err() == nil {
		return fmt.Errorf("instance %q already registered", inst.id)
	}
	if !ok && len(h.instances) >= h.lim().MaxInstances {
		return fmt.Errorf("register: %w (%d instances)", errRelayBusy, len(h.instances))
	}
	h.instances[inst.id] = inst
	return nil
}
```

```143:154:session.go
func (h *hub) unregister(inst *instance) {
	h.mu.Lock()
	cur, ok := h.instances[inst.id]
	owns := ok && cur == inst
	if owns {
		delete(h.instances, inst.id)
	}
	h.mu.Unlock()
	if owns {
		inst.cancel()
		h.dropListens(inst)
	}
}
```

`parkListen` does drop a listen that arrives after the instance context is already done (`session.go:197`). It does not run again for a listen that was queued while the instance was still live.

- **Reproduction.**

```bash
sed '/^\/\/go:build ignore$/d' docs/audit/regression-2026-12/listen_slot_leak_test.go > listen_slot_leak_audit_test.go
GOWORK=off go test -count=1 -run TestDeadInstanceReplacementLeaksListenSlot -timeout 30s .
rm -f listen_slot_leak_audit_test.go
```

Observed (2026-12-10): exit 1.

```
--- FAIL: TestDeadInstanceReplacementLeaksListenSlot (0.00s)
    listen_slot_leak_audit_test.go:67: new owner could not park a listen: listen: relay at capacity (relay listen ceiling) (listen gauge 1, still queued on the replaced instance: 1)
FAIL
```

The ceiling under test was `MaxListens: 1`. The replaced instance still held the only slot, so the live owner was refused.

- **Suggested fix.** When `register` replaces a dead instance, `dropListens` on that instance before the new pointer is what `get` returns. Keep the ownership check in `unregister`, so a late teardown still cannot cancel the new instance. `dropListens` is a non-blocking drain; a `parkListen` that loses the race and sends onto the old channel afterwards already drops itself when `inst.ctx` is done.

## Already tracked (🎯T97.7), confirmed still present

Not refiled. An unpaired party can still make the relay do a QUIC handshake on either UDP port before any pigeon limit applies: neither listener sets `VerifySourceAddress`, and quic-go sends Retry only when that function is set and returns true (`github.com/quic-go/quic-go@v0.60.0/server.go:743`). `acceptLoop` then starts a goroutine per accepted connection (`quicserver.go:164`). HTTP/3's `connCount` is incremented with no maximum (`http3/server.go:281`). The TCP tunnel still refreshes a 5-minute idle deadline on every non-empty frame (`cmd/pigeon/tcptunnel.go:111`) and connects are not authenticated by the relay. The zero-length frame close from the December TCP note is in place (`cmd/pigeon/tcptunnel.go:116`) and covered by `TestDatagramTunnelClosesOnZeroLengthFrame`.

## Checked, and not filed

- **`/health` and `/status`.** Bodies are `{"status":"ok"}` and service, version, commit, start time, uptime (`status.go:48`, `status.go:54`). No instance ID, no listen or bridge counts. `TestHandleHealth` and `TestHandleStatus` cover the shape. Version and uptime identify the process; they are not instance-targeting data.
- **Connect close reason "instance not found"** (`quicserver.go:302`). An existence oracle for one ID. Key-derived IDs are 22 characters of base64url of 128 bits, and relay-assigned IDs are 32 hex characters. Guessing one is not a practical attack.
- **Listen on a missing ID returns before the challenge** (`relayauth.go:218`). Same oracle, same IDs. A present ID still requires a proof or the listen capability before anything is parked.
- **Register ack is not compared to the requested ID** (`relayauth.go:271`, `transport.go:175`). A hostile relay can hand the backend a different ID. Paired clients dial `InstanceID` of the static key from the pairing record (`api.go:576`), not that ack, so they are not redirected. The backend then listens on an ID the relay did not register. A hostile relay can already refuse listens. Spec §5.2 does not require the client to check the ack.
- **Relay-assigned listen capability.** The relay generates it (`relayauth.go:196`) and the listen presents it in place of `S || tag` (`relayauth.go:226`), as spec §5.1 says. A hostile relay can park its own listen on a pairing-time ID. The pairing handshake still requires the QR token's responder static key and one-time psk (spec §6.1). Possession of the capability does not complete `Noise_IKpsk2`.
- **Spec §5.4 "wipe `r`"** is not done after `verifyRelayAuthProof`. `DeriveSharedSecret` (`crypto/identity.go:146`) also leaves the raw shared secret for `hkdfDerive` to retain. Spec §18 puts host memory out of scope, and this key is bound to the info label `pigeon/v2/relay-auth`, which is not a session key. `DeriveSessionKey` does `defer clear(shared)` (`crypto/crypto.go:31`).
- **WebTransport 0-RTT.** The client dials early (`transport.go` uses `dialAddrEarly` for WebTransport). The server passes a non-nil `QUICConfig` with `Allow0RTT` left false (`webtransport.go:205`). quic-go forces `Allow0RTT: true` only when `QUICConfig` is nil (`http3/server.go:302`). Raw QUIC uses `Listen`, not `ListenEarly` (`quicserver.go:127`).
- **First-message timer.** `pumpPrimary` arms one `AfterFunc` and stops it after the first complete frame (`session.go:439`). A slow first frame does not refresh it. `TestRelayMatchedSilentClientReleased` covers a silent client. An empty first frame does satisfy it; the frame is a real length-prefixed message.
- **Go LAN pin.** With a nil `LANTLS`, a missing or non-32-byte hash is refused, and `VerifyPeerCertificate` compares SHA-256 of the leaf before `DialAddr` returns, which is before `lanVerify` is written (`lan_upgrade.go:136`, `lan_upgrade.go:207`). `TestLANDialChecksOfferedCertHash` and `TestLANWrongChallengeKeepsPendingEntry` cover the hash and the challenge. A custom `LANTLS` plus an empty hash skips the pin, which the comment states is the application's own verification. No in-tree caller passes that combination as the default.
- **C LAN pin.** An offer without a hash leaves the session on the relay (`listener_ngtcp2.c:604`). `pigeon_ngtcp2_transport_init` failure frees the LAN transport and does not set `c->lan` (`listener_ngtcp2.c:633`). `check_peer_verified` runs before the greeting is written (`ngtcp2_transport.c:1472`). The active pointer moves only after init succeeds (`listener_ngtcp2.c:641`), inside `pigeon_connect`, before the connection is returned. `i2d_X509` re-encoding versus Go's raw leaf is fail-closed when the encodings differ; the existing `TestCClientLANUpgrade` path is the evidence that the in-tree self-signed certificate matches, and this pass did not re-run the C suite.
- **Post-swap relay bytes.** The Go client keeps the old carrier's pumps until `lanSwapGrace` (50ms) and will deliver a frame already queued (`cgo_transport.go:82`, `lan_upgrade.go:257`). A frame that fails the record tag aborts the session, which a hostile relay can already do by resetting the relay connection (spec §18). The C client reads only `c->active` (`listener_ngtcp2.c:354`), so after the switch it does not read the relay.
- **cgo `C.malloc(1)` and `cwire_alloc_go_udata`.** A NULL return is not checked (`cgo_transport.go:121`, `cwire/cwire_pigeon.c:51`). Every stream handle would then be nil, and every lookup would alias. This is an out-of-memory failure only.
- **Bearer compare.** `subtle.ConstantTimeCompare` returns immediately when the lengths differ (`auth.go:97`). The attacker learns the token's length, which a wrong guess of another length already reveals. Empty token is the documented open relay.

## 2. Resource limits

"No bound" rows that are exactly 🎯T97.7 are marked there and are not new findings. A bound with no test is marked "no test" and is not, by itself, a finding.

| Site | What happens | Bound | Test |
|---|---|---|---|
| `quicserver.go:127` `tr.Listen(...)` | Raw QUIC listener. `VerifySourceAddress` is unset, so quic-go does not send Retry (`server.go:743`). | No address validation. 🎯T97.7. Handshake itself: `HandshakeIdleTimeout: 30s` at `quicserver.go:131`. | No test for Retry. |
| `quicserver.go:164` `go s.handleConnection(conn)` | One goroutine per connection `Accept` returns, which is after the QUIC handshake. | No cap before the handshake. 🎯T97.7. After accept, `handshaking.take` at `quicserver.go:173` (`MaxHandshaking`, default 256, `relaylimits.go:63`). | `TestRelayHandshakingCeiling`. |
| `quicserver.go:178` `AcceptStream` + `readGreeting` | Greeting bytes. | `GreetingTimeout` (default 10s) and `MaxGreetingSize` (4 KiB), `relaylimits.go:60`. Deadline is not refreshed. | `TestRelayGreetingDeadline`, `TestRelayGreetingSizeCap`. |
| `relayauth.go:159` `time.AfterFunc(relayAuthTimeout, ...)` | Key-proof round trip. Slot taken at `relayauth.go:151`. | 10s, not refreshed. `MaxHandshaking`. | No test of this deadline. Proof rejection: `TestRelayAuthRegisterWithoutKeyRefused`, `TestRelayAuthListenWithoutKeyRefused`. |
| `session.go:132` `MaxInstances` | Registered instances. A dead slot may be replaced and does not consume a new slot. | Default 1024. | `TestHubInstanceCeiling`, `TestRelayInstanceCeiling`. |
| `session.go:186` `parkListen` | Parked listen gauges and the queued session. | `MaxListens` 4096 and `MaxListensPerInstance` (`4 * listenPoolSize`). Released by `matchListen`, `dropListens`, or the error paths. **Not released on dead-instance replacement. Finding L1.** | `TestHubListenCeilings`. L1's test shows the hole. |
| `session.go:238` `matchListen` | A connect waits for a listen. | `MaxWaiters` 1024, `MaxWaitersPerInstance` 64, plus the bridge slot taken before the wait (`quicserver.go:305`). No separate wait timer; the wait ends when the QUIC connection ends (`MaxIdleTimeout` 60s, unless the peer ACKs keep-alives). Spec §18 uses the ceilings as the bound. | `TestHubWaiterCeilings`. |
| `quicserver.go:305` / `webtransport.go:377` `bridges.take` | Admitted connect, held from admission through the bridge. | `MaxBridges` 1024. | `TestRelayBridgeCeiling`. |
| `session.go:439` `pumpPrimary` | First client frame on a bridge. | `FirstMessageTimeout` 10s, one shot. | `TestRelayMatchedSilentClientReleased`. |
| `session.go:347` `AcceptStream` in `bridge` | Forwarded streams, two goroutines each. | quic-go default `DefaultMaxIncomingStreams` 100 (`internal/protocol/params.go:40`). Pigeon does not set `MaxIncomingStreams`. Per bridge, inside `MaxBridges`. | No test of the stream count. |
| `session.go:317` datagram pumps | Datagrams copied through. | QUIC datagram size. No pigeon cap. Count of pumps is four per bridge. | No size test. |
| `webtransport.go:205` HTTP/3 `ListenEarly` | WebTransport UDP listener. Same unset `VerifySourceAddress`. `Allow0RTT` stays false. | No address validation. 🎯T97.7. `HandshakeIdleTimeout` 30s at `webtransport.go:209`. | No Retry test. |
| `http3/server.go:281` `s.connCount.Add(1)` | One goroutine per HTTP/3 connection, no maximum. | No connection cap. 🎯T97.7. | No test. |
| `webtransport.go:235` then `Upgrade` | Handshaking slot taken before `Upgrade`, greeting deadline starts after it returns (`webtransport.go:246`). | `MaxHandshaking`, then `GreetingTimeout` and `MaxGreetingSize`. A stall inside `Upgrade` holds the slot until the QUIC connection ends. | `TestRelayHandshakingCeiling`, greeting tests (shared hub). |
| `webtransport.go:212` `CheckOrigin: return true` | Any Origin may open `/pigeon`. | Bearer token when `PIGEON_TOKEN` is set (`auth.go:97`). Connect is not bearer-gated. | `TestBearerTokenAuthRejectsMismatch`. No Origin test. |
| `webtransport.go:217` `/health`, `/status` | Unauthenticated GET on the WebTransport port. Handlers do not read a body. | No pigeon cap on these requests. The connection cap is the HTTP/3 row above. | `TestHandleHealth`, `TestHandleStatus` (body shape only). |
| `cmd/pigeon/main.go:341` HTTPS diagnostic server | Only when `--domain` is set. | `ReadHeaderTimeout` 10s, `ReadTimeout`/`WriteTimeout` 30s, `IdleTimeout` 60s. No connection cap. Each connection is time-bounded. | No flood test. |
| `cmd/pigeon/main.go:402` `serveDatagramTunnel(..., 2*maxBridges+maxHandshaking)` | TCP tunnel accepts. | Slot channel, `tcptunnel.go:43`. Excess accepts are closed. | No cap test. Round trip: `TestDatagramTunnelRoundTrip`. |
| `cmd/pigeon/tcptunnel.go:111` `SetReadDeadline(now+5min)` | Per tunnel frame. Reset on every header read, including non-empty junk. | 5 minutes, refreshed by any non-empty frame. 🎯T97.7. Zero-length frames close (`tcptunnel.go:116`). `DialUDP` targets the local QUIC listener only (`tcptunnel.go:71`). | `TestDatagramTunnelClosesOnZeroLengthFrame`. |
| `cmd/pigeon/tcptunnel.go:50` accept error | `Sleep(100ms)` and continue. Does not take a slot. | One goroutine, 10 Hz, on accept errors. | No test. |
| `lan.go:174` `go s.handleConn` | LAN accepts. | **No cap. Finding M1.** | `TestLANStalledHeaderHoldsConnection` (this review). |
| `lan.go:179` / `lan.go:188` | 10s context, then `readMessage`. | 10s covers `AcceptStream` only. The read allocates up to 1 MiB and has no deadline. Keep-alive 10s. **Finding M1.** | Same test. Hash and challenge: `TestLANDialChecksOfferedCertHash`, `TestLANWrongChallengeKeepsPendingEntry`. |
| `lan_upgrade.go:62` `lanUpgradeTimeout` | Offer and verify wait. | 10s on both sides. | `TestE2ELANUpgrade` (success path). |
| `relaylimits.go:116` `gauge.take` | Under contention the counter can step past `max` and the excess releases. | The ceiling holds after the release. | Ceiling tests above. |

## 3. Authentication and routing

| Step | What the code does | Result |
|---|---|---|
| First bytes, raw QUIC | `acceptLoop` → handshake → `handleConnection` reads one greeting under `GreetingTimeout` (`quicserver.go:168`). | Unauthenticated until the greeting. Cost of the handshake is 🎯T97.7. |
| First bytes, WebTransport | HTTP/3 request to `/pigeon`, slot, `Upgrade`, same greeting (`webtransport.go:230`). | Same. |
| Instance ID | `validInstanceID`: 1..64 of `[A-Za-z0-9_-]` (`relaylimits.go:133`). Checked on register (when non-empty), listen and connect, both transports. | `TestValidInstanceID`, `TestRelayRefusesInvalidInstanceID`. |
| Bearer | `BearerTokenAuth` after the greeting, before the challenge (`quicserver.go:212`, `relayauth.go` package comment). Empty token is accept-all. Connect does not use it unless `VerifyConnect` is set. | `TestBearerTokenAuthAcceptsMatchingToken`. Spec §5.1. |
| Register, non-empty ID | `challengeRelayPeer` then `verifyRelayAuthProof`: length 64, `InstanceID(S) == id`, X25519 rejects an all-zero share, HMAC equal (`relayauth.go:119`). Role byte `0x01`. | `TestRelayAuthRegisterWithoutKeyRefused`, `TestRelayAuthProofBinding`. Spec §5.3 allows `u8(len)` or the one-byte varint; the code writes a uvarint (`relayauth.go:91`). |
| Register, empty ID | `generateID` is 16 random bytes, hex (32 chars), plus a 32-byte capability (`relayauth.go:194`). No challenge. | `TestRelayAuthAssignedIDNeedsCapability`. |
| Duplicate live register | `cur.ctx.Err() == nil` refuses (`session.go:129`). | `TestHubRegisterRejectsLiveIDHijack`. |
| Dead slot takeover | Allowed. Old `unregister` is pointer-checked and will not cancel the new instance (`session.go:146`). | `TestHubUnregisterOwnershipNoCrossCancel`. Listen slots on the old instance are the L1 hole. |
| Listen, non-owner | `listenOnHub` loads the instance, challenges, and accepts either the stored capability (constant-time compare, length mismatch fails closed) or a role-`0x02` proof (`relayauth.go:214`). | `TestRelayAuthListenWithoutKeyRefused`, `TestRelayAuthAssignedIDNeedsCapability`. |
| Listen, missing ID | Error before the challenge (`relayauth.go:219`). Nothing is parked. | Covered by the refusal tests. |
| Connect | ID check, optional `VerifyConnect`, `get`, bridge slot, `matchListen` on that instance pointer (`quicserver.go:280`). | The bridge is built from the two sessions `matchListen` returned (`quicserver.go:324`), not from a later lookup by ID. |
| Replacement during a listen challenge | `listenOnHub` returns the instance it loaded. If that instance was replaced and its context is done, `parkListen` takes the `ctx.Done` path or the post-send drop (`session.go:197`). The new instance does not receive the old listen. | Read. No cross-wire. |
| Bridge of the wrong peer | A connect that resolved instance A waits on A's channel. B's listens are on B's channel. | Read. No path found that moves one session onto another instance's bridge. |
| TLS to the relay | Nil client `tls.Config` becomes an empty config, so Go uses system roots (`pigeon.go` `quicTLSConfig`, spec §4.1). | `TestGoDefaultTLSRefusesUntrustedRelay`, `TestGoRefusesWrongHost`, `TestGoTrustsGivenCA`. |

`handleRegister` on both transports defers `unregister` and then blocks on the control connection's context (`quicserver.go:232`, `webtransport.go:313`). That is the teardown L1 races.

## 4. cgo boundary

Every `//export` in `cwire/gotransport.go` was read. Go memory passed into C is not retained past the call. C memory allocated for a call is freed on the success and failure paths that this pass followed. `Session.Close` cannot free a session a blocked call is still using: the call holds `life`'s read lock (`cwire/session.go:167`), `Close` takes the write lock (`cwire/session.go:331`), and `pigeon.Session.Close` closes the carrier and waits for pumps before `core.Close` (`api.go:1100`).

| Export or helper | Go memory | C memory | Lengths |
|---|---|---|---|
| `cwireGoSendOnStream` (`gotransport.go:181`) | `unsafe.Slice` of the C buffer, then `copy` into a Go slice before `SendOnStream`. | None allocated. | `n` is the C `size_t`. A huge `n` would allocate. The in-tree sender frames at `PIGEON_MAX_MSG`. |
| `cwireGoSendDatagram` (`gotransport.go:234`) | Same copy-out. | None. | Same. |
| `cwireGoRecvOnStream` (`gotransport.go:193`) | The Go frame is copied into the C buffer only when `len(msg) <= buflen`. | None. | Oversize returns -1 **after** `RecvOnStream` has consumed the frame. In-tree C reads into `SESSION_FRAME_CAP`, defined as `PIGEON_MAX_MSG` (`c/src/session.c:29`), and `readMessage` refuses a larger frame first. A custom transport that returned a bigger slice would drop that one frame and return an error; it would not split it. |
| `cwireGoRecvDatagram` (`gotransport.go:246`) | Same size check, then copy. | None. | `SESSION_DATAGRAM_CAP` on the C side (`session.c:32`). |
| `cwireGoOpenStream`, `AcceptStream` (`gotransport.go:158`, `:169`) | Handle is a C pointer (`C.malloc(1)` in `cgo_transport.go:121`), not a Go pointer. | Freed once in `ReleaseStream` when the map still held it (`cgo_transport.go:247`). | n/a. |
| `cwireGoCloseStream`, `ResetStream` | Lookup under the mutex. A missing handle is a no-op. | Not freed here. `ReleaseStream` frees. | n/a. |
| `cwireGoAbort` (`gotransport.go:263`) | No buffer. | None. | n/a. |
| `cwireGoStaticDH` (`gotransport.go:282`) | `C.GoBytes` copies the peer key. Output is copied into C, then `clear(shared)`. | None. | Fixed `staticKeyLen` (32). A short ECDH result returns -1. |
| `cwireGoLookup` (`gotransport.go:302`) | Peer key copied. Record fields are inline arrays in the C struct (`handshake.go:99`), copied by `*out = *c`, then `freeRecordC` wipes and frees the temporary. The `out` copy is the C handshake's stack record, wiped after the psk is copied (`session_handshake.c:323`). | One `calloc` of the record, freed on the success path and not retained. `recordToC` does not check a NULL `calloc` (out of memory). | Lengths of both static keys, the psk, the instance ID and the relay URL are checked before the copy (`handshake.go:103`). Role and a constant-time compare of the peer key are checked again (`gotransport.go:308`). |
| `Connect` / `Accept` (`handshake.go:151`, `:220`) | Route is `C.CString`, freed by `defer`, and rejected if it contains a zero byte. Identity public key is `C.CBytes` and freed by `identityBox.free` after `cwire_session_connect` returns. | `cwire_session_connect` copies the public key onto the C stack (`cwire_pigeon.c:179`). The noise handshake copies it again (`noise.c:396`) and is freed before `pigeon_session_connect` returns (`session_handshake.c:414`). The DH userdata box is only used during that handshake. | Route ≤ 128 (`handshake.go:158`). |
| `GoTransportRef.Close` (`gotransport.go:123`) | `cgo.Handle.Delete` once; a second `Close` sees a zero handle. | `cwire_free_go_udata` once. | n/a. |
| `Session.Close` (`cwire/session.go:327`) | Write lock waits out calls in `enter`. `pigeon_session_free` runs before the lock is dropped. `ref.Close` runs after, when `s.c` is nil, so a new `enter` does not call C. | Each stream `pigeon_stream_free`d once; datagram allocations `C.free`d once; primary handle released once. | n/a. |

`cwire/cwire.go`'s uvarint helpers pass a Go slice to C for the duration of the call and copy the result out. `TestUvarintMatchesGo` covers them.

No finding in this table. The NULL-malloc note is under "Checked, and not filed".

## 5. LAN upgrade

| Step | Go | C client |
|---|---|---|
| Offer | Backend opens the sealed library stream `\x00pigeon.lan` and sends `{addr, challenge, cert_hash}` (`lan_upgrade.go:65`). Challenge is 32 random bytes. Pending entry is consumed only on `subtle.ConstantTimeCompare` of the challenge (`lan.go:205`). | `try_lan_upgrade` accepts that stream only for the wait, then turns library-stream delivery back off (`listener_ngtcp2.c:583`). No hash: stay on the relay (`listener_ngtcp2.c:604`). Bad JSON: stay on the relay. |
| Pin, before any session data | `lanTLSConfig` installs `VerifyPeerCertificate` over SHA-256 of `rawCerts[0]`. `DialAddr` runs it before `dialLAN` writes `lanVerify` (`lan_upgrade.go:182`). Nil `LANTLS` and a bad hash never dials. | `check_lan_pin` (`ngtcp2_transport.c:1327`) runs from `check_peer_verified` before the greeting write (`ngtcp2_transport.c:1472`). The LAN greeting is the verify body, so the challenge is not sent to an unpinned server. |
| Activate | `swapTransport` runs only after the server writes `ok` (`lan_upgrade.go:208`). A second swap closes the new transport (`lan_upgrade.go:246`). | `c->active` is assigned only after `pigeon_ngtcp2_transport_init` returns 0 (`listener_ngtcp2.c:633`). Init failure frees the LAN object and leaves `c->active` on the relay. The switch is inside `pigeon_connect`, before any caller can read. |
| Hostile offer | The offer is a record on the session stream. A relay that flips bits fails the tag and aborts the session, which spec §18 already allows by reset. The relay does not hold the session keys, so it cannot produce an offer the client will dial. | Same record layer. A missing or bad offer returns without setting `c->lan`. |
| Failed attempt | `handleLANOffer` returns before `swapTransport` on dial, pin, or challenge failure (`lan_upgrade.go:121`). `TestLANWrongChallengeKeepsPendingEntry` shows the pending entry survives a wrong challenge. | `TestCClientLANDialFailsStaysOnRelay`, `TestCClientLANRefusesUnpinnedServer`, `TestCClientNoLANOffer` exist in `c/test/csdke2e`. This pass did not re-run them. |
| Mid-session path change | New streams and datagrams use the new carrier. Keys stay in the C session (`cgo_transport.go:23`). Old carrier pumps run until close, 50ms later. | Reads and writes go through `c->active` (`listener_ngtcp2.c:348`). The relay connection stays open until `pigeon_connect_close` and is not read. |

No finding in this table beyond M1, which is the listener the offer points at, not the decision to switch.

## Test results

Regression tests for the two findings, 2026-12-10, `GOWORK=off`, package `pigeon`. Both exited 1 with the messages quoted under M1 and L1. The copies in the module root were removed. The sources under `docs/audit/regression-2026-12/` carry `//go:build ignore`, so `go test ./...` does not build them.

`GOWORK=off` throughout. The machine's load average was between about 240 and 400 while these ran (other worktrees compiling and testing), so a failure that is a deadline, a missed QUIC dial, or `signal: killed` is reported as that, not as a new defect.

Scoped vet (cv job 1641), packages `.`, `./cwire/`, `./crypto/`, `./pairing/`, `./cmd/pigeon/`: `VET_EXIT=0`.

`go test -count=1` of the same packages (job 1641):

| Package | Result |
|---|---|
| `cwire` | ok, 6.681s |
| `crypto` | ok, 0.976s |
| `pairing` | FAIL, 306.732s. `TestCrossLanguagePairingGoAcceptorSwiftInitiator`: `swift build pairing-peer-swift: signal: killed` |
| `cmd/pigeon` | ok, 3.298s |
| `.` | FAIL, 282.668s. `TEST_EXIT=1` |

Root failures in that run: `TestRelayAuthOwnerReregistersAfterSquat` (WebTransport probe deadline), `TestRelayGreetingSizeCap` (QUIC connection not closed within 3s), `TestSessionCloseIsCleanThroughTheRelay/webtransport` (backend saw `session lost`, want `ErrPeerClosed`), `TestV2SilentConnectionDroppedAtDeadline` (genuine handshake failed), `TestDeliverIncomingStreamExpiresUnmatched` (stream did not park in time), `TestAcceptStreamCancelRaceLeavesNothingParked` (round 44, `Recv` deadline), and five end-to-end tests (`TestE2ESingleClientChat`, `TestE2ERoutedSessions`, `TestE2EDiscovery`, `TestE2EMultiStreamMultiDatagram`, `TestE2EMultiServiceNode`) on deadlines or a handshake error.

`go test -race -count=1` of the same packages did not link in job 1641: the shared Go build cache was missing objects (`open …/go-build/…: no such file or directory`, and `package strings is not in std`) while many other `go` commands were compiling into the same cache. The race run that did execute is cv job 1652:

| Package | Result |
|---|---|
| `cwire` | ok, 8.528s |
| `crypto` | ok, 2.147s |
| `pairing` | FAIL, 303.410s. The same Swift build was `signal: killed`. No other pairing test failed. |
| `cmd/pigeon` | ok, 2.352s |
| `.` | FAIL, 279.672s. `RACE_EXIT=1` |

Root race failures: `TestSessionCloseIsCleanThroughTheRelay/webtransport` (the closing side read `session lost` instead of the peer's close record), `TestV2SilentConnectionDroppedAtDeadline` (handshake failed), `TestE2EGoAwayDrainsThenRefuses` and `TestE2EUnmatchedStreamReset` (`relay did not accept QUIC dials`), and `TestE2ESingleClientChat`, `TestE2ERoutedSessions`, `TestE2EMultiStreamMultiDatagram`, `TestE2EDiscovery`, `TestE2EMultiServiceNode`, `TestE2ELANUpgrade`, `TestE2EMultiClient` on deadlines or `quic dial: context deadline exceeded`. `TestE2ELANUpgrade` got as far as the upgraded session and then missed a datagram receive deadline. It is not a pin failure.

Job 1665 re-ran the two regressions and the two tests that had failed in both suite runs. M1 and L1 failed again with the same messages (`LAN_EXIT=1`, 14.24s, copy line 116; `LISTEN_EXIT=1`, copy line 67). `sed` deletes the `//go:build ignore` line, so those copy lines are the source lines 117 and 68. `TestSessionCloseIsCleanThroughTheRelay` passed in that run. `TestV2SilentConnectionDroppedAtDeadline` failed in 1.79s at `session_v2_test.go:548`, on the genuine `connectV2` that the test runs after it has set the process-wide handshake deadline to 300ms:

```534:536:session_v2_test.go
	const deadline = 300 * time.Millisecond
	prev := handshakeDeadlineNs.Swap(int64(deadline))
	defer handshakeDeadlineNs.Store(prev)
```

`Connect` applies that deadline to the primary stream before the handshake (`api.go:583`). A localhost handshake that misses 300ms under this load returns `session handshake failed`. That is the test's own shortened deadline, not a separate defect, and it was not filed.

`go vet ./...` was not run. It also compiles `c/test/csdke2e`, which links `c/vendor/build/lib`. `make build-vendor-deps` is cv job 1599, started 2026-12-10 23:05. At the last look it was still compiling OpenSSL (`crypto/bio/bio_*.c`). The scoped vet above uses system libsodium via `pkg-config` for `cwire` and does not need that tree.

## What this pass did not cover

- The C record layer, Noise state machine, and the four lows tracked as 🎯T97.11 (`docs/audit/grok-2026-12-c-core.md`). Replay during the Go client's 50ms post-swap tail depends on that layer.
- `c/src/pairing.c` and the body of `pairing/pairing.go` beyond the relay-auth proof, the lookup trampoline, and the QR inputs spec §6.1 requires.
- Swift, Kotlin, TypeScript, and the browser WebTransport client.
- The C LAN suite (`c/test/csdke2e/lan_upgrade_test.go`) and anything else that needs the vendored ngtcp2/OpenSSL/libsodium tree. Job 1599 was still compiling OpenSSL when this note was committed, so `go vet ./...` was not run.
- A live timing attempt of L1 over two real QUIC connections. The reproduction calls the hub in the order `TestHubUnregisterOwnershipNoCrossCancel` already uses.
- Any deployed relay. Nothing was sent off the machine.
- `bullseye.yaml` was not edited. 🎯T97.10 stays for the parent to accept or reject against this note.

## Status (2026-12-11, parent session)

Both findings were confirmed by reading the code at `e8eb406` and are
fixed in the commit that adds this section. The reviewer's two
regression files are replaced by tests in the default suite. Each new
test was run against a build with its defence removed and failed there.

| Finding | Status | Test | Seen red on |
|---|---|---|---|
| M1 verify read has no deadline | Fixed. The verify budget (10 s from accept) covers the stream accept, the read and the confirmation write | `TestLANUnverifiedConnectionClosedAtDeadline` | Read without the deadline: "a stream that stopped inside the length: still open after 8s" |
| M1 verify message up to 1 MiB | Fixed. The message is capped at 1 KiB and refused on its length | `TestLANOversizedVerifyRefused` | Cap restored to 1 MiB: "still open after 8s" |
| M1 no cap on accepted connections | Fixed. At most 32 connections are being verified at once; a further one is closed on accept and existing ones are not evicted | `TestLANUnverifiedConnectionCap` | Cap removed: "a connection beyond the unverified cap: still open after 8s" |
| L1 takeover leaks listen slots | Fixed. `register` drops the displaced instance's queued listens; a listen queued on it later drops itself | `TestHubTakeoverDropsDisplacedListens` | Drop removed: "listen gauge after the takeover = 1, want 0" |

The C client's direct-path tests (`TestCClientLAN*`, tag `csdke2e`)
pass against the changed listener.

Residue:

- A party on the LAN can still fill the 32 slots for 10 seconds at a
  time. A client that is refused stays on the relay, so this delays the
  direct path and does not interrupt a session.
- The LAN listener, like the relay's, completes a QUIC handshake for
  any source address before a limit applies. That is recorded under
  🎯T97.7.
- "Checked, and not filed", spec section 5.4 wipe of `r`: the derived
  relay-auth key and the raw shared secret in `fileIdentity` are now
  cleared after use. The ephemeral private key itself is a
  `crypto/ecdh` value, which Go gives no way to wipe. Recorded under
  🎯T97.11.
- The suite failures the reviewer lists happened at a load average of
  240 to 400 and are deadline misses. They are not rechecked here; the
  full gate runs when the delegates' work is integrated.
