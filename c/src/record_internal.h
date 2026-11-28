// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The pigeon v2 record layer (docs/protocol-v2.md sections 11 and 12):
// key derivation, stream records, the stream-open body, the replay
// window shared by stream numbers and datagrams, and datagram records.
//
// Internal: not installed and not part of dist/pigeon.h. The
// amalgamation inlines it into dist/pigeon.c, after noise_internal.h.
// Its callers are the session object (session.c) and the C tests.
//
// Everything here is pure byte manipulation with no locking. The
// session serialises access to each piece of state.

#ifndef PIGEON_RECORD_INTERNAL_H
#define PIGEON_RECORD_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PIGEON_RECORD_KEY_LEN 32
#define PIGEON_RECORD_STATIC_KEY_LEN 32 // an X25519 public key
#define PIGEON_RECORD_TAG_LEN 16

// Role bytes (section 1).
#define PIGEON_RECORD_ROLE_INITIATOR 0x01
#define PIGEON_RECORD_ROLE_RESPONDER 0x02

// Record types (section 11.3). The type byte is cleartext and is the
// record's associated data.
#define PIGEON_RECORD_TYPE_DATA  0x01
#define PIGEON_RECORD_TYPE_CLOSE 0x02
#define PIGEON_RECORD_TYPE_LEN   1

// A record is type || ciphertext || tag.
#define PIGEON_RECORD_OVERHEAD (PIGEON_RECORD_TYPE_LEN + PIGEON_RECORD_TAG_LEN)

// Stream numbers are LE64 on the wire; number 0 is the primary stream.
#define PIGEON_RECORD_STREAM_NUMBER_LEN 8
#define PIGEON_RECORD_PRIMARY_STREAM_NUMBER 0
#define PIGEON_RECORD_FIRST_STREAM_NUMBER 1

// Neither a counter, a stream number nor a datagram sequence may take
// this value (sections 11.9 and 12.5).
#define PIGEON_RECORD_COUNTER_RESERVED UINT64_MAX

// Stream names (section 11.5).
#define PIGEON_RECORD_NAME_MIN 1
#define PIGEON_RECORD_NAME_MAX 64
#define PIGEON_RECORD_NAME_LEN_LEN 1
#define PIGEON_RECORD_OPEN_BODY_MAX (PIGEON_RECORD_NAME_LEN_LEN + PIGEON_RECORD_NAME_MAX)

// The first frame of a non-primary stream: LE64(N) || record(open body).
// For a name of L bytes it is 26 + L bytes.
#define PIGEON_RECORD_OPEN_FRAME_OVERHEAD \
    (PIGEON_RECORD_STREAM_NUMBER_LEN + PIGEON_RECORD_OVERHEAD + PIGEON_RECORD_NAME_LEN_LEN)
#define PIGEON_RECORD_OPEN_FRAME_MAX (PIGEON_RECORD_OPEN_FRAME_OVERHEAD + PIGEON_RECORD_NAME_MAX)

// Session route (section 6.7): RL || route, RL at most 128.
#define PIGEON_RECORD_ROUTE_MAX 128

// Replay windows (sections 11.6 and 12.4).
#define PIGEON_RECORD_WINDOW_WORD_BITS 64
#define PIGEON_RECORD_DATAGRAM_WINDOW 64
#define PIGEON_RECORD_STREAM_NUMBER_WINDOW 1024
#define PIGEON_RECORD_WINDOW_MAX_WORDS \
    (PIGEON_RECORD_STREAM_NUMBER_WINDOW / PIGEON_RECORD_WINDOW_WORD_BITS)

// Datagram wire layout (section 12.2) and plaintext header (12.3).
#define PIGEON_RECORD_DATAGRAM_SEQ_LEN 8
#define PIGEON_RECORD_DATAGRAM_HEADER_LEN 16 // channel ID 8, message ID 4, index 2, total 2
#define PIGEON_RECORD_DATAGRAM_OVERHEAD \
    (PIGEON_RECORD_DATAGRAM_SEQ_LEN + PIGEON_RECORD_DATAGRAM_HEADER_LEN + PIGEON_RECORD_TAG_LEN)
#define PIGEON_RECORD_DATAGRAM_MAX_PARTS UINT16_MAX

// Status codes for this layer. The session maps them onto the public
// PIGEON_ERR_* codes.
typedef enum {
    PIGEON_RECORD_OK = 0,
    PIGEON_RECORD_ERR_ARGUMENT = -1,  // NULL pointer or buffer too small
    PIGEON_RECORD_ERR_EXHAUSTED = -2, // counter would reach 2^64-1
    PIGEON_RECORD_ERR_AUTH = -3,      // tag did not verify
    PIGEON_RECORD_ERR_PROTOCOL = -4,  // malformed record, unknown type, bad body
    PIGEON_RECORD_ERR_REPLAY = -5,    // window rejected the number or sequence
} pigeon_record_status;

// KDF(ikm, info) of section 2: HKDF-SHA256 with an empty salt and one
// 32-byte output block. info_len is at most PIGEON_RECORD_KDF_INFO_MAX.
#define PIGEON_RECORD_KDF_INFO_MAX 64
int pigeon_record_kdf(const uint8_t ikm[PIGEON_RECORD_KEY_LEN],
                      const uint8_t *info, size_t info_len,
                      uint8_t out[PIGEON_RECORD_KEY_LEN]);

// One direction of one stream: a key and the record counter (section
// 11.2). The same layout as a Noise CipherState, whose nonce
// construction the record layer shares.
typedef struct {
    uint8_t key[PIGEON_RECORD_KEY_LEN];
    uint64_t counter;
} pigeon_record_cipher;

void pigeon_record_cipher_wipe(pigeon_record_cipher *c);

