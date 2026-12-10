# Security audit — pigeon C core, 2026-12-10

**Tree:** `t3/c-core-security-review` (this commit adds the report).
**Auditor:** Grok 4.7, xhigh. Second pass, C core only. Trial: the first whole-repo pass did not build or fuzz. This pass wrote none of the product code.
**Target:** 🎯T97.10. Scope is `c/src` and `c/include` against `docs/protocol-v2.md` sections 6–12 and 16–17, plus the section 14 error rows those sections point at. Product code was not changed. Nothing was sent to a deployed relay.
**Not repeated:** `docs/audit/fable-2026-11.md` (H1–H7, M1–M12, all marked fixed) and `docs/audit/grok-2026-12.md` (L1, the TCP tunnel, since fixed). Line numbers below are from this tree, not from `41197f5`.

## Summary

The Noise_IKpsk2 handshake, the pairing token and record codecs, and the record layer agree with the specification on the checks that keep a hostile relay from reading or altering traffic. Lengths are checked before DH. Replay state moves only after the tag verifies. A failed handshake is wiped and is not retried with the same ephemeral. There is no high finding and no medium finding.

Four low findings. The one that the specification is sharpest about: after a session exists, a frame length above 1 MiB kills that stream and the session stays up, keys included. During the handshake the same length does abort. The other three are an uninitialized read on an empty open body, datagrams that arrive before key confirmation being delivered afterwards, and a pairing listen that is not woken when the token expires. None of them lets the relay forge a record, learn a key, or replay a handshake.

64 normative statements are traced in the table below. Fuzz results are in the test section.

## High

None.

## Medium

None.

## Low

### L1 — A frame longer than 1 MiB does not abort an established session

**Impact.** Section 4 says a receiver that reads `L` greater than 1 048 576 aborts the session without allocating. The section 14 row is "Frame length over 1 MiB | abort". The transport refuses the allocation, which is the part that matters for memory, and then treats the stream like a reset. A hostile peer, or a relay rewriting the cleartext length prefix, can kill one stream and leave every other stream and the session keys in place. That is the same power a relay already has with `RESET_STREAM` (section 11.7), so this is a fail-closed miss, not a way to read or forge traffic. During the handshake the same `-1` does abort: `hs_recv` and `pairing_recv` turn it into a handshake failure, and `hs_fail` closes the connection with application error `0x1`.

**Grade.** Reproduced.

**Code.** The transport parses `L` and returns `-1` without reading the payload. It marks that stream reset and does not mark the connection broken:

```c
if (payload_len > PIGEON_MAX_MSG || (size_t)payload_len > buf_len) {
    // Section 4: refuse it without reading or allocating it.
    rv = -1;
}
```

`c/src/ngtcp2_transport.c:881-883`, and the following lines set `peer_reset` and call `drop_received` (`c/src/ngtcp2_transport.c:891-894`). `PIGEON_MAX_MSG` is 1048576 (`c/include/pigeon/pigeon.h:21`).

An established stream maps every transport failure other than a clean end to a reset, and does not abort:

```c
rv = t == PIGEON_TRANSPORT_STREAM_END ? PIGEON_ERR_TRUNCATED : PIGEON_ERR_RESET;
```

`c/src/session.c:485`. Accepting a new stream treats any failed first read as "ended before the first frame" and continues (`c/src/session.c:364-369`). `pigeon_session_await_close` maps the same `-1` to `PIGEON_ERR_SESSION_LOST` and aborts only for authentication, protocol, and exhaustion (`c/src/session.c:670-673`).

**Reproduction.** From the repo root, after `make amalgamate` and `make build-vendor-deps`. The program exits 0 when the defect is present (28 checks under ASan and UBSan). On Darwin, LeakSanitizer is unsupported, so `detect_leaks=0`.

```bash
clang -O1 -g -fno-omit-frame-pointer \
  -fsanitize=address,undefined -fno-sanitize=function \
  -fno-sanitize-recover=all \
  -DPIGEON_CRYPTO_LIBSODIUM \
  -Ic/include -Ic/src -Idist -Ic/vendor/build/include \
  docs/audit/regression-2026-12/oversized_frame.c dist/pigeon.c \
  c/vendor/build/lib/libngtcp2_crypto_quictls.a \
  c/vendor/build/lib/libngtcp2.a \
  c/vendor/build/lib/libssl.a \
  c/vendor/build/lib/libcrypto.a \
  c/vendor/build/lib/libsodium.a \
  -lpthread -ldl -framework Security -framework CoreFoundation \
  -o /tmp/pigeon-oversized-frame
ASAN_OPTIONS=detect_leaks=0:abort_on_error=1:halt_on_error=1 \
  UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  /tmp/pigeon-oversized-frame
```

