# Pigeon protocol v2

This document specifies the pigeon v2 wire format byte for byte. It is
the only source that the v2 implementation targets (🎯T73.2–🎯T73.13)
cite. Where code and this document disagree, the code is wrong.

v2 replaces every v1 handshake and AEAD construction. It answers the
security audit in `docs/audit/fable-2026-11.md`; section 17 maps each
audit finding to the construction that removes it. Section 16 maps the
pinned design decisions of 🎯T73 to the sections that give their byte
layouts.

Contents:

1. Conventions
2. Primitives
3. Identities and instance IDs
4. Transport framing and the primary stream
5. Relay authentication of register and listen, and connect admission
6. The handshake: Noise_IKpsk2_25519_ChaChaPoly_SHA256
7. Key confirmation
8. Pairing
9. Stored pairing record
10. Session (reconnect)
11. Record layer: streams
12. Record layer: datagrams
13. Closing a session
14. Errors and aborts
15. Version negotiation
16. Pinned decisions and where they are specified
17. Audit findings and the constructions that remove them
18. What v2 does not protect
19. Removed v1 constructs

---

## 1. Conventions

**Roles.** The *initiator* is the endpoint that dials the relay with
`connect:<id>`: the device that scans the QR code when pairing, and the
client when reconnecting. The *responder* is the endpoint that
registers with the relay and parks `listen` connections: the device
that shows the QR code when pairing (v1 called it the *acceptor*), and
the backend when reconnecting. The Noise initiator and responder are
the same endpoints as these roles. Where a role is encoded as a byte:

| Role | Byte |
|---|---|
| initiator | `0x01` |
| responder | `0x02` |

**Byte order.** Every integer that v2 defines is little-endian. That
includes stream numbers, record counters, datagram sequence numbers,
the fragment header, the token expiry, KDF inputs and AEAD nonces. It
matches the counter encoding in Noise's ChaChaPoly nonce. The single
exception is the 4-byte frame length prefix (section 4), which is the
pre-existing transport framing that the relay also uses for its
greetings; it stays big-endian and v2 does not change it.

**Notation.**

- `||` is byte concatenation.
- `LE64(x)`, `LE32(x)` and `LE16(x)` are the 8-, 4- and 2-byte
  little-endian encodings of an unsigned integer.
- `u8` is a single unsigned byte.
- `"text"` is the ASCII bytes of the text, with no terminator and no
  length prefix.
- `0^n` is `n` zero bytes. `empty` is the zero-length byte string.
- Offsets and lengths in tables are in bytes.
- MUST, MUST NOT and SHOULD carry their RFC 2119 meanings.

**Labels used in this document** (all ASCII, no terminator):

| Label | Length | Hex |
|---|---|---|
| `Noise_IKpsk2_25519_ChaChaPoly_SHA256` | 36 | `4e6f6973655f494b70736b325f32353531395f436861436861506f6c795f534841323536` |
| `pigeon/v2` | 9 | `706967656f6e2f7632` |
| `pair` | 4 | `70616972` |
| `session` | 7 | `73657373696f6e` |
| `pigeon/v2/stream` | 16 | `706967656f6e2f76322f73747265616d` |
| `pigeon/v2/datagram` | 18 | `706967656f6e2f76322f646174616772616d` |
| `pigeon/v2/pair-code` | 19 | `706967656f6e2f76322f706169722d636f6465` |
| `pigeon/v2/relay-auth` | 20 | `706967656f6e2f76322f72656c61792d61757468` |
| `EXPORTER-pigeon/v2/relay-auth` | 29 | `4558504f525445522d706967656f6e2f76322f72656c61792d61757468` |

---

## 2. Primitives

v2 uses exactly these primitives. All of them are implemented once, in
the C core on libsodium (🎯T73 decision 6); Go, Swift, Kotlin and
TypeScript call that core.

| Name | Definition | libsodium |
|---|---|---|
| `DH(priv, pub)` | X25519 (RFC 7748). A 32-byte output that is all zero MUST be treated as failure. | `crypto_scalarmult` (returns -1 on all-zero output) |
| `GENERATE_KEYPAIR()` | 32 random bytes from the OS CSPRNG as the private key; public = X25519 base-point multiply | `randombytes_buf`, `crypto_scalarmult_base` |
| `HASH(x)` | SHA-256 | `crypto_hash_sha256` |
| `HMAC(key, msg)` | HMAC-SHA256 (RFC 2104), 32-byte output | `crypto_auth_hmacsha256_*` |
| `ENCRYPT(k, n, ad, p)` | ChaCha20-Poly1305, IETF variant (RFC 8439), 32-byte key, 96-bit nonce `0^4 \|\| LE64(n)`, output `ciphertext \|\| 16-byte tag` with `len(ciphertext) = len(p)` | `crypto_aead_chacha20poly1305_ietf_encrypt` |
| `DECRYPT(k, n, ad, c)` | The inverse of `ENCRYPT`; fails if the tag does not verify | `crypto_aead_chacha20poly1305_ietf_decrypt` |
| `KDF(ikm, info)` | HKDF-SHA256 (RFC 5869) with empty salt and 32-byte output: `PRK = HMAC(0^32, ikm)`, `OKM = HMAC(PRK, info \|\| 0x01)` | built from HMAC |

`KDF` is the v2 record-layer and relay-auth KDF. It is distinct from
the Noise-internal function `NOISE_HKDF` in section 6.2, which takes the
chaining key as its HMAC key. The two are never interchanged.

The library MUST call `sodium_init()` before first use. Every secret
(private keys, DH outputs, chaining keys, cipher keys, the psk, the
pairing secret, derived stream and datagram keys) MUST be wiped with
`sodium_memzero` when it is no longer needed, on every exit path.

No public API takes or returns a raw symmetric key (🎯T73 decision 7).
A session object can only be built from a completed handshake object.

---

## 3. Identities and instance IDs

Each endpoint has one long-term X25519 key pair, its *static key*
(🎯T73 decision 2). It is the Noise static key `s`, the key that the
relay-auth proof (section 5) uses, and the key from which the
endpoint's instance ID is derived. It is held by the platform identity
store (`crypto.Identity` in Go, keychain or keystore elsewhere) and is
never stored inside a pairing record.

The *instance ID* of a static public key `S` is

```
InstanceID(S) = base64url-nopad( HASH(S)[0:16] )
```

where base64url-nopad is RFC 4648 section 5 without `=` padding. The
result is always 22 ASCII characters.

A *relay-assigned* instance ID is one the relay generated for a
`register` with an empty requested ID: 32 lowercase hex characters (16
random bytes). It is not derived from any key. v2 uses relay-assigned
IDs only for pairing (section 8).

An endpoint MUST compute a peer's instance ID from the peer's
authenticated static public key. It MUST NOT take a peer's instance ID
from any wire field.

---

## 4. Transport framing and the primary stream

**Frames.** Every message on a QUIC (or WebTransport) stream is one
*frame*:

| Offset | Length | Field |
|---|---|---|
| 0 | 4 | `L`, the payload length, unsigned 32-bit **big-endian** |
| 4 | `L` | payload |

`L` MUST NOT exceed 1 048 576 (`MaxMessageSize` in `session_gen.go`,
1 MiB). A receiver that reads a larger `L` aborts the session (section
14) without allocating. This holds for every stream, the primary stream
and a peer-opened stream's first frame included; it is not the reset of
one stream that a `RESET_STREAM` is. During a handshake the same length
fails the handshake.

**Primary stream.** The primary stream is the first bidirectional
stream the endpoint opens on its connection to the relay. It carries,
in order:

1. The relay greeting and the relay's replies: `connect:<id>` answered
   by the admission challenge `R` (section 5.5);
   `register[:<token>[:<id>]]` and `listen[:<token>[:<id>]]` answered by
   the instance ID, preceded by the relay-auth challenge and proof where
   section 5.1 requires them.
2. On a connect, handshake message 1 (initiator to relay), which the
   relay holds while the backend decides whether to admit it (section
   5.5). Once the relay has admitted the initiator and matched it to a
   parked listen, it delivers message 1 as that listen's first frame,
   and the initiator's primary stream and the listen's primary stream
   are one end-to-end pipe. It carries message 2 (responder to
   initiator), one frame.
3. Records of the primary stream (section 11.4).

v1's empty "arrival marker" frame is gone: message 1 is the first
frame the responder reads after bridging.

After the relay's challenge, the only cleartext bytes either peer sends
are frame length prefixes, the two ephemeral public keys in the
handshake, stream numbers, record type bytes and datagram sequence
numbers. Nothing else is ever sent unencrypted on a session.

On a register's primary stream, after the ack, the relay sends admit
requests and the backend answers them (section 5.5). Nothing else
travels on it.

### 4.1 Relay TLS