// Section 11.1: both directions of stream (opener_role, number), keyed
// from this side's send and recv masters. Counters start at 0.
int pigeon_record_stream_ciphers(const uint8_t send_master[PIGEON_RECORD_KEY_LEN],
                                 const uint8_t recv_master[PIGEON_RECORD_KEY_LEN],
                                 uint8_t opener_role, uint64_t number,
                                 pigeon_record_cipher *send,
                                 pigeon_record_cipher *recv);

// Section 12.1: the datagram key for one direction.
int pigeon_record_datagram_key(const uint8_t master[PIGEON_RECORD_KEY_LEN],
                               uint8_t out[PIGEON_RECORD_KEY_LEN]);

// Seals type || ENCRYPT(key, counter, ad = type, p) into out. Needs
// out_cap >= p_len + PIGEON_RECORD_OVERHEAD. Advances the counter on
// success; refuses with EXHAUSTED when the counter is 2^64-1.
int pigeon_record_seal(pigeon_record_cipher *c, uint8_t type,
                       const uint8_t *p, size_t p_len,
                       uint8_t *out, size_t out_cap, size_t *out_len);

// Opens one record. An unknown type byte or a too-short record is
// PROTOCOL; a bad tag is AUTH. The counter advances only when the tag
// verifies. Needs out_cap >= rec_len - PIGEON_RECORD_OVERHEAD.
int pigeon_record_open(pigeon_record_cipher *c,
                       const uint8_t *rec, size_t rec_len,
                       uint8_t *out_type,
                       uint8_t *out, size_t out_cap, size_t *out_len);

// Strict UTF-8 (RFC 3629): no overlong forms, no surrogates, nothing
// above U+10FFFF. Shared with the pairing token and record decoders.
bool pigeon_record_utf8_valid(const uint8_t *s, size_t len);

// Application stream names: 1..64 bytes of UTF-8 without a 0x00 byte.
bool pigeon_record_app_name_valid(const uint8_t *name, size_t len);

// Reserved library names: 0x00 || one of the labels in section 11.5.
bool pigeon_record_reserved_name(const uint8_t *name, size_t len);

// Writes the first frame of stream N: LE64(N) || seal(counter 0, data,
// open body). The name must already be valid. Needs out_cap >=
// PIGEON_RECORD_OPEN_FRAME_OVERHEAD + name_len.
int pigeon_record_open_frame_seal(pigeon_record_cipher *send, uint64_t number,
                                  const uint8_t *name, size_t name_len,
                                  uint8_t *out, size_t out_cap, size_t *out_len);

// Reads the stream number from a first frame without decrypting it.
int pigeon_record_open_frame_number(const uint8_t *frame, size_t frame_len,
                                    uint64_t *out_number);

// Opens the record of a first frame with the peer's send key for the
// stream (this side's recv cipher) and checks the body: a valid
// application name or a reserved name. Writes the name (not
// NUL-terminated) into name_out (PIGEON_RECORD_NAME_MAX bytes).
int pigeon_record_open_frame_open(pigeon_record_cipher *recv,
                                  const uint8_t *frame, size_t frame_len,
                                  uint8_t name_out[PIGEON_RECORD_NAME_MAX],
                                  size_t *name_len);

// The sliding replay window of section 12.4, sized 64 for datagrams and
// 1024 for stream numbers (section 11.6). Bit i set means number
// top - i was accepted.
typedef struct {
    uint64_t top;
    uint64_t bitmap[PIGEON_RECORD_WINDOW_MAX_WORDS];
    unsigned size; // entries: a multiple of 64, at most 1024
} pigeon_record_window;

void pigeon_record_window_init(pigeon_record_window *w, unsigned size);

// check() never changes state; commit() runs only after the tag has
// verified. commit() repeats check() and returns false (leaving the
// state alone) when the number is no longer acceptable.
bool pigeon_record_window_check(const pigeon_record_window *w, uint64_t q);
bool pigeon_record_window_commit(pigeon_record_window *w, uint64_t q);

// The datagram plaintext header (section 12.3).
typedef struct {
    uint64_t channel_id;
    uint32_t msg_id;
    uint16_t index;
    uint16_t total;
} pigeon_record_datagram_header;

// Seals LE64(q) || ENCRYPT(key, q, ad = LE64(q), header || chunk).
// Refuses q == 2^64-1. Needs out_cap >= chunk_len +
// PIGEON_RECORD_DATAGRAM_OVERHEAD.
int pigeon_record_datagram_seal(const uint8_t key[PIGEON_RECORD_KEY_LEN], uint64_t q,
                                const pigeon_record_datagram_header *hdr,
                                const uint8_t *chunk, size_t chunk_len,
                                uint8_t *out, size_t out_cap, size_t *out_len);

// check(q), decrypt, commit(q), then validate the header. The window
// changes only after the tag verifies. REPLAY: rejected by the window;
// AUTH: bad tag; PROTOCOL: short datagram or invalid header (the
// sequence is still committed, since the tag verified). The chunk is
// written to chunk_out (needs chunk_cap >= in_len -
// PIGEON_RECORD_DATAGRAM_OVERHEAD).
int pigeon_record_datagram_open(const uint8_t key[PIGEON_RECORD_KEY_LEN],
                                pigeon_record_window *w,
                                const uint8_t *in, size_t in_len,
                                pigeon_record_datagram_header *hdr_out,
                                uint8_t *chunk_out, size_t chunk_cap,
                                size_t *chunk_len);

// Little-endian helpers (section 1: every v2 integer is little-endian).
void pigeon_record_put_le64(uint8_t *out, uint64_t v);
uint64_t pigeon_record_get_le64(const uint8_t *in);

#endif // PIGEON_RECORD_INTERNAL_H