Observed: `oversized frame: defect present (28 checks)`, exit 0. The transport half delivers the four bytes `00 10 00 01` (`L` = 1048577) into a buffer of `PIGEON_MAX_MSG` bytes, gets `-1`, leaves `broken` and `close_sent` clear, and still reads a normal frame on a second stream. The session half, whose `recv_on_stream` returns that `-1`, gets `PIGEON_ERR_RESET` from `pigeon_stream_recv`, `PIGEON_ERR` from `pigeon_session_accept_next_stream`, and `PIGEON_ERR_SESSION_LOST` from `pigeon_session_await_close`, with `pigeon_session_aborted` still false and the abort hook never called.

**Suggested fix.** When `payload_len > PIGEON_MAX_MSG`, take the section 14 path: connection close with application error `0x1`, and a transport status the session maps to `session_abort`. Keep `-1` for `RESET_STREAM` and for a clean end, which the specification leaves as that stream only. A buffer that is smaller than `PIGEON_MAX_MSG` (the handshake cap of 225 bytes, the pairing cap of 128) should stay a handshake failure, which the callers already abort.

### L2 — An empty open body reads an uninitialized length byte

**Impact.** `pigeon_record_open_frame_open` decrypts into a stack buffer and then reads `body[0]` as the name length. A data record with an empty plaintext decrypts successfully (`pigeon_record_open` writes the empty plaintext to a one-byte scratch, not into `body`, at `c/src/record.c:268-271`) and leaves `body` uninitialized. The following comparison cannot succeed for `body_len == 0`, so the function returns a protocol error and the session aborts. The bug is the read, which is undefined behavior. Only a peer that holds the stream key can produce the tag. AddressSanitizer and UBSan do not catch an uninitialized stack read.

**Grade.** Read.

**Code.**

```c
rv = PIGEON_RECORD_ERR_PROTOCOL;
size_t len = body[0];
if (body_len == PIGEON_RECORD_NAME_LEN_LEN + len) {
```

`c/src/record.c:397-399`.

**Reproduction.** Not run. A test that seals an empty data record as an open frame and calls `pigeon_record_open_frame_open` would return `PIGEON_RECORD_ERR_PROTOCOL` under ASan without reporting the read. MemorySanitizer would report it. libsodium in this tree is not built with MemorySanitizer.

**Suggested fix.** If `body_len < 1`, return `PIGEON_RECORD_ERR_PROTOCOL` before reading `body[0]`.

### L3 — Datagrams that arrive before key confirmation are queued, not dropped

**Impact.** Section 7 says the responder, after sending message 2, drops every datagram until the confirm record verifies. `recv_datagram_cb` enqueues whatever arrives, with no handshake state (`c/src/ngtcp2_transport.c:545-552`). The queue is freed on transport close (`c/src/ngtcp2_transport.c:2012`) and is not cleared when confirmation succeeds. The session object is not returned until the confirm record verifies (`c/src/session.c:766-772`), so the application cannot read them before then. After it can, the first `pigeon_datagram_recv` drains what was queued. A relay cannot forge those datagrams: they are sealed under the new keys. The initiator can have a datagram delivered that it sent before the confirm record. That breaks the "drops" rule and does not break authentication.

**Grade.** Read.

**Code.** `c/src/ngtcp2_transport.c:551`:

```c
dgram_enqueue((pigeon_ngtcp2_transport *)user_data, data, datalen);
```

No caller between `pigeon_session_handshake_read_confirm` and the returned session discards `dgram_count`.

**Reproduction.** Not run as a live QUIC exchange. A seam test that calls `recv_datagram_cb` before `pigeon_session_new_from_masters` returns, then `pigeon_datagram_recv`, would show the datagram coming back. The two functions above are enough to see there is no drop.

**Suggested fix.** Discard the datagram queue when key confirmation succeeds, or do not enqueue until the session says confirmation is done.

### L4 — Token expiry does not wake a listen that is waiting for its first byte

**Impact.** Section 8.3 says that at expiry the responder discards the psk, aborts any handshake in progress, and stops parking listens. Construction rejects an already-expired token before I/O (`pigeon_pairing_responder_new`, tested). `pigeon_pairing_read_message1` arms a from-first-byte deadline and blocks in `pairing_recv` (`c/src/pairing.c:675-680`). Expiry is checked only after that read returns, and before any DH (`c/src/pairing.c:687-690`). `c/src/listener.c` and `c/src/listener_ngtcp2.c` never look at a token. A listen parked before the first byte stays parked past expiry until a byte arrives or the caller cancels it. A byte that arrives after expiry is rejected and the psk is wiped by `pairing_abort`, so an expired token still cannot complete a handshake.