The connection to the relay is QUIC (TLS 1.3). The end-to-end protocol
does not depend on it, but the greeting carries the bearer token and
section 5's proofs, so a client MUST authenticate the relay before it
writes the greeting (🎯T72.2). Every SDK does so by default:

- the relay's certificate chain MUST reach a trusted root, and
- the certificate MUST name the host the client dialled: a DNS name
  (RFC 6125, no partial wildcards), or an IP address SAN when the host
  is an IP literal.

A failure ends the QUIC handshake; nothing is written on the primary
stream. Disabling the checks is an explicit, named choice in every SDK
(`InsecureSkipVerify` in Go's `tls.Config`, `insecure_skip_verify` in C,
`insecureSkipVerify` in Swift and Kotlin), for throwaway development
relays only.

Trusted roots. A caller that names its own trust anchors (Go
`tls.Config.RootCAs`; C `pigeon_tls_config.ca_file` / `ca_pem`; Swift and
Kotlin `RelayTLS.caCertFile` / `caCertPEM`) trusts those and nothing
else; a certificate given there is a trust anchor even when it is not a
CA, which is how a self-signed relay is trusted (the relay writes its
generated certificate with `--cert-out`). Otherwise the platform's roots
apply:

| SDK / platform | Roots |
|---|---|
| Go | `crypto/x509` system roots |
| C, Swift, Kotlin on Apple platforms | the Security framework: `SecTrust` with an SSL policy for the host, so system and user trust settings apply (`c/src/tls_trust_apple.c`) |
| C, Kotlin on Android | the system CA certificates: `/apex/com.android.conscrypt/cacerts` (Android 14 and later), else `/system/etc/security/cacerts`; every file is read, since their names use OpenSSL's pre-1.0 subject hash. User-added CAs and roots the user disabled are not consulted (`c/src/tls_trust_android.c`) |
| C elsewhere (Linux, BSD) | `SSL_CERT_FILE` / `SSL_CERT_DIR`, then the first distribution bundle found (the list Go uses), then `/etc/ssl/certs` as a hashed directory (`c/src/tls_trust_openssl.c`) |
| TypeScript (browser) | the browser's own WebTransport verification, or `serverCertificateHashes` for a development relay |

The vendored OpenSSL's compiled-in default paths point at the build
host and are not used.

---

## 5. Relay authentication of register and listen, and connect admission

Sections 5.1 to 5.4 are the proof of key possession for 🎯T73.10. It stops an
endpoint from registering or parking listens on an instance ID unless
it holds the private key the ID is derived from. It is between an
endpoint and the relay; it is not part of the end-to-end protocol.
The proof is bound to the TLS connection it travels on (section 5.3,
🎯T97.15), so it is accepted only by the relay connection it was made
for.

### 5.1 When the proof is required

- `register` with a non-empty requested instance ID: key proof
  required (sections 5.2 to 5.4).
- `register` with an empty requested instance ID: no challenge. The
  relay assigns a random ID (section 3) and replies at once with the
  ack `id || capability`, where `capability` is 32 random bytes the
  relay keeps with the instance (the *listen capability*).
- `listen` on a key-derived instance ID: key proof required.
- `listen` on a relay-assigned instance ID: the relay sends the same
  challenge `R`, and the endpoint replies with the 32-byte listen
  capability from its register ack instead of `S || tag`. The relay
  compares it with the stored capability in constant time. This binds
  listens on relay-assigned IDs to their registrant.

Only an endpoint that can read its connection's TLS exporter (section
5.3) can make a key proof. Every backend SDK can (Go, and the C core
under Swift and Kotlin). A browser cannot, and the TypeScript SDK only
connects: it never sends `register` or `listen`, so it never sends a
proof.

The relay sends the challenge only after any configured bearer-token
check (`pigeon.Auth.VerifyRegister`) has passed, so an unauthenticated
peer cannot make the relay do key-agreement work. The challenge and
reply round trip has a 10-second deadline; on expiry the relay closes
the connection.

### 5.2 Exchange

All three messages are frames on the primary stream (section 4).

| Step | Direction | Frame payload |
|---|---|---|
| 1 | endpoint to relay | the greeting, e.g. `register:<token>:<id>` or `listen:<token>:<id>` |
| 2 | relay to endpoint | `R`, 32 bytes: the public key of a fresh X25519 key pair `(r, R)` the relay generates for this one challenge |
| 3 | endpoint to relay | `S \|\| tag`, 64 bytes (table below); or, for a listen on a relay-assigned ID, the 32-byte listen capability |
| 4 | relay to endpoint | the instance ID as ASCII, as in v1, or the relay closes the connection with "unauthorized" |

A register with an empty requested ID has no steps 2 and 3; its ack in
step 4 is the assigned ID (32 ASCII hex characters) followed by the
32-byte listen capability.

Step 3 layout:

| Offset | Length | Field |
|---|---|---|
| 0 | 32 | `S`, the endpoint's static public key |
| 32 | 32 | `tag` |

### 5.3 The tag

```
role   = 0x01 for register, 0x02 for listen
id     = the instance ID from the greeting, ASCII, 1..64 bytes
E      = TLS-Exporter("EXPORTER-pigeon/v2/relay-auth", empty, 32)
msg    = role || u8(len(id)) || id || R || S || E
key    = KDF( ikm = DH(s, R), info = "pigeon/v2/relay-auth" )
tag    = HMAC(key, msg)
```

The endpoint MUST abort if `DH(s, R)` is all zero. Because `id` is at
most 64 bytes, `u8(len(id))` is the same single byte as its unsigned
varint (LEB128) encoding; implementations may write either.

**Channel binding.** `E` is 32 bytes of the TLS 1.3 exporter (RFC 8446
section 7.5) of the QUIC connection that carries the greeting, with the
label `EXPORTER-pigeon/v2/relay-auth` (section 1) and a zero-length
context. On WebTransport it is the exporter of the QUIC connection that
carries the WebTransport session. The endpoint computes `E` from its
own side of that connection, after the TLS handshake has completed and
the relay's certificate has been verified (section 4.1); the relay
computes it from its side. Both ends of one TLS 1.3 connection get the
same `E`, and no other connection has it. Neither end ever sends `E`.
If the connection is not TLS 1.3 or the exporter is unavailable, the
endpoint MUST NOT send a proof, and the relay refuses the greeting.

Without `E`, the proof names no relay, and an endpoint uses one static
key at every relay it registers with. A relay X that the endpoint also
uses could then open its own connection to relay Y, send the endpoint
Y's challenge as X's own, and forward the endpoint's answer to Y: Y
would register, or park a listen for, the endpoint's instance ID on X's
connection (ProVerif lemma RC1, `formal/proverif/relayauth.pv`). With
`E`, the answer covers the endpoint's connection to X, and Y's check
uses Y's connection to X, so it fails. `E` binds the connection rather
than a relay name: a relay that serves one certificate for any server
name would let the attacker choose the name, while every TLS
handshake has its own exporter and needs no configuration.

### 5.4 Relay checks

The relay accepts the registration or listen only if every check
passes:

1. `id == InstanceID(S)`.
2. `DH(r, S)` is not all zero.
3. `HMAC(KDF(DH(r, S), "pigeon/v2/relay-auth"), msg)` equals `tag`,
   compared in constant time, where `msg` uses the `E` the relay
   computes from its own side of this connection.

On any failure the relay closes the connection with "unauthorized" and
does not register, replace or park anything. The relay wipes `r` after
step 3 whatever the outcome.

The info label separates this key from every Noise key: Noise mixes DH
outputs only through `NOISE_HKDF` keyed by the chaining key. A relay
that sends an initiator's ephemeral key as `R` therefore learns a MAC
under a key no other part of the protocol uses.


### 5.5 Connect admission

A connect is matched to one of a backend's parked listens only after
the backend has vouched for the connect's handshake message 1, which
carries a challenge the relay chose for this connect (🎯T97.7). A
stranger who knows an instance ID but holds no pairing therefore cannot
occupy a listen or make the backend park a new one, and the relay holds
no admission secret and learns nothing new.

All frames are on primary streams (section 4).

| Step | Direction | Frame payload |
|---|---|---|
| 1 | initiator to relay | `connect:<id>` |
| 2 | relay to initiator | `R`: 32 fresh random bytes, or the connection closes (below) |
| 3 | initiator to relay | handshake message 1; its payload starts with `R` (section 6.7) |
| 4 | relay to backend, on the register's primary stream | admit request: `LE64(seq) \|\| R \|\| message 1` |
| 5 | backend to relay, same stream | verdict: `LE64(seq) \|\| v`, 9 bytes; `v` is `0x01` accept, `0x00` reject |
| 6 | relay | on accept: match a parked listen, deliver message 1 as its first frame, bridge |

`seq` is a per-instance counter the relay chooses; it only pairs a
verdict with its request.