**Grade.** Read.

**Code.** `c/src/pairing.c:687-690`:

```c
if (pigeon_pairing_token_expired(p->token, pairing_now())) {
    return pairing_abort(p, PIGEON_ERR_TOKEN_EXPIRED);
}
```

That runs after `pairing_recv`, not on a timer.

**Reproduction.** Not run. It would be a test that sets expiry a few milliseconds ahead, blocks in `pigeon_pairing_read_message1` with no peer, and shows the call still blocked after expiry. The existing test `pairing: an expired token fails on both sides` in `c/test/test_pairing.c` covers the check that runs once a frame has been read, and the check at construction.

**Suggested fix.** On the responder, arm the read deadline at the earlier of the handshake deadline and the token expiry, including before the first byte, and abort with `PIGEON_ERR_TOKEN_EXPIRED` when that deadline fires.

## Statements with code and no test

These match the specification. They are listed together, as the brief asked, and they are not separate defects.

- A peer stream that ends before its first frame is complete is discarded without touching the seen-number window (`c/src/session.c:364-369`). The comment matches section 11. No session test drives `PIGEON_TRANSPORT_STREAM_END` on that first read and then checks the window. L1 shows the same branch is also taken for an oversized length, which should abort instead.
- A verdict record whose plaintext is not the single byte `0x00` or `0x01` aborts (`c/src/pairing.c:877-881`). `c/test/test_pairing.c` covers accept and reject. It does not inject a third value or a longer plaintext.
- The default `MaxDatagramPayload` of 1200 (`c/src/session.c:20` and `c/src/session.c:744`) is not asserted. The datagram tests call `pigeon_session_set_max_datagram_payload` with a smaller cap.
- A correctly sealed open body with an illegal name (overlong UTF-8, an embedded NUL, or a length that does not match) aborts the session via `pigeon_record_open_frame_open`. The sender-side tests refuse to send those names. No test seals one with the stream key and checks that the receiver aborts.
- 0-RTT is left off (`c/src/ngtcp2_transport.c:1224` uses `SSL_CTX_new`, and the vendored context keeps `max_early_data` at 0). No test asserts that.

## Spec, code, test

"No test" in this table is repeated in the list above. A row whose code differs is one of L1–L4.

| # | Statement | Code | Test |
|---|---|---|---|
| 1 | One handshake, Noise_IKpsk2, and only the prologue, the psk and the payloads vary (§6) | `c/src/noise.c` write/read of message 1 and message 2 | `c/test/test_noise.c` published vectors; live handshake |
| 2 | Decrypt advances the nonce only on success (§6.2) | `c/src/noise.c:185-189` `cs->n++` after a successful decrypt | tampered message 1; tampered message 2; nonce exhaustion |
| 3 | A nonce of `2^64-1` is never used (§6.2, §11.9) | `c/src/noise.c:147` and `c/src/record.c:239` | nonce exhaustion; record counter `2^64-1` |
| 4 | `k` is set before the first encryption (§6.2) | `c/src/noise.c:286` `if (!ss->has_key) return PIGEON_NOISE_ERR_STATE` | published vectors (static key and payloads are ciphertext) |
| 5 | Prologue is `"pigeon/v2" \|\| purpose \|\| relay id` (§6.3) | `c/src/session_handshake.c:133-142`; `c/src/pairing.c:511-520` | wrong prologue fails message 1; session handshake |
| 6 | A responder does not try a second prologue (§6.3) | `c/src/noise.c:367-370` `noise_handshake_end` sets `NOISE_HS_ENDED` | calls out of order end the handshake |
| 7 | Message 1 is `96 + P1` bytes; message 2 is `48 + P2` (§6.5, §6.6) | `c/src/noise.c:566-570` rejects below the overhead or above the maximum before DH | short messages rejected |
| 8 | Session message 1 is 97..225 bytes, checked before any DH (§6.7) | `c/src/session_handshake.c:288-290` | `c/test/test_pigeon.c` wrong message lengths |
| 9 | Session message 2 is exactly 48 bytes, checked before any DH (§6.7) | `c/src/session_handshake.c:375` | same |
| 10 | Pairing message 1 is exactly 96 bytes, checked before any DH (§6.7) | `c/src/pairing.c:683` `if (n != PAIR_MESSAGE1_LEN)` | `c/test/test_pairing.c` exact message lengths |
| 11 | Pairing message 2 is exactly 80 bytes, checked before any DH (§6.7) | `c/src/pairing.c:731` | same |
| 12 | Session payload 1 is `RL` (0..128) and that many bytes of UTF-8 with no NUL (§6.7) | `c/src/session_handshake.c:302-308` | session handshake: route, peer IDs and a stream |
| 13 | Session payload 2 is empty (§6.7) | `c/src/session_handshake.c:380` `payload_len != 0` | wrong message lengths; one-byte tamper |
| 14 | Pairing payload 1 is empty; payload 2 is 32 fresh bytes (§6.7) | `c/src/pairing.c:694` and `c/src/pairing.c:700-706` | happy path (secret set and equal on both sides) |
| 15 | An all-zero DH output aborts (§6, §14) | `c/src/noise.c:315-317` `crypto_scalarmult` failure | three all-zero DH tests; pairing all-zero identity store |
| 16 | Split: initiator sends with k1 and receives with k2; responder swapped (§6.8) | `c/src/noise.c:749-750` | published vectors; two sessions from one record have distinct keys |
| 17 | After Split, wipe `ck`, the ephemerals and the intermediate keys; keep `h` only for the code (§6.8, §8.5) | `c/src/noise.c:754-756`; `c/src/pairing.c:635-638` | secrets wiped after finish; secrets wiped after failure |
| 18 | A failed handshake is never retried with the same ephemeral (§14) | `c/src/noise.c:601-603` `noise_handshake_end` on every `read_message1` failure | calls out of order; tampered message 1 |
| 19 | The initiator's first record after message 2 is an empty data record, 17 bytes (§7) | `c/src/session.c:763-764` `primary_send` of `PIGEON_RECORD_TYPE_DATA` | responder needs a verified confirm record (17 bytes) |
| 20 | The responder returns no session until that record verifies (§7) | `c/src/session.c:766-772` | tampered confirm yields no responder session; replayed confirm refused |
| 21 | A confirm that is not an empty data record aborts (§7, §14) | `c/src/session.c:624-633` | tampered confirm |
| 22 | Handshake deadline, responder from the first byte, default path aborts with `0x1` (§14) | `c/src/session_handshake.c:283`; `c/src/session_handshake.c:96-100` | deadline: responder, message 1 then silence; abort closes with `0x1`; `c/test/test_ngtcp2_fin.c` `check_deadline` |
| 23 | A replayed message 1 meets a fresh responder ephemeral (§7) | a new `pigeon_noise_responder_new` per accept | replayed message 1 + confirm are refused |
| 24 | The responder drops every datagram until confirm (§7) | differs: `c/src/ngtcp2_transport.c:551` enqueues | no test. Finding L3 |
| 25 | Token version `0x02`; total `75+N+U` at most 394; no trailing bytes (§8.2) | `c/src/pairing.c:173-186` | token: decoder rejects malformed binary and text |
| 26 | `N` is 1..64 ASCII and `U` is 1..255 UTF-8 (§8.2) | `relay_id_valid` / `relay_url_valid` called at `c/src/pairing.c:181` and `c/src/pairing.c:188` | same |
| 27 | Text form is base64url without padding; other alphabets and non-canonical encodings are rejected (§8.2) | `c/src/pairing.c:216-217` `sodium_base64_VARIANT_URLSAFE_NO_PADDING` and an end check | token text round trip; `+` rejected |
| 28 | The initiator rejects an expired token before any I/O (§8.3) | `pigeon_pairing_initiator_new` via `token_take_psk` | an expired token fails on both sides |
| 29 | The responder rechecks expiry after the read and before DH (§8.3) | `c/src/pairing.c:687-690` | same test, the mid-handshake case |
| 30 | At expiry, abort an in-progress handshake and stop parking listens (§8.3) | no timer and no listener check. The post-read check is row 29 | no test of a blocked listen. Finding L4 |
| 31 | The psk is consumed only when the confirm record verifies (§8.4) | `c/src/pairing.c:782-784` `token_consume` after a successful open | the psk is single use; not consumed before confirm |
| 32 | Failure or timeout before confirm does not consume the psk (§8.4) | `token_consume` is not on the failure path | no token cannot complete responder; psk survives |
| 33 | The code is `LE64(KDF(h, "pigeon/v2/pair-code")[0:8]) mod 1000000`, six digits (§8.5) | `c/src/pairing.c:623-629` | happy path: codes match and length is 6 |
| 34 | Asking for the code before it exists is an error (§8.5) | `c/src/pairing.c` `handshake_done` gate in `pigeon_pairing_code` | `PIGEON_ERR_STATE` before the handshake and before confirm |
| 35 | A verdict is one byte, `0x01` or `0x00`; anything else aborts (§8.6) | `c/src/pairing.c:877-881` | accept and reject are tested; a third value is not |
| 36 | A record is stored only when the local user and the peer both accept (§8.6, §9) | `c/src/pairing.c:887-893` | a reject verdict on either side stores nothing |
| 37 | Stored record: magic `PGR`, version `0x02` (v1 rejected), role `0x01` or `0x02`, exact length, no trailing bytes (§9) | `c/src/pairing.c:389-397` | record: PGR v2 round trip and tamper rejection |
| 38 | Local static must match, compared in constant time (§9) | `c/src/pairing.c:400` `sodium_memcmp` | tamper rejection |
| 39 | The stored peer instance ID must equal `InstanceID(peer static)`; the secret is wiped on mismatch (§9) | `c/src/pairing.c:412-415` | `bad.peer_instance_id[0] ^= 0x01` in that test |
| 40 | `InstanceID` is base64url-nopad of `SHA256(static)[0:16]` (§3, used by §9 and §10) | `c/src/crypto.c:99-101` | session handshake peer IDs; listener serves `InstanceID(identity)` |
| 41 | Session prologue relay id is `InstanceID(responder static)`, and the lookup key is the authenticated `rs` with local role responder (§10) | `c/src/session_handshake.c:271-273` and `c/src/session_handshake.c:320-324` | no record for the key fails both sides; message 1 has no plaintext ID |
| 42 | No record: abort, and tell the peer nothing (§10, §14) | `c/src/session_handshake.c:324` `hs_fail` with `PIGEON_ERR_UNKNOWN_PEER` | same; listener: a client with no record gets no session |
| 43 | Stream key info is `"pigeon/v2/stream" \|\| O \|\| LE64(N)` (§11.1) | `c/src/record.c:200-203` | KDF oracle test; two streams with one name have unrelated keys |
| 44 | Record KDF is HKDF-SHA256 with an empty salt and one 32-byte block (§2, §11.1) | `c/src/record.c:163-176` | KDF is HKDF-SHA256 with empty salt |
| 45 | A stream record is `type \|\| AEAD(key, 0^4\|\|LE64(n), ad = type, plaintext)` (§11.3) | `c/src/record.c:241-249` | record layout test |
| 46 | Unknown record type, a non-empty close, and data after a close abort the session (§11.7, §14) | `c/src/session.c:487-510` | data after close, non-empty close, unknown type all abort |
| 47 | FIN without a close is truncation of that stream only; `RESET_STREAM` is a reset and does not abort (§11.7) | `c/src/session.c:482-486` | close record = EOF; bare FIN = truncation; RESET = reset |
| 48 | A bad stream tag aborts the whole session (§11.8) | `c/src/session.c:501-503` then `session_abort` | a record whose tag fails aborts the whole session |
| 49 | Names are 1..64 bytes of UTF-8 with no NUL, or a reserved `0x00` name (§11.5) | `c/src/record.c:316-319` and the UTF-8 check at `c/src/record.c:291-313` | names test, including overlong NUL |
| 50 | The first frame is `LE64(N) \|\| data record`, and the name is only inside it (§11.5) | `pigeon_record_open_frame_seal` / `open_frame_open` | first frame is `LE64(N)\|\|0x01\|\|ct\|\|tag`; no name on the wire |
| 51 | An empty open plaintext is a protocol error, and the length byte is read anyway (§11.5) | `c/src/record.c:398` | no test. Finding L2 |
| 52 | Stream numbers: reject 0 and `2^64-1`, reject too old and duplicates, mark seen only after the tag verifies, under one lock (§11.6) | `c/src/session.c:266-268`; `c/src/record.c:430-437` and `c/src/record.c:458-460` | number 0, `2^64-1` and too-old; replayed first frame; forged open does not mark the number |
| 53 | A stream that ends before its first frame is complete does not touch the seen window (§11) | `c/src/session.c:364-369` | no test |
| 54 | Datagram info is `"pigeon/v2/datagram"`; the wire is `LE64(q) \|\| AEAD(key, q, ad = LE64(q), plaintext)` (§12.1, §12.2) | `c/src/record.c:216-220` and `c/src/record.c:506-513` | datagram round trip |
| 55 | The channel, message id, index and total are inside the plaintext, and the total/index/id rules are enforced (§12.3) | `c/src/record.c:519-524` | header inside the plaintext; invalid header dropped |
| 56 | A short datagram, a bad tag, a bad header, an unknown channel, or a replay is dropped and does not abort (§12.5) | `c/src/session.c:990-992` | duplicates dropped; a forgery at the next seq is harmless; undeclared channel dropped |
| 57 | Replay window 64: reject `2^64-1`, reject distance ≥ 64, commit only after the tag, and a shift of 64 or more clears the bitmap (§12.4) | `c/src/record.c:430-437` and `c/src/record.c:461-464` | window tests; reordered within 64 accepted; 64 behind dropped |
| 58 | A send that would use sequence or counter `2^64-1` sends nothing (§11.9, §12.4) | `c/src/session.c:165-168` and the datagram reservation | exhaustion tests for the stream number, the record counter and the datagram sequence |
| 59 | `MaxDatagramPayload` defaults to 1200 (§12.6) | `c/src/session.c:20` | no test of the default (tests set a smaller cap) |
| 60 | Frame length over 1 MiB aborts the session without allocating (§4, §14) | differs after the session exists: `c/src/ngtcp2_transport.c:881` returns `-1` and `c/src/session.c:485` reports a reset | no product test. Finding L1. The regression under `docs/audit/regression-2026-12/` shows it |
| 61 | Abort wipes session keys and closes QUIC with application error `0x1` and an empty reason (§14) | `c/src/session.c:41-44`; `c/src/ngtcp2_transport.c:1813` `ngtcp2_ccerr_set_application_error` with a NULL reason | abort: a failed handshake closes with `0x1`; a session abort closes with `0x1` |
| 62 | Bytes beyond the stream window fail the connection instead of being dropped (§ flow control, M10's old bug) | `c/src/ngtcp2_transport.c` `ring_push` failure returns `NGTCP2_ERR_CALLBACK_FAILURE` | `c/test/test_ngtcp2_fin.c` `check_window` |
| 63 | `max_window = 0` does not mean an unlimited window (§ flow control) | `c/src/ngtcp2_transport.c:1419-1422` disables auto-tuning; `initial_max_data` and `initial_max_stream_data_*` are the ring bounds | `check_window` (one byte past the ring fails the connection) |
| 64 | 0-RTT is not enabled (§ the transport does not accept early data as session bytes) | `c/src/ngtcp2_transport.c:1224` `SSL_CTX_new`; the vendored default `ctx->max_early_data = 0` is `c/vendor/github.com/quictls/openssl/ssl/ssl_lib.c:3509`. No call sets it | no test |

Sections 16 and 17 add no rules. Each 🎯T73 decision in section 16 is one of the rows above (the handshake, the split, the confirm record, the stream number, the datagram header inside the tag, no raw-key API). The section 17 constructions for H1, H3, H4, M1–M7 and M9 are those same rows: fresh ephemerals, confirm-before-delivery, stream keys from role and number, names refused past 64 bytes, the code taken from the final hash, the instance ID computed from the static key, the fragment header inside the AEAD, close records, and replay state moved only after the tag. This pass did not re-open the Go, Swift, Kotlin or TypeScript copies of those rules.

## Parser review

Every function that parses peer bytes in the handshake, the token, the stored record, the record layer and the ngtcp2 receive path was read for the checks in the brief.

- Length checked before use, and before DH: rows 7–11, 25, 37. No counterexample.
- Integer overflow in size arithmetic: token and record lengths are single bytes plus a constant, compared against `in_len` before the pointer is formed (`c/src/pairing.c:179`, `c/src/pairing.c:186`). Noise payload length is `msg_len - overhead` after the range check. No overflow found.
- Off-by-one at a buffer end: the UTF-8 checker returns before a truncated sequence (`c/src/record.c:304`). The window shift of 64 or more clears the bitmap instead of shifting (`c/src/record.c:463-464`). No off-by-one found.
- State updated before authentication: `noise_decrypt_and_hash` computes the next hash and commits it only on success (`c/src/noise.c:301-304`). `has_remote_static` is set only after the static key decrypts (`c/src/noise.c:584-585`). The datagram window is committed only after the tag verifies (`c/src/record.c:559-565`). An invalid datagram header still consumes the sequence number, which is what section 12.4 requires, and `c/src/session.c:990-992` drops it. No counterexample.
- Secret-dependent branches: MAC verification is libsodium. Static-key and record compares that decide acceptance use `sodium_memcmp`. The pairing code's `% 1000000` (`c/src/pairing.c:628`) is not constant time. Section 18 puts host side channels out of scope, and the code is shown to the user on both devices. Not filed.
- Keys wiped on the error path: `noise_handshake_end` wipes the handshake object (`c/src/noise.c:369`). Record open zeroes a plaintext it had started to write (`c/src/record.c:278`). Pairing abort wipes the psk and the pairing secret. `noise_decrypt_and_hash` leaves `next_h` on the stack when decryption fails (`c/src/noise.c:300-305`). Section 18 excludes process memory. Not filed.
- Wrong state and double use: a second `take_split_keys` fails (tested). A handshake call in the wrong state ends it (tested). A second verdict is `PIGEON_ERR_STATE` (tested).

## Builds, tests, fuzz

`make build-vendor-deps` (`GOWORK=off`) completed, exit 0, about 444 seconds. libsodium, ngtcp2 and quictls landed under `c/vendor/build`.

`make test-c` (`GOWORK=off`) completed, exit 0, about 45 seconds.

- `c/test/test_pigeon`: 26/26.
- `c/test/test_noise` and `test_noise_asan`: 15/15 each. Darwin uses `detect_leaks=0` for this target.
- `c/test/test_record`, `test_record_asan`, and `test_record_tsan --concurrency`: 30/30, 30/30, and 20/20.
- `c/test/test_pairing` and `test_pairing_asan`: 14/14 each.

`make test-c-asan` failed, exit 2, before any test printed. The target hardcodes `ASAN_OPTIONS=detect_leaks=1`, and this Mac reports `detect_leaks is not supported on this platform` and aborts because `abort_on_error=1`. The binary had already been linked. Rerun as `ASAN_OPTIONS=detect_leaks=0:abort_on_error=1 ./c/test/test_pigeon_asan`: 26/26, exit 0. The noise, record and pairing ASan runs inside `make test-c` already use `detect_leaks=0` on Darwin and passed. The Makefile was not changed.

The L1 regression, command in that finding: exit 0, `defect present (28 checks)`, ASan and UBSan clean.

Fuzz: `make fuzz FUZZ_TIME=300 FUZZ_JOBS=3`, compiler Homebrew clang 23.1.6 (Apple clang has no libFuzzer). Each harness had a 300 second budget. `FUZZ_JOBS=3` runs three at a time; the budget per harness is unchanged. The run exited 0 after about 928 seconds. `scripts/fuzz.sh` prints `fuzz: every harness ran its budget with no finding`. No crash, and no artifact under `c/fuzz/work/artifacts`.

| Harness | Result | Executions | Coverage | Corpus |
|---|---|---:|---:|---:|
| noise | ok | 1762977 | 128 | 13 |
| pairing_codec | ok | 52001963 | 110 | 74 |
| session_handshake | ok | 521311 | 562 | 184 |
| pairing_ceremony | ok | 3031767 | 366 | 99 |
| record | ok | 33289924 | 191 | 350 |
| wire | ok | 32768860 | 407 | 461 |
| ngtcp2_recv | ok | 3130683 | 328 | 743 |

`make test-c-ngtcp2` was not run. Rows 22, 62 and 63 cite `c/test/test_ngtcp2_fin.c`, which that target builds. The L1 regression uses the same `conn == NULL` seam.

## Checked and not filed

- Ignoring the stream offset in `recv_stream_data_cb`. ngtcp2 delivers stream data in non-decreasing order without overlap, so appending is the contract. Not re-tested against a hostile ngtcp2.
- The from-first-byte deadline. `slot_read_n` checks it when the ring is empty, and `pump` will not wait past `read_deadline_ns`. A pause after the deadline returns a timeout. The specification starts that clock at the first byte, so waiting before any byte is what section 14 describes for a relay that never signals a match.
- `settings.max_window = 0` and `settings.max_stream_window = 0`. The comment and the ngtcp2 check (`if (settings->max_window && ...)`) mean auto-tuning is off. The transport parameters set the windows to the ring sizes. `check_window` shows one extra byte fails the connection.
- A datagram whose header is invalid after a valid tag still moves the replay window. Section 12.4 says commit after the tag. Section 12.5 says drop the plaintext. Both hold.
- Pre-confirm datagrams are not processed as application data before the session exists. The gap is that they are not discarded, which is L3, not that they are decrypted early.
- `pigeon_session_set_max_datagram_payload` accepts any value above the overhead, with no upper bound. The caller is the local application, not the peer.
- The confirmation-code modulo and the leftover `next_h` on a failed Noise decrypt. Section 18.

## Not covered

- Go, Swift, Kotlin, TypeScript, the relay, and the TCP tunnel. The earlier L1 on the tunnel is not re-checked here.
- `c/src/wire_gen.c` and the relay greeting (section 5), except the instance-ID function and the fact that the transport reads a fixed-length relay challenge (`c/src/ngtcp2_transport.c:1587-1592`).
- The LAN offer JSON parser in `c/src/listener_ngtcp2.c`.
- A live QUIC connection to a relay. The ngtcp2 tests and the L1 regression use the `conn == NULL` seam.
- MemorySanitizer, so L2 is Read rather than Reproduced.
- Whether ngtcp2 itself honours `initial_max_data` against a peer that lies in a transport parameter. The ring rejects a write past `PIGEON_NGTCP2_STREAM_WINDOW` even if ngtcp2 delivered it (`check_window`).

## Status (2026-12-11)

Findings L1, L3 and L4 were confirmed by reading the code at `24c0034` and
are fixed. L2 was checked again against the code and is not a defect. None
of the four let an attacker read or forge data. They were tracked together
as 🎯T97.11.

| Finding | Status | Evidence |
|---|---|---|
| L1 oversized frame does not abort a session | Fixed (🎯T97.11) | `read_frame_on` returns `PIGEON_TRANSPORT_FRAME_TOO_LARGE` for a length over 1 MiB; `session.c` aborts on it in a stream read, an accept's first frame and the primary read. Tests: `check_oversized_frame` (`c/test/test_ngtcp2_fin.c`) and `frames: a length over 1 MiB aborts the session` (`c/test/test_record.c`); the out-of-tree regression is removed. Go's and WebAssembly's own transports (`cwire/gotransport.go`, `web/wasm/pigeon_wasm.c`) still report an oversized frame as a plain failure (a reset of that stream): they need to return the new code. |
| L2 empty open body reads `body[0]` | Not a defect | `pigeon_record_open_frame_open` calls `pigeon_record_open_frame_number` first, which refuses any frame shorter than 26 bytes (`PIGEON_RECORD_OPEN_FRAME_OVERHEAD + PIGEON_RECORD_NAME_MIN`). A frame of 26 bytes or more carries at least one authenticated body byte (frame length less 8, less 17), so `body_len` is never 0 when `body[0]` is read, and the cipher is not touched for a 25-byte frame. The code is unchanged. `streams: an empty open body is a protocol error, refused before decryption` (`c/test/test_record.c`) seals the empty body the review had in mind and checks both. |
| L3 early datagrams queued, not dropped | Fixed (🎯T97.11) | New optional transport hook `discard_datagrams`, called once on the responder when the confirm record verifies (`pigeon_session_new_from_masters`); the ngtcp2, loopback and listener transports implement it. Tests: `datagrams: one that arrives before the confirm record verifies is dropped` (with a control that has no hook), `check_discard_datagrams`. A datagram that the transport had already read in the same packet as the confirm record is dropped too: the session cannot tell it from an early one, and a datagram may always be lost. WebAssembly's transport (`web/wasm/pigeon_wasm.c`) queues datagrams and does not implement the hook yet. |
| L4 expiry does not wake a parked pairing listen | Fixed (🎯T97.11) | New optional transport hook `set_read_cap`, a second read bound independent of the handshake deadline; the responder arms it at the token's expiry in `pigeon_pairing_read_message1` and clears it when the handshake completes or aborts; a read that times out after the expiry reports `PIGEON_ERR_TOKEN_EXPIRED`. Tests: `pairing expiry: a listen parked before the first byte wakes at expiry` (the alarm kills the run if it hangs), `check_read_cap`. |
| `make test-c-asan` aborts on macOS | Fixed (🎯T97.11) | The Makefile target takes `NOISE_ASAN_LEAKS` (0 on Darwin) like the other sanitizer runs. |
| Relay-auth `r` is not wiped in the Go relay (section 5.4) | Left (Go) | `crypto/ecdh` cannot wipe a private key. It is not fixable in the C core. |

### Statements with code and no test

| Statement | Outcome |
|---|---|
| A peer stream that ends before its first frame is discarded without touching the seen-number window | Test: `streams: one that ends before its first frame leaves the seen window alone` |
| A verdict record whose plaintext is not the single byte 0x00 or 0x01 aborts | Deliberately untested in this pass. Forging one needs the pairing ceremony's own send cipher, which only the library holds (`struct pigeon_pairing` is private to `pairing.c`), and the fuzz harness `pairing_ceremony` drives the same check with arbitrary verdict bytes under the identity cipher without an oracle for the plaintext. The check is a length and value comparison at `c/src/pairing.c` `pigeon_pairing_read_verdict`. |
| `MaxDatagramPayload` defaults to 1200 | Test: `datagrams: the default MaxDatagramPayload is 1200 (1160 payload bytes)` |
| A correctly sealed open body with an illegal name aborts the session | Test: `streams: a correctly sealed open body with an illegal name aborts` (seven bodies) |
| 0-RTT is left off | Test: `check_no_early_data` (`c/test/test_ngtcp2_fin.c`) |
| Datagrams before key confirmation are dropped (row 24); expiry wakes a listen (row 30); empty open body (row 51); oversized frame (row 60) | The L3, L4, L2 and L1 tests above |