**The relay.**

- It sends `R` only for a registered instance ID; otherwise it closes
  the connection at once (the refusal below). There is no `ok`.
- It allows `FirstMessageTimeout` (default 10 s) from sending `R` for
  message 1, reads at most 512 bytes for it, and requires the exact
  message 1 length for the instance's purpose (section 6.7): 128 bytes
  on a relay-assigned (pairing) instance, 129 to 257 bytes on a
  key-derived (session) instance. Until message 1 has arrived the
  connect holds one of the relay's handshaking slots.
- It sends the admit request and waits `AdmitTimeout` (default 5 s)
  for the verdict with that `seq`. Waiting admit requests are bounded
  per instance and in total (the waiter ceilings, counted
  separately), and so is the queue of requests not yet written to the
  backend; beyond them the connect is refused at once.
- A verdict frame that is not exactly 9 bytes, or whose `seq` no
  request is waiting for, is ignored. A verdict byte other than `0x01`
  is a reject.
- Until it has the verdict it touches no listen and does not count the
  connect against its bridge ceiling.
- **Refusal.** On reject, on no verdict within `AdmitTimeout`, on a
  silent initiator, on a message 1 of the wrong length, and for an
  unknown instance ID, the relay closes the initiator's connection with
  QUIC application error `0x1` and the reason `connect refused`
  (WebTransport: the session's close with the same code and reason).
  The refusals are identical apart from their timing.
- On accept it matches a parked listen as before and delivers message
  1 as the listen's first frame, before any other bridged frame.

**The backend's check** is stateless and costs at most two DH
operations and one record lookup (one DH for a stranger who does not
know the responder's static public key, since `ss` then fails to
decrypt `s`):

- Session instance: run the responder's message 1 processing (section
  6.5) with the backend's static key and the session prologue, keeping
  nothing; require that `s` and the payload decrypt, that the payload
  is `R || RL || route` with this request's `R` and a valid route
  (section 6.7), and that a pairing record with local role responder
  exists for the decrypted initiator static key (section 10, step 3).
- Pairing instance: require that the ceremony is open (the psk not
  consumed, the token not expired, no handshake completed), that
  message 1 is 128 bytes, and that it decrypts under the pairing
  prologue and the responder's static key with a payload of exactly
  `R`. The psk is not needed: psk2 uses it only in message 2.

It answers `0x01` if every check passes and `0x00` otherwise. A request
too short to hold `seq` gets no answer; one with `seq` but no `R` and
message 1 gets `0x00`.

**Afterwards nothing changes.** The responder on the matched listen
processes the same message 1 again in full (section 6.5; two more DH
operations for a genuine connect) and applies every check of sections
6 to 10. It skips `R`, which it cannot know. A relay that skips
admission, admits by itself or forwards a different message 1 gains
nothing it could not do before.

**What the relay learns.** Nothing it did not already know: `R` is its
own, and message 1 is opaque to it (section 18). Which client
connects, and whether a client is paired, stay encrypted to the
backend; the relay sees only that a connect was admitted or refused,
which it saw before as a handshake that did or did not proceed.

**A captured message 1 cannot be replayed.** `R` is inside the payload
that `ss` authenticates, so a message 1 recorded at one connect fails
the check under any other connect's `R`.

**`R` is not bound to the connection.** Unlike the relay-auth proof
(section 5.3), message 1 does not cover a TLS exporter, because a
browser client cannot read one and so the binding could not be
mandatory. A relay that the client connects through can therefore
spend another relay's `R`; section 18 says what that gains.
`formal/proverif/admission.pv` checks the rest of this section: the
backend admits a session message 1 only if a holder of a paired key
made it for that `R` (AD1), and a pairing message 1 carrying a key only
if that key's holder made it for that `R` (AD2).

**No relay.** A transport with no relay (the in-memory test carriers)
supplies its own `R`; the handshake does not depend on its value.

---

## 6. The handshake: Noise_IKpsk2_25519_ChaChaPoly_SHA256

Pairing and reconnect use one handshake (🎯T73 decision 1):
`Noise_IKpsk2_25519_ChaChaPoly_SHA256` exactly as in the Noise Protocol
Framework, revision 34 (https://noiseprotocol.org/noise.html). The
pattern is

```
IKpsk2:
  <- s
  ...
  -> e, es, s, ss
  <- e, ee, se, psk
```

Only the prologue, the psk and the payloads are pigeon's. Nothing else
is varied.

### 6.1 Inputs

| Input | Pairing | Session |
|---|---|---|
| Initiator `s` | initiator's static key pair | initiator's static key pair |
| Initiator `rs` (pre-message) | responder static public key from the QR token | responder static public key from the pairing record |
| Responder `s` | responder's static key pair | responder's static key pair |
| `psk` | 32-byte one-time psk from the QR token | 32-byte pairing secret from the pairing record |
| Prologue purpose | `pair` | `session` |
| Relay instance ID | the ID in the QR token (relay-assigned) | `InstanceID(responder static public key)` |

### 6.2 Noise functions, instantiated

`HASHLEN = 32`, `BLOCKLEN = 64`, `DHLEN = 32`.

```
NOISE_HKDF(ck, ikm, n):           # Noise section 4.3
    t  = HMAC(ck, ikm)
    o1 = HMAC(t, 0x01)
    o2 = HMAC(t, o1 || 0x02)
    o3 = HMAC(t, o2 || 0x03)      # only when n == 3
    return (o1, o2) or (o1, o2, o3)

CipherState: key k (32 bytes or empty), nonce n (u64)
    EncryptWithAd(ad, p) = ENCRYPT(k, n, ad, p); n += 1
    DecryptWithAd(ad, c) = DECRYPT(k, n, ad, c); n += 1 only on success

SymmetricState: ck, h, CipherState
    InitializeSymmetric(name):
        h  = HASH(name)          # name is 36 bytes > HASHLEN
        ck = h
        k  = empty
    MixHash(x):        h = HASH(h || x)
    MixKey(ikm):       ck, k = NOISE_HKDF(ck, ikm, 2); n = 0
    MixKeyAndHash(ikm):
                       ck, th, k = NOISE_HKDF(ck, ikm, 3)
                       MixHash(th); n = 0
    EncryptAndHash(p): c = EncryptWithAd(h, p); MixHash(c); return c
    DecryptAndHash(c): p = DecryptWithAd(h, c); MixHash(c); return p
    Split():           k1, k2 = NOISE_HKDF(ck, empty, 2)
```

The protocol name is the 36-byte label
`Noise_IKpsk2_25519_ChaChaPoly_SHA256`, so the initial
`h = ck = HASH(name) =
7c14c33133d31d72a4e515f79faf585846fa0c2f83a943eccc066c644cdac8c4`.

In every handshake message `k` is already set before the first
encryption (the psk modifier's `MixKey` on `e`, then `es`), so `s` and
every payload are always encrypted. There is no plaintext-payload case.

### 6.3 Prologue

```
prologue = "pigeon/v2" || purpose || relay_instance_id
```

`purpose` is `pair` or `session`; `relay_instance_id` is the ASCII
instance ID from the table in 6.1. There is no length byte: the two
purpose strings differ in their first byte and the instance ID runs to
the end, so the encoding is unambiguous. The prologue is never sent; a
peer that used a different prologue fails to decrypt `s` in message 1.

Example: a session to backend ID `AbCdEfGhIjKlMnOpQrStUv` has the
38-byte prologue `"pigeon/v2" || "session" || "AbCdEfGhIjKlMnOpQrStUv"`.

A responder listener has exactly one purpose. A pairing ceremony
registers its own relay-assigned instance and accepts only `pair`; a
backend's stable instance accepts only `session`. A responder MUST NOT
try a second prologue after a failure.

### 6.4 Initialisation (both sides)

```
InitializeSymmetric("Noise_IKpsk2_25519_ChaChaPoly_SHA256")
MixHash(prologue)
MixHash(responder static public key)      # pre-message "<- s"
```

### 6.5 Message 1: `-> e, es, s, ss`

Initiator, writing:

| Token | Operation |
|---|---|
| `e` | `e = GENERATE_KEYPAIR()`; append `e.pub`; `MixHash(e.pub)`; `MixKey(e.pub)` (psk modifier: with a psk in the pattern, every `e` token also calls `MixKey`) |
| `es` | `MixKey(DH(e.priv, rs))` |
| `s` | append `EncryptAndHash(s.pub)` (48 bytes) |
| `ss` | `MixKey(DH(s.priv, rs))` |
| payload | append `EncryptAndHash(payload1)` |

Responder, reading (`re` and `rs` are the values it reads):

| Token | Operation |
|---|---|
| `e` | `re = bytes 0..32`; `MixHash(re)`; `MixKey(re)` |
| `es` | `MixKey(DH(s.priv, re))` |
| `s` | `rs = DecryptAndHash(bytes 32..80)`; failure aborts |
| `ss` | `MixKey(DH(s.priv, rs))` |
| payload | `payload1 = DecryptAndHash(bytes 80..end)`; failure aborts |

Layout (the payload of one frame):

| Offset | Length | Field |
|---|---|---|
| 0 | 32 | initiator ephemeral public key, cleartext |
| 32 | 32 | encrypted initiator static public key |
| 64 | 16 | tag for the static key |
| 80 | `P1` | encrypted `payload1` |
| 80 + `P1` | 16 | tag for `payload1` |

Total length `96 + P1`.

The psk is not used in message 1 (psk2 places it at the end of
message 2). The responder can therefore read `rs` before it knows which
psk applies, and in a session it looks the psk up by `rs`.

### 6.6 Message 2: `<- e, ee, se, psk`

Responder, writing:

| Token | Operation |
|---|---|
| `e` | `e = GENERATE_KEYPAIR()`; append `e.pub`; `MixHash(e.pub)`; `MixKey(e.pub)` |
| `ee` | `MixKey(DH(e.priv, re))` |
| `se` | `MixKey(DH(e.priv, rs))` (the responder's side of `se` is its ephemeral with the initiator's static) |
| `psk` | `MixKeyAndHash(psk)` |
| payload | append `EncryptAndHash(payload2)` |

Initiator, reading:

| Token | Operation |
|---|---|
| `e` | `re = bytes 0..32`; `MixHash(re)`; `MixKey(re)` |
| `ee` | `MixKey(DH(e.priv, re))` |
| `se` | `MixKey(DH(s.priv, re))` |
| `psk` | `MixKeyAndHash(psk)` |
| payload | `payload2 = DecryptAndHash(bytes 32..end)`; failure aborts |

Layout:

| Offset | Length | Field |
|---|---|---|
| 0 | 32 | responder ephemeral public key, cleartext |
| 32 | `P2` | encrypted `payload2` |
| 32 + `P2` | 16 | tag for `payload2` |

Total length `48 + P2`.

### 6.7 Payloads

All payload fields are fixed binary. A payload whose length is not
exactly what its fields imply aborts the handshake.

**Session, message 1** (`payload1`, initiator to responder):

| Offset | Length | Field |
|---|---|---|
| 0 | 32 | `R`, the relay's admission challenge (section 5.5) |
| 32 | 1 | `RL`, route length, 0..128 |
| 33 | `RL` | route, UTF-8; empty selects the default service |

`P1 = 33 + RL`; message 1 is 129..257 bytes. There is no client
instance ID or device ID field: the responder computes the initiator's
instance ID as `InstanceID(rs)` from the authenticated static key, and
finds the pairing record by `rs`. The backend's admission check
(section 5.5) compares `R`; the responder's handshake skips it.

**Session, message 2** (`payload2`): empty. `P2 = 0`; message 2 is
exactly 48 bytes.

**Pairing, message 1** (`payload1`): `R`, the relay's 32-byte
admission challenge (section 5.5). `P1 = 32`; message 1 is exactly 128
bytes. The responder's admission check compares it; its handshake
skips it.

**Pairing, message 2** (`payload2`, responder to initiator):

| Offset | Length | Field |
|---|---|---|
| 0 | 32 | pairing secret: 32 fresh bytes from the responder's CSPRNG |

`P2 = 32`; message 2 is exactly 80 bytes.

A receiver MUST check the exact frame length before any DH: message 1
is 128 bytes for pairing and 129..257 bytes for session; message 2 is
80 bytes for pairing and 48 bytes for session.

### 6.8 Split and the handshake hash

After message 2 both sides call `Split()`:

| | Initiator | Responder |
|---|---|---|
| send master | `k1` | `k2` |
| recv master | `k2` | `k1` |

These two directional master keys feed the record layer (sections 11
and 12). The Noise transport CipherStates are not used directly. After
`Split()` both sides wipe `ck`, the ephemeral private keys and every
intermediate key. They keep the final handshake hash `h` only while it
is needed for the pairing confirmation code (section 8.5).

---

## 7. Key confirmation

The responder cannot tell a live message 1 from a recorded one. It
therefore treats a handshake as complete only after the first record
the initiator sends after message 2 verifies (🎯T73 decision 4).

- **Initiator.** Immediately after it reads message 2, and before
  anything else, the initiator MUST send the *confirm record*: the
  first record on the primary stream in its direction (section 11.4).
  It is a data record with an empty plaintext, so the frame payload is
  exactly 17 bytes: `0x01 || tag`. The initiator considers the session
  established once message 2 has decrypted; it may open streams and
  send data straight after the confirm record.
- **Responder.** After it sends message 2, the responder reads only the
  primary stream until the confirm record arrives. It does not read
  any other stream (QUIC flow control holds them), drops every
  datagram, and sends no record of its own. If the confirm record
  fails to verify, is not a data record, has a non-empty plaintext, or
  does not arrive before the handshake deadline (section 14), the
  responder aborts. Only once it verifies does the responder hand a
  session to the application (`Listener.Accept`,
  `pigeon_listener_accept`) and begin processing other streams and
  datagrams.

A replayed message 1 yields a fresh responder ephemeral, so the keys
differ from the recorded session's. Producing a valid confirm record
needs `DH(e_i, e_r)` and `DH(s_i, e_r)`, which a replaying relay
cannot compute.

---

## 8. Pairing

### 8.1 Flow

1. The responder (the device showing the QR code) generates a fresh
   32-byte psk, registers at the relay with an empty requested ID, and
   receives a relay-assigned instance ID `P`. It parks listens on `P`.
2. It builds the token (section 8.2) and shows it as a QR code or as
   text to paste.
3. The initiator decodes the token, checks the version and the expiry,
   and dials `connect:P` at the token's relay URL. The relay answers
   with its admission challenge `R` (section 5.5).
4. Both sides run the handshake with purpose `pair`, relay instance ID
   `P`, `rs` = the token's responder static key and `psk` = the
   token's psk. Message 1's payload is `R`; the relay delivers it to a
   parked listen only once the responder has admitted it (the ceremony
   is open and message 1 decrypts under the token). Message 2 carries
   the pairing secret.
5. The initiator sends the confirm record (section 7).
6. Each side derives the confirmation code (section 8.5) and shows it.
   The responder shows it only after the confirm record verifies; the
   initiator only after message 2 decrypts.
7. Each side's user accepts or rejects the code; each side sends its
   verdict record (section 8.6).
8. Each side stores the pairing record (section 9) only if its own
   user accepted and the peer's verdict was accept. Then each side
   sends a close record on the primary stream and closes the
   connection.

The responder stores `rs` from message 1 as the peer static key. The
initiator stores the token's responder static key. Each side computes
the peer instance ID from that key (section 3).

### 8.2 Token (QR) format

Binary layout:

| Offset | Length | Field |
|---|---|---|
| 0 | 1 | token version, `0x02` |
| 1 | 32 | responder static public key |
| 33 | 32 | psk, one-time, 32 random bytes |
| 65 | 8 | expiry, `LE64` seconds since the Unix epoch (UTC) |
| 73 | 1 | `N`, relay instance ID length, 1..64 |
| 74 | `N` | relay instance ID `P`, ASCII |
| 74 + `N` | 1 | `U`, relay URL length, 1..255 |
| 75 + `N` | `U` | relay URL, UTF-8 (e.g. `https://relay.example.com`) |

Total length `75 + N + U`, at most 394 bytes. A decoder rejects a
token whose version byte is not `0x02`, whose lengths are out of range,
or which has trailing bytes.

**Text encoding.** The QR code and any pasted form carry
base64url-nopad (RFC 4648 section 5, no `=`) of the binary token. An
application may embed that text in its own URL; pigeon decodes only
the base64url part. A decoder rejects characters outside the base64url
alphabet and non-canonical encodings.

The token is a bearer secret. It MUST NOT be sent to the relay,
logged, or stored after the ceremony.

### 8.3 Expiry

The initiator rejects an expired token before any network I/O. The
responder enforces its own expiry from the time it minted the token:
at expiry it discards the psk, aborts any handshake in progress and
stops parking listens on `P`. The responder's clock is authoritative. A
responder blocked in a read when the token expires, including a listen
parked before any byte has arrived (when the handshake deadline of
section 14 has not started), is woken at the expiry and fails with the
token-expired error.

### 8.4 Single use

The psk is consumed by the first pairing handshake whose confirm
record verifies. From then on the responder aborts every further
handshake on `P`. A handshake that fails or times out before the
confirm record verifies does not consume the psk (an attacker without
the psk learns nothing from trying). If the user rejects the code, or
the ceremony ends for any other reason, the responder discards the
psk.

### 8.5 Confirmation code

From the final handshake hash `h` (after message 2):

```
c    = KDF( ikm = h, info = "pigeon/v2/pair-code" )
v    = LE64-decode( c[0:8] ) mod 1 000 000
code = v as 6 decimal ASCII digits, zero-padded on the left
```

The bias from the reduction is below 10^-13. `h` covers the prologue,
both static keys, both ephemeral keys, the psk (through
`MixKeyAndHash`) and both encrypted payloads, so the two sides show the
same code only if they ran the same handshake.

The code is defence in depth. The psk and the static keys authenticate
the pairing; the code tells the user that the device in their hand is
the one that paired. An API that confirms the code before it exists
returns an error.

### 8.6 Verdict records

Each side sends exactly one verdict as the next data record on the
primary stream in its direction (record counter 1 for the initiator,
whose counter 0 is the confirm record; counter 0 for the responder).
Plaintext:

| Offset | Length | Field |
|---|---|---|
| 0 | 1 | `0x01` accept, `0x00` reject |

Any other value or length aborts. If either verdict is reject, neither
side stores a record, and the API reports that pairing was rejected.

If the connection fails after one side has stored its record and
before the other has, the records disagree; the next session handshake
fails because the responder has no record for `rs`, and the user pairs
again.

---

## 9. Stored pairing record

Both sides store one record per paired peer, replacing any earlier
record for the same peer static key. Re-pairing overwrites; un-pairing
deletes the record (🎯T73 decision 2). The record holds no private key:
the local static private key stays in the identity store. It does hold
the pairing secret, so platforms store it under OS protection
(Keychain, Android Keystore-wrapped storage, a 0600 file created
atomically).

| Offset | Length | Field |
|---|---|---|
| 0 | 3 | magic `"PGR"` (`50 47 52`) |
| 3 | 1 | record version, `0x02` |
| 4 | 1 | local role in sessions with this peer: `0x01` initiator, `0x02` responder |
| 5 | 32 | local static public key |
| 37 | 32 | peer static public key |
| 69 | 22 | peer instance ID, ASCII, `InstanceID(peer static public key)` |
| 91 | 32 | pairing secret (the session psk) |
| 123 | 1 | `U`, relay URL length, 0..255 (0 permitted on a responder) |
| 124 | `U` | relay URL, UTF-8 |

Total length `124 + U`, at most 379 bytes.

A loader rejects the record if the magic or version differs (v1
records carry version `0x01` and are rejected), if the role byte is
not `0x01` or `0x02`, if the stored peer instance ID differs from
`InstanceID` of the stored peer key, if the local static public key
differs from the identity in use, or if there are trailing bytes. The
peer instance ID is stored only for lookup convenience; it is always
recomputable from the key.

---

## 10. Session (reconnect)

1. The initiator loads its record (local role `0x01`) and dials
   `connect:<peer instance ID>` at the record's relay URL. The relay
   answers with its admission challenge `R` (section 5.5).
2. Both sides run the handshake with purpose `session`, relay instance
   ID = the responder's instance ID, `rs` = the record's peer static
   key on the initiator, and `psk` = the record's pairing secret.
3. The responder, after reading `s` from message 1, looks up the
   record whose peer static key equals `rs` and whose local role is
   `0x02`. If none exists it aborts silently (section 14). Otherwise it
   uses that record's pairing secret as the psk for message 2.
4. Message 1 carries `R` and the route. The backend admits it at the
   relay first (section 5.5); the responder on the matched listen then
   runs steps 2 and 3 again in full. Message 2 has an empty payload.
5. The initiator sends the confirm record. The responder delivers the
   session, with peer ID `InstanceID(rs)` and the route from message 1,
   only after the confirm record verifies (section 7).

Two sessions from one record have unrelated transport keys in both
directions, because each side contributes a fresh ephemeral.

---

## 11. Record layer: streams

### 11.1 Key derivation

Each side holds a *send master* and a *recv master* from `Split()`
(section 6.8). Every stream is identified by its *opener role* `O` (the
role byte of the endpoint that opened it) and its *stream number* `N`
(u64). For that stream:

```
info(O, N) = "pigeon/v2/stream" || O || LE64(N)          # 25 bytes
send key   = KDF( ikm = send master, info = info(O, N) )
recv key   = KDF( ikm = recv master, info = info(O, N) )
```

The opener role is never on the wire. A receiver knows it: a stream
the peer opened has `O` = the peer's role, and a stream it opened has
`O` = its own role. The name of the stream is not an input to any key.

### 11.2 Nonces and counters

Each direction of each stream has a record counter, starting at 0 and
incremented by one per record. The counter is implicit: it is not on
the wire, because a stream delivers records reliably and in order. The
nonce for record number `n` is `0^4 || LE64(n)`, the same construction
as Noise's ChaChaPoly nonce. The receiver advances its expected
counter only after a record's tag verifies.

### 11.3 Record format

| Offset | Length | Field |
|---|---|---|
| 0 | 1 | record type, cleartext |
| 1 | `n` | ciphertext |
| 1 + `n` | 16 | tag |

```
record = type || ENCRYPT( key, counter, ad = type, plaintext )
```

The associated data is the one type byte. The key binds the session,
direction, opener role and stream number; the nonce binds the record's
position; the AAD binds its type.

| Type | Byte | Plaintext |
|---|---|---|
| data | `0x01` | an application message, 0..1 048 559 bytes; or a library body where a section says so |
| close | `0x02` | empty; ends the sender's direction of the stream |

Any other type byte aborts the session. Each record is the payload of
one frame (section 4), except the first record of a non-primary stream
(section 11.5). The largest frame is 1 048 576 bytes, so the largest
application message per data record is 1 048 576 − 1 − 16 =
1 048 559 bytes.

### 11.4 The primary stream

The primary stream (section 4) is stream `O = 0x01` (initiator),
`N = 0`. It has no stream-number header and no open record: its records
start straight after message 2, and both sides derive its keys from
`info(0x01, 0)`. Its records are library messages and are never
delivered to the application.

| Purpose | Direction | Counter 0 | Counter 1 | Counter 2 |
|---|---|---|---|---|
| session | initiator to responder | confirm: data, empty (section 7) | close (section 13) | — |
| session | responder to initiator | close (section 13) | — | — |
| pairing | initiator to responder | confirm: data, empty (section 7) | verdict: data (section 8.6) | close |
| pairing | responder to initiator | verdict: data (section 8.6) | close | — |

Any record on the primary stream that this table does not allow
aborts the session.

### 11.5 Opening a stream

The opener allocates the next number from its own stream counter. Both
sides' counters start at 1 (number 0 belongs to the primary stream)
and increase by one per stream. The opener allocates a number at the
moment it writes the stream's first frame, so numbers arrive in nearly
increasing order. Stream numbers, like the record layer's other
counters, are per session and not per carrier: a stream opened on a
LAN carrier draws from the same counter as one opened through the
relay.

The opener writes the first frame of a new QUIC stream as:

| Offset | Length | Field |
|---|---|---|
| 0 | 8 | stream number `N`, `LE64`, cleartext |
| 8 | 1 | record type `0x01` (data) |
| 9 | `1 + L` | ciphertext of the open body |
| 10 + `L` | 16 | tag |

The open body is record counter 0 in the opener's direction, sealed
with the opener's send key for `(O, N)`:

| Offset | Length | Field |
|---|---|---|
| 0 | 1 | `L`, name length, 1..64 |
| 1 | `L` | stream name |

The first frame is `26 + L` bytes. Every later frame on the stream, in
either direction, is a plain record (section 11.3). The other
direction's counter 0 is an ordinary data record.

**Names.** An application name is 1..64 bytes of UTF-8 that contains
no `0x00` byte. A name whose first byte is `0x00` is reserved for the
library; the reserved names are `0x00 || "pigeon.enumerate"`,
`0x00 || "pigeon.lan"` and `0x00 || "pigeon.goaway"`. Because the name
travels only inside the sealed open record, every reserved-name
signal, go-away included, is authenticated. A sender refuses a name
that is empty, longer than 64 bytes, or not valid; it returns an error
and sends nothing. A receiver aborts the session on an open body whose
length or name is invalid. A valid name that the receiver's stream
policy does not admit is refused with a QUIC stream reset.

### 11.6 Seen-stream-number rule

The receiver rejects any stream number it has already seen from the
peer (🎯T73 decision 5). It tracks the peer's numbers with the same
sliding-window state as datagrams (section 12.4) but with a window of
1024: `top` (u64) and a 1024-bit bitmap. For an incoming first frame
with number `N`:

1. If `N == 0` or `N == 2^64 − 1`, abort the session.
2. If `N <= top` and `top − N >= 1024`, abort the session (too old;
   treated as seen).
3. If `N <= top` and bit `top − N` is set, abort the session
   (duplicate).
4. Derive the recv key for `(peer role, N)` and decrypt the open
   record. If the tag fails, abort the session.
5. Only now mark `N` as seen (the commit step of section 12.4 with
   window 1024). The check and the mark happen under one lock, or the
   mark repeats the checks and aborts if they now fail.

An honest opener never trips rules 2 or 3: QUIC's concurrent-stream
limit keeps reordering of first frames far below 1024.

### 11.7 Close, truncation and reset

- **Close.** A sender ends its direction of a stream by sending a close
  record (empty plaintext) and then a QUIC FIN. A receiver that reads a
  verified close record reports a clean end of stream (`io.EOF` in
  Go). A stream is fully closed when both directions have closed.
- **Data after close.** Any bytes after a close record in the same
  direction abort the session. A close record with a non-empty
  plaintext aborts the session.
- **Truncation.** A FIN, or the end of the stream in the middle of a
  frame, without a preceding verified close record is a *truncation*.
  The receiver reports a distinct truncation error for that stream,
  never a clean end of stream. A truncation does not by itself abort
  the session.
- **Reset.** A QUIC RESET_STREAM is an abort of the stream. The
  receiver reports a reset error, distinct from both clean end and
  truncation. A reset carries no authenticated meaning; the relay can
  inject one, as it can drop any traffic.
- **Stop.** A QUIC STOP_SENDING is a receiver saying it will read no
  more of a stream: its application closed the stream without reading it
  to its end. It ends the *sender's* direction only. The sender's sends
  fail; what the stopping side itself sent (its close record and FIN,
  which it sends before it stops reading) is unaffected, and the sender
  reads it as the clean end the close record makes, not as a reset or a
  truncation. A stop frees the stream's place in the peer's allowance of
  streams once the sender has answered it, whether or not the sender had
  anything more to say. A relay MUST pass a receiver's stop on to the
  sender's stream at once, not at the sender's next frame (it stops
  reading the sender's stream), and MUST keep forwarding the other
  direction until it ends. A stop carries no authenticated meaning
  either; the relay can inject one, as it can drop any traffic.
- A stream that ends before its first frame is complete is discarded
  without delivery and without affecting the seen-number state.

### 11.8 Authentication failure

A stream record whose tag fails to verify aborts the whole session
(section 14). On a reliable stream a bad tag means tampering; there is
no retry.

### 11.9 Counter exhaustion

A sender MUST NOT use record counter `2^64 − 1` or stream number
`2^64 − 1`. When the next value would be `2^64 − 1`, the send or open
call returns an exhaustion error and sends nothing; the application
closes the session and reconnects. A receiver aborts on a record that
would need counter `2^64 − 1`. v2 has no rekeying: a fresh handshake
gives fresh keys.

Send-side counters (stream numbers, per-stream record counters, the
datagram sequence) are taken atomically, so concurrent callers never
share a value.

---

## 12. Record layer: datagrams

### 12.1 Key

```
datagram send key = KDF( ikm = send master, info = "pigeon/v2/datagram" )
datagram recv key = KDF( ikm = recv master, info = "pigeon/v2/datagram" )
```

One datagram key per direction per session, shared by all datagram
channels; the channel ID is inside the plaintext.

### 12.2 Wire layout

Each QUIC DATAGRAM frame payload (or WebTransport datagram) is:

| Offset | Length | Field |
|---|---|---|
| 0 | 8 | sequence number `q`, `LE64`, cleartext |
| 8 | 16 + `m` | ciphertext of the datagram plaintext |
| 24 + `m` | 16 | tag |

```
datagram = LE64(q) || ENCRYPT( datagram send key, q, ad = LE64(q), plaintext )
```

The nonce is `0^4 || LE64(q)`, and the AAD is the same 8 sequence
bytes. The sender's sequence starts at 0 and increases by one per
datagram, across all channels.

### 12.3 Plaintext layout

The channel ID and the fragment header are inside the plaintext
(🎯T73 decision 5):

| Offset | Length | Field |
|---|---|---|
| 0 | 8 | channel ID, `LE64`, not 0 (0 is reserved) |
| 8 | 4 | message ID, `LE32` |
| 12 | 2 | part index, `LE16` |
| 14 | 2 | part total, `LE16`, at least 1 |
| 16 | `m` | payload chunk |

Rules, checked after the tag verifies:

- `total == 1` is a whole message: `index` MUST be 0 and `message ID`
  MUST be 0.
- `total >= 2` is one part of a split message: `index < total` and
  `message ID != 0`. The sender allocates message IDs from a
  per-session u32 counter that starts at 1 and skips 0 on wrap; a
  message ID only groups parts, and uniqueness within the reassembly
  timeout (`FragmentTimeoutMs`) is enough.
- A plaintext shorter than 16 bytes, or one that breaks these rules, is
  dropped.
- A datagram for a channel ID the receiver has not declared is dropped.

As in v1, the library delivers each part as it arrives (message ID,
index, total, payload) and does not reassemble. A message needs at
most 65 535 parts.

### 12.4 Replay window

The receiver keeps a 64-entry sliding window per session:

```
state:  top    : u64 = 0
        bitmap : u64 = 0      # bit i set  <=>  sequence (top - i) was accepted

check(q):                     # before decryption; never changes state
    if q == 2^64 - 1:            reject
    if q > top:                  pass
    d = top - q
    if d >= 64:                  reject        # too old
    if bitmap & (1 << d) != 0:   reject        # duplicate
    pass

commit(q):                    # only after the tag has verified
    if q > top:
        s = q - top
        if s >= 64: bitmap = 0
        else:       bitmap = bitmap << s
        bitmap = bitmap | 1
        top = q
    else:
        bitmap = bitmap | (1 << (top - q))
```

The receive procedure is: `check(q)`; on reject, drop. Decrypt; on tag
failure, drop with state unchanged. Then `commit(q)`. `check` and
`commit` run under one lock, or `commit` repeats `check` and drops the
datagram if it now fails, so two copies decrypted concurrently cannot
both be accepted. The initial state accepts sequence 0 once. Shifts by
64 or more are written as the explicit branch above, never as a shift
expression.

Replay and sequence state change only after the tag verifies (🎯T73
decision 5). A forged datagram therefore never disturbs the next
genuine one.

### 12.5 Failure and exhaustion

A datagram that fails `check`, fails to decrypt, or has an invalid
plaintext is dropped silently and counted; it never aborts the
session. A sender MUST NOT use sequence `2^64 − 1`; when the next
sequence would be `2^64 − 1`, sending a datagram returns an exhaustion
error. Before key confirmation the responder drops every datagram
(section 7).

**One channel's receive never consumes another channel's datagram.** A
receiver that reads the datagrams of one channel may draw a valid
datagram of another declared channel first. The library keeps it for
that channel's receiver and reads on. It holds at most 16 such parts per
channel (`PIGEON_SESSION_DATAGRAM_QUEUE`); when a channel's queue is full
it drops that channel's oldest part and counts it with the other drops,
as a full transport queue does. A receive of any channel returns the held
parts first, in arrival order. A datagram of an undeclared channel is
dropped, not held. Receivers of different channels may run on different
threads. One of them at a time reads the transport; the others wait
behind it and are woken when it holds a part, when it finishes and on an
abort, and each re-checks the held parts every time it is woken. A
receiver therefore never blocks in the transport while its own channel's
part is already held, and an abort ends every waiting receiver.

### 12.6 Sizes

`MaxDatagramPayload` is 1200 bytes per QUIC datagram. The overhead is
8 (sequence) + 16 (plaintext header) + 16 (tag) = 40 bytes, so the
payload chunk per datagram is at most 1160 bytes. When the transport
reports a smaller maximum, the sender sizes chunks from that maximum.

---

## 13. Closing a session

To close a session gracefully, an endpoint sends a close record on the
primary stream in its own direction, then closes the QUIC connection
with application error code `0x0` and an empty reason. A peer that
reads a verified close record on the primary stream reports a clean
session close. A connection that ends without one is reported as a
lost session, never as a clean close. Streams still open at that point
end with their own truncation errors unless they were closed.

**Between the close record and the connection close.** A QUIC connection
that closes discards the stream data its far end's application has not
read yet, and a relay's application reads a stream some time after the
data arrives, so a connection closed right after the close record can
take the record with it: the peer then sees a lost session although the
close was clean. An endpoint therefore sends its close record, ends its
primary stream (FIN), and then waits, for at most one second, before it
closes the connection (`CLOSE_LINGER_MS` in the C transport, which the C,
Swift and Kotlin SDKs close through; `closeLinger` in the Go SDK;
`SESSION_CLOSE_LINGER_MS` in the web SDK):

- an endpoint that closed first waits for the peer's answer: the peer's
  close record and FIN on the primary stream. That answer exists only if
  the peer read this endpoint's record;
- an endpoint that closed in answer to the peer's close record waits for
  the connection to be closed by the other end (the relay closes it once
  the first closer has left and it has read this endpoint's stream to its
  end). Which of the two an endpoint is does not depend on the order in
  which the two FINs arrive (a relay forwards a close record and the FIN
  that follows it as separate packets): the endpoint that had already
  received the peer's close record answered.

The wait ends early when the condition holds or the connection is closed
or broken, and never takes place on an abort (section 14), which closes
the connection at once. An SDK does it wherever its connection is
closed, so an application that closes a session and then frees it gets
it without calling anything else. A peer that sees the connection end
without a close record cannot tell a closer that did not send one from one
whose record did not get through; it reports a lost session (section 14)
either way, and a close record that does arrive is verified like any
other.

---

## 14. Errors and aborts

To *abort* is to stop processing, wipe the session's keys, and close
the QUIC connection with application error code `0x1` and an empty
reason. An abort sends no explanation to the peer: v2 has no
"rejected" message and no reason string, so a responder is not an
oracle for which records it holds. Error names below are descriptive;
each SDK uses its own idiom.

| Condition | Action | Reported as |
|---|---|---|
| Frame length over 1 MiB | abort | protocol error |
| Message 1 or 2 has the wrong length for its purpose | abort | handshake failure |
| Any DH output is all zero | abort | handshake failure |
| `s`, or a payload, fails to decrypt | abort | handshake failure |
| Payload fields out of range or with trailing bytes | abort | handshake failure |
| Session: no record for `rs` with local role responder | abort | (responder) unknown peer; (initiator) handshake failure |
| Pairing: psk consumed or expired | abort | handshake failure (initiator); token used or expired (responder) |
| Handshake not complete, including the confirm record, within the deadline (default 10 s; on the responder from the first byte it reads after its listen is parked, since the relay does not signal a match; on the initiator from the relay's admission challenge) | abort | timeout |
| Relay: no message 1 within `FirstMessageTimeout`, message 1 of the wrong length, the backend rejects it, no verdict within `AdmitTimeout`, a malformed verdict, or an unknown instance ID (section 5.5) | the relay closes the initiator's connection, code `0x1`, reason `connect refused`; no listen is touched | (initiator) handshake failure |
| Backend: an admit request whose message 1 fails the check (section 5.5) | verdict `0x00`; no state kept | (backend) nothing |
| Confirm record missing, malformed, or fails to verify | abort | handshake failure |
| Stream or primary record tag fails | abort | authentication failure |
| Unknown record type; close with non-empty plaintext; data after close; unexpected primary data record | abort | protocol error |
| Stream number 0, `2^64 − 1`, duplicate or too old | abort | protocol error |
| Invalid open body or name | abort | protocol error |
| Name not admitted by local stream policy | QUIC reset of that stream | (opener) reset |
| FIN or end of stream without close record | that stream only | truncation |
| RESET_STREAM from the peer or relay | that stream only | reset |
| STOP_SENDING from the peer or relay | sends on that stream fail; its receive is unaffected | (sender) send fails |
| Datagram rejected by the window, failed tag, bad plaintext, unknown channel | drop | (counter only) |
| Counter would reach `2^64 − 1` | refuse the send or open | exhaustion |
| Verdict reject, or invalid verdict | no record stored; abort if invalid | pairing rejected |
| Connection lost without a primary close record | end session | session lost |

A failed handshake is never retried with the same ephemeral key. A new
attempt is a new connection and a new handshake.

**Idle timeout (silent peers).** Every endpoint advertises a QUIC
`max_idle_timeout` of 60 s, and the relay and the LAN server send a
keep-alive PING every 10 s (the Go relay, LAN server and Go client set
`MaxIdleTimeout` 60 s and `KeepAlivePeriod` 10 s; the C transport sets
`max_idle_timeout` to `PIGEON_NGTCP2_IDLE_TIMEOUT_MS`, 60 000 ms). A
healthy idle session therefore never reaches the bound. A peer or relay
that stops sending ends the connection after 60 s of silence, and every
read blocked on it fails as *session lost* (the last row of the table);
without a bound a silent peer would hold the connection for ever. QUIC
applies the smaller non-zero value of the two endpoints, so a peer that
advertises 0 (no timeout) does not remove it. The handshake deadline
(10 s) and the token expiry (section 8.3) are shorter, independent
bounds on their own waits.

---

## 15. Version negotiation

There is none. v2 speaks only v2.

- The prologue begins with `pigeon/v2`. A peer running any other
  protocol, or a later version that changes the prologue, fails to
  decrypt `s` in message 1 and is aborted. A future v3 changes the
  prologue string, so a cross-version handshake fails closed instead
  of downgrading.
- A v1 client's `auth_request`, or a v1 pairing `hello`, has the wrong
  length or fails to decrypt as message 1 and is aborted.
- Tokens and stored records carry version byte `0x02`. Anything else
  is rejected; v1 records (version `0x01`) are not migrated, and users
  pair again.

---

## 16. Pinned decisions and where they are specified

| 🎯T73 decision | Specified in |
|---|---|
| 1. One handshake, `Noise_IKpsk2_25519_ChaChaPoly_SHA256`, implemented once in C on libsodium; ChaCha20-Poly1305 replaces AES-256-GCM | sections 2, 6 (message layouts 6.5, 6.6) |
| 2. One long-term X25519 static key per endpoint; pairing psk and responder static key from the QR; fresh 32-byte pairing secret in message 2; both sides store {peer static key, pairing secret}; reconnect with psk = pairing secret; un-pairing deletes the record | sections 3, 6.7, 8.2, 9, 10 |
| 3. Route, device identity and activation data in encrypted payloads; prologue = `pigeon/v2` \|\| purpose \|\| relay instance ID | sections 6.3, 6.7 |
| 🎯T97.7: a connect occupies a listen only after the backend admits its message 1, which carries the relay's fresh challenge `R` first in its payload | sections 4, 5.5, 6.7, 8.1, 10, 14 |
| 🎯T97.15: the relay-auth tag covers the TLS exporter of the connection it is sent on, so a relay accepts only a proof made on a connection to it | sections 1, 5.3, 5.4 |
| 4. Responder established only after the first initiator transport record verifies; nothing delivered before | section 7 |
| 5. Split gives two directional masters; stream key = KDF(master, `pigeon/v2/stream` \|\| opener role \|\| u64 stream number); receiver rejects seen numbers; name inside the first sealed record; record type in the AAD; FIN without close is an error; datagrams with their own key, explicit u64 sequence, 64-entry window; channel ID and fragment header inside the plaintext; replay state changes only after the tag verifies | sections 6.8, 11, 12 |
| 6. The C core is the only handshake and AEAD implementation | section 2 |
| 7. No public API takes raw keys; no plaintext session mode | sections 2, 4, 11.4 |

---

## 17. Audit findings and the constructions that remove them

Finding IDs refer to `docs/audit/fable-2026-11.md`.

| Finding | v1 defect | v2 construction that makes it impossible |
|---|---|---|
| H1 | Session keys came from a client-chosen nonce alone; `auth_request`/`auth_ok` were plaintext; a recorded session replayed to the backend was accepted, and the backend re-used keys and nonces | Every session's keys come from both sides' fresh ephemerals (`ee`, `se`, section 6.6), so a replayed message 1 meets a new responder ephemeral and new keys. The responder delivers nothing until the confirm record verifies (section 7), which needs the initiator's ephemeral and static private keys. No backend reply is ever sealed under a recorded session's keys. | <!-- claim: fresh-ephemerals-in-session-keys, replay-never-accepted -->
| H3 | C keyed each stream from its name alone, so a repeated name reused key and nonce sequence | Stream keys derive from opener role and a stream number that the opener never reuses and the receiver refuses to see twice (sections 11.1, 11.5, 11.6). The name is not a key input. Two streams with one name have unrelated keys. | <!-- claim: stream-keys-distinct -->
| H4 | Swift's public initialiser keyed both directions with one key | No API accepts raw keys (section 2). Send and recv keys always come from the two distinct `Split()` outputs (section 6.8), and a session can only be built from a completed handshake. | <!-- claim: session-only-from-handshake, no-raw-key-api -->
| M1 | A 239-byte stream name made Go's key derivation fail, which returned a nil channel, which meant plaintext | The name is not a KDF input (section 11.1). Names over 64 bytes are refused with an error before anything is sent (section 11.5). There is no unencrypted session mode to fall back to (section 4). | <!-- claim: stream-name-limits -->
| M2 | The SAS commitment was one-sided; an attacker who knew the token could finish one leg, grind codes, and pair as the middle | Pairing is authenticated by the QR psk and the responder's static key, not by the code. Impersonating the responder needs its static private key (`es`, `ss`, `se`); completing as an initiator needs the psk, which the relay never sees (sections 6, 8). The code comes from the final handshake hash after every input is fixed (section 8.5), so there is nothing to grind against. | <!-- claim: pairing-needs-token-psk, responder-impersonation-needs-static-key -->
| M3 | `instance_id` came from the wire and could be rewritten; `identity_pub` was discarded | Each side computes the peer instance ID from the authenticated static key (sections 3, 8.1, 9). The relay instance ID is bound into the prologue (section 6.3). The static key is the identity, and it is what both sides store. | <!-- claim: peer-id-from-authenticated-key -->
| M4 | The datagram fragment header was outside the AEAD | The channel ID and fragment header are inside the sealed plaintext (section 12.3). The only cleartext is the sequence number, which is also the AAD and the nonce (section 12.2). | <!-- claim: datagram-header-sealed -->
| M5 | The route in `auth_request` was plaintext and unbound | The route is inside the encrypted message 1 payload (section 6.7), and the payload's ciphertext enters the handshake hash that message 2's tag covers. | <!-- claim: route-secret -->
| M6 | No authenticated end of stream; `goaway` was acted on from a plaintext header | Records carry their type in the AAD; a close record ends a stream and a FIN without one is a truncation error (section 11.7). Reserved names, go-away included, travel only inside the sealed open record (section 11.5). Session close is a sealed record on the primary stream (section 13). | <!-- claim: record-clean-close, reserved-names-sealed, session-close-authenticated -->
| M7 | Four ports advanced replay state before checking the tag; Swift trapped on `seq + 1` overflow | One implementation, in the C core (section 2). Replay and counter state change only after the tag verifies (sections 11.2, 11.6, 12.4). Sequence `2^64 − 1` is rejected before any arithmetic, so no increment can overflow (sections 11.9, 12.4). | <!-- claim: record-window-authentic-only, counters-never-overflow, one-implementation -->
| M9 | TS used one strict channel for all streams and datagrams, with plaintext unbound names; the salt/ack handshake had no acceptor | TS runs the C core as WebAssembly (decision 6, 🎯T73.9). Each stream has its own key and a sealed name (section 11); datagrams have their own key (section 12). The salt/ack handshake does not exist in v2 (section 19). | <!-- claim: typescript-runs-c-core -->

---

## 18. What v2 does not protect

v2 protects the content and integrity of pairing and session traffic
against the relay and the network. It does not protect:

- **Metadata the relay sees.** Instance IDs (in the greetings, and the
  responder's static public key during relay authentication), network
  addresses and their changes, connection times, the size, timing and
  direction of every frame and datagram, the number of streams, stream
  numbers, record types (so the relay sees when a stream closes),
  datagram sequence numbers, and which connections are pairing
  ceremonies (relay-assigned hex IDs, and 128-byte versus
  129-byte-or-more message 1). The initiator's static key is
  encrypted, so the relay does not learn which paired client connects
  except through network metadata; connect admission (section 5.5)
  shows it only whether the backend admitted a connect. <!-- claim: relay-sees-metadata -->
- **Availability.** The relay or the network can drop, delay, reset
  or truncate anything. v2 turns that into errors (truncation, reset,
  timeout, session lost); it cannot prevent it. An honest relay bounds
  what other peers can hold (`pigeon.RelayLimits`): a new connection
  has `GreetingTimeout` (10 s) to send a greeting of at most
  `MaxGreetingSize` (4 KiB), and at most `MaxHandshaking` connections
  may be in the greeting or key-proof phase at once; instances, parked
  listens (per instance and in total), connects waiting for a listen
  (per instance and in total) and admitted connects each have a
  ceiling, beyond which requests are refused rather than queued; every
  role on both transports checks the instance ID (1 to 64 base64url
  characters). Each source (an IPv4 address or an IPv6 /64) may hold
  at most `MaxPerSource` connections that have not yet passed their
  key proof or admission, and both listeners validate a source address
  with a QUIC Retry before doing any handshake work for it. A connect
  occupies a backend's listen only after the backend has admitted its
  message 1 (section 5.5), so a stranger can no longer hold listens by
  connecting and staying silent or sending garbage. What remains: <!-- claim: stranger-holds-no-listen, relay-greeting-bounded, relay-ceilings, relay-instance-id-validated, relay-per-source-limit, relay-validates-source-with-retry, availability-errors-not-silence, availability-not-protected -->
  - A relay the backend is registered with can still deny service;
    nothing here changes that. <!-- claim: relay-can-deny-service -->
  - **Admission is not bound to the relay connection (accepted).** A
    relay X that a client connects through (whether or not the backend
    uses X) can open its own connect to the backend's instance at
    relay Y, give the client Y's challenge `R` as its own, and forward
    the client's message 1 to Y. The backend admits it, and Y matches
    one of the backend's parked listens to X's connection. What X
    gains: one connect admitted at Y, holding one of the backend's
    listens there, for each genuine connect the client makes through X
    (`formal/proverif/admission.pv`: AX1 shows the trace, AX2 the
    bound, since Y's `R` is fresh per connect). What it does not gain:
    any data, a pairing or a session. Message 2 and everything after
    are keyed by the client's ephemeral and static keys (and, for a
    session, the pairing secret), which X never has, so X can only
    forward the client's traffic, as any relay can, or let the listen
    time out. Binding `R` to the TLS connection would remove this, but
    a browser client has no TLS exporter, so the binding could not be
    mandatory, and an optional one would not stop X. <!-- claim: admission-not-bound-to-relay-connection -->
  - Each attempt on a known instance ID costs the backend one small
    frame on its control stream and one or two DH operations (one
    when the attacker does not know the backend's static public key),
    plus a record lookup. Per-source limits bound one address; a flood
    from many validated addresses can still exceed an instance's
    pending-admit ceiling and crowd out its clients. Only relay-side
    verification would stop that, and it would give the relay a
    stable per-client identifier, a group secret to redistribute, a
    shared clock or client-held tickets, all rejected. <!-- claim: many-source-flood-crowds-out-clients -->
  - The existence oracle is unchanged: an unknown instance ID is
    refused at once, a registered one gets a challenge. <!-- claim: instance-existence-oracle -->
- **The relay connection itself.** TLS verification of the relay
  (audit H2) protects the bearer token and relay authentication; v2's
  end-to-end guarantees do not depend on it, but relay admission does. <!-- claim: e2e-independent-of-relay-tls -->
- **The token in transit.** Whoever holds the QR token before it is
  used or expires can pair as themselves. The confirmation code lets
  the users notice, if they compare it. <!-- claim: token-holder-pairs-unless-compared -->
- **Route secrecy after a later key compromise.** Message 1's payload
  is encrypted under keys from `es` and `ss` only. Someone who records
  message 1 and later learns the responder's static private key can
  read the route. Transport data keeps forward secrecy, because it
  also depends on `ee` and `se`. <!-- claim: route-exposed-by-responder-key -->
- **Compromise of an endpoint.** An attacker with a device's static
  private key and its pairing records can impersonate that device to
  its peers until they delete the records. With only one of the two
  they cannot complete a session handshake. <!-- claim: endpoint-compromise-impersonation, one-of-two-secrets-cannot-handshake -->
- **Memory safety of the C core.** Every SDK runs the same C handshake,
  record layer, decoders and ngtcp2 transport, so a memory-safety bug
  there affects all of them. Fuzzing under sanitizers (🎯T73.12) is the
  mitigation; v2 does not remove the risk by construction. <!-- claim: c-core-memory-safety -->
- **Host-side attacks.** Side channels, debuggers, malicious
  peripherals and anything with access to process memory are out of
  scope, as in `docs/DESIGN.md` section 2. <!-- claim: host-side-and-application-out-of-scope -->
- **Application-level authorisation.** v2 tells the application which
  paired peer it is talking to; what that peer may do is the
  application's decision. <!-- claim: session-reports-authenticated-peer -->

---

## 19. Removed v1 constructs

None of these exist in v2, in any SDK:

- `auth_request` / `auth_ok` activation, the client-chosen 16-byte
  session nonce, and the plaintext device ID and route.
- The JSON pairing exchange (`hello`, `welcome`, `reveal`, `confirm`),
  the SAS commitment (`pigeon-sas-commit`), base64-in-JSON fields, and
  the `pairing-confirmation` code derivation from sorted public keys.
- The salt/ack session handshake in Swift, Kotlin and TS.
- AES-256-GCM, the 8-byte sequence prefix on stream records, and keys
  derived from `pigeon/v1/stream:<name>` or `pigeon/v1/datagram`.
- The plaintext `[varint name-len][name]` stream header.
- The outer `0x00` / `0x40` datagram prefix and the cleartext fragment
  header.
- Pairing records that store a local private key (`PGR` version 1).
- The empty "arrival marker" frame and every no-AEAD (pairing-mode)
  session path.
