// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Writes the checked-in seed corpora under c/fuzz/corpus/ (🎯T73.12):
// small, valid transcripts for each harness, so the fuzzer starts from
// inputs that reach the deep states (a finished handshake, open streams,
// datagrams, verdicts). `make fuzz-seeds` builds and runs it.
//
// Built like the harnesses, with the fuzzing-only identity cipher, so
// the records and handshake messages it seals are the ones the
// harnesses accept. Deterministic: fixed keys and ephemerals.
//
//   gen_seeds <corpus-dir>

#include "fuzz_common.h"

#include "pigeon/noise.h"
#include "pigeon/pairing.h"
#include "noise_internal.h"

#include <stdio.h>
#include <sys/stat.h>

#define SEED_MAX 8192

typedef struct {
    uint8_t b[SEED_MAX];
    size_t  n;
} seed;

static void put(seed *s, const void *p, size_t n)
{
    if (s->n + n > sizeof(s->b)) abort();
    memcpy(s->b + s->n, p, n);
    s->n += n;
}

static void put_u8(seed *s, uint8_t v) { put(s, &v, 1); }

static void put_u16(seed *s, size_t v)
{
    put_u8(s, (uint8_t)v);
    put_u8(s, (uint8_t)(v >> 8));
}

// One scripted-transport event (fuzz_common.h).
static void ev(seed *s, uint8_t tag, const uint8_t *p, size_t n)
{
    put_u8(s, tag);
    put_u16(s, n);
    put(s, p, n);
}

#define EV_PRIMARY 0
#define EV_STREAM(k) ((uint8_t)(1 | ((k) << 2)))
#define EV_DATAGRAM 2
#define EV_FIN(k) ((uint8_t)(3 | ((k) << 2)))
#define EV_RESET(k) ((uint8_t)(3 | ((k) << 2) | 0x10))
// A length prefix over 1 MiB where the next frame would be (section 4):
// the tag's 0x20 bit, and a stream index (tag >> 2) % (FT_PEER_STREAMS + 1)
// of 0 (the primary, 14) or 1 (peer stream 0, 8).
#define EV_OVERSIZE_PRIMARY ((uint8_t)(3 | (14 << 2)))
#define EV_OVERSIZE_PEER0 ((uint8_t)(3 | (8 << 2)))

static const char *g_dir;

static void write_seed(const char *harness, const char *name, const seed *s)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", g_dir, harness);
    mkdir(path, 0755);
    snprintf(path, sizeof(path), "%s/%s/%s", g_dir, harness, name);
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(s->b, 1, s->n, f) != s->n || fclose(f) != 0) {
        fprintf(stderr, "gen_seeds: cannot write %s\n", path);
        exit(1);
    }
}

// --- Records (identity cipher: type || plaintext || 16 zero bytes) ---

static size_t rec(uint8_t *out, uint8_t type, const void *p, size_t n)
{
    pigeon_record_cipher c = {.counter = 0};
    size_t len = 0;
    if (pigeon_record_seal(&c, type, (const uint8_t *)p, n, out, n + PIGEON_RECORD_OVERHEAD, &len) != 0) abort();
    return len;
}

// Reserved names start with 0x00, so the length is explicit.
static size_t open_frame_n(uint8_t *out, uint64_t number, const char *name, size_t name_len)
{
    pigeon_record_cipher c = {.counter = 0};
    size_t len = 0;
    if (pigeon_record_open_frame_seal(&c, number, (const uint8_t *)name, name_len, out,
                                      PIGEON_RECORD_OPEN_FRAME_MAX, &len) != 0) {
        abort();
    }
    return len;
}

static size_t open_frame(uint8_t *out, uint64_t number, const char *name)
{
    return open_frame_n(out, number, name, strlen(name));
}

static size_t datagram(uint8_t *out, uint64_t q, uint64_t channel, uint32_t msg_id,
                       uint16_t index, uint16_t total, const char *chunk)
{
    uint8_t key[32] = {0};
    pigeon_record_datagram_header h = {.channel_id = channel, .msg_id = msg_id, .index = index, .total = total};
    size_t len = 0;
    if (pigeon_record_datagram_seal(key, q, &h, (const uint8_t *)chunk, strlen(chunk), out, 256, &len) != 0) {
        abort();
    }
    return len;
}

// --- Handshake messages ---

static pigeon_keypair g_ini, g_res, g_eph;

static size_t message1(uint8_t *out, const uint8_t *payload, size_t payload_len)
{
    pigeon_noise_handshake *hs = NULL;
    size_t n = 0;
    if (pigeon_noise_initiator_new(&hs, g_ini.private_key, g_res.public_key, NULL, 0) != 0 ||
        pigeon_noise_test_set_ephemeral(hs, g_eph.private_key) != 0 ||
        pigeon_noise_write_message1(hs, payload, payload_len, out, 512, &n) != 0) {
        abort();
    }
    pigeon_noise_handshake_free(hs);
    return n;
}

// Message 2 under the identity cipher: e || payload || zero tag.
static size_t message2(uint8_t *out, const uint8_t *payload, size_t payload_len)
{
    memcpy(out, g_eph.public_key, 32);
    if (payload_len > 0) memcpy(out + 32, payload, payload_len);
    memset(out + 32 + payload_len, 0, PIGEON_NOISE_TAG_LEN);
    return 32 + payload_len + PIGEON_NOISE_TAG_LEN;
}

// Streams, datagrams and the primary close that follow a handshake.
static void session_traffic(seed *s)
{
    uint8_t f[512];
    ev(s, EV_STREAM(0), f, open_frame(f, 1, "chat"));
    ev(s, EV_STREAM(0), f, rec(f, PIGEON_RECORD_TYPE_DATA, "hi", 2));
    ev(s, EV_STREAM(0), f, rec(f, PIGEON_RECORD_TYPE_CLOSE, NULL, 0));
    ev(s, EV_FIN(1), NULL, 0);
    ev(s, EV_STREAM(1), f, open_frame(f, 2, "other"));
    ev(s, EV_STREAM(1), f, rec(f, PIGEON_RECORD_TYPE_DATA, "more data", 9));
    ev(s, EV_RESET(2), NULL, 0);
    ev(s, EV_STREAM(2), f, open_frame_n(f, 3, "\0pigeon.lan", 11));
    ev(s, EV_DATAGRAM, f, datagram(f, 0, FUZZ_DG_CHANNEL_A, 0, 0, 1, "ping"));
    ev(s, EV_DATAGRAM, f, datagram(f, 1, FUZZ_DG_CHANNEL_B, 0, 0, 1, "pong"));
    ev(s, EV_DATAGRAM, f, datagram(f, 5, FUZZ_DG_CHANNEL_A, 9, 0, 2, "part0"));
    ev(s, EV_DATAGRAM, f, datagram(f, 4, FUZZ_DG_CHANNEL_A, 9, 1, 2, "part1"));
    ev(s, EV_DATAGRAM, f, datagram(f, 0, FUZZ_DG_CHANNEL_A, 0, 0, 1, "replay"));
    ev(s, EV_PRIMARY, f, rec(f, PIGEON_RECORD_TYPE_CLOSE, NULL, 0));
    ev(s, EV_FIN(0), NULL, 0);
}

static void session_seeds(void)
{
    uint8_t m[512], f[64];
    seed s = {0};
    // Responder: message 1 (R, route ""), confirm record, then traffic.
    // Payload 1 is R || RL || route (sections 5.5 and 6.7).
    put_u8(&s, 0x04);
    const uint8_t route_empty[33] = {[0] = 0x52, [32] = 0};
    ev(&s, EV_PRIMARY, m, message1(m, route_empty, sizeof(route_empty)));
    ev(&s, EV_PRIMARY, f, rec(f, PIGEON_RECORD_TYPE_DATA, NULL, 0));
    session_traffic(&s);
    write_seed("session_handshake", "responder", &s);

    // Responder with a route.
    s.n = 0;
    put_u8(&s, 0x00);
    const uint8_t route[36] = {[0] = 0x52, [32] = 3, 'a', 'p', 'i'};
    ev(&s, EV_PRIMARY, m, message1(m, route, sizeof(route)));
    ev(&s, EV_PRIMARY, f, rec(f, PIGEON_RECORD_TYPE_DATA, NULL, 0));
    ev(&s, EV_FIN(0), NULL, 0);
    write_seed("session_handshake", "responder-route", &s);

    // A length over 1 MiB on a peer stream, and on the primary stream:
    // each aborts the session (section 4).
    s.n = 0;
    put_u8(&s, 0x04);
    ev(&s, EV_PRIMARY, m, message1(m, route_empty, sizeof(route_empty)));
    ev(&s, EV_PRIMARY, f, rec(f, PIGEON_RECORD_TYPE_DATA, NULL, 0));
    ev(&s, EV_STREAM(0), m, open_frame(m, 1, "chat"));
    ev(&s, EV_OVERSIZE_PEER0, NULL, 0);
    ev(&s, EV_OVERSIZE_PRIMARY, NULL, 0);
    write_seed("session_handshake", "responder-oversize-stream", &s);

    s.n = 0;
    put_u8(&s, 0x04);
    ev(&s, EV_PRIMARY, m, message1(m, route_empty, sizeof(route_empty)));
    ev(&s, EV_PRIMARY, f, rec(f, PIGEON_RECORD_TYPE_DATA, NULL, 0));
    ev(&s, EV_OVERSIZE_PRIMARY, NULL, 0); // the primary's next read (the peer's close)
    ev(&s, EV_DATAGRAM, f, datagram(f, 0, FUZZ_DG_CHANNEL_B, 0, 0, 1, "pong"));
    ev(&s, EV_DATAGRAM, f, datagram(f, 1, FUZZ_DG_CHANNEL_A, 0, 0, 1, "ping"));
    write_seed("session_handshake", "responder-oversize-primary", &s);

    // Initiator: message 2, then the responder's traffic.
    s.n = 0;
    put_u8(&s, 0x01);
    ev(&s, EV_PRIMARY, m, message2(m, NULL, 0));
    session_traffic(&s);
    write_seed("session_handshake", "initiator", &s);
}

static void pairing_seeds(void)
{
    uint8_t m[512], f[64];
    const uint8_t accept = 0x01;
    uint8_t secret[32];
    memset(secret, 0x77, sizeof(secret));
    seed s = {0};
    // Responder, accepting, via pigeon_pairing_finish.
    put_u8(&s, 0x02);
    const uint8_t challenge[32] = {0x52}; // payload 1 is R (section 5.5)
    ev(&s, EV_PRIMARY, m, message1(m, challenge, sizeof(challenge)));
    ev(&s, EV_PRIMARY, f, rec(f, PIGEON_RECORD_TYPE_DATA, NULL, 0)); // confirm
    pigeon_record_cipher c = {.counter = 0};
    size_t n = 0;
    c.counter = 1;
    if (pigeon_record_seal(&c, PIGEON_RECORD_TYPE_DATA, &accept, 1, f, sizeof(f), &n) != 0) abort();
    ev(&s, EV_PRIMARY, f, n); // verdict (counter 1)
    if (pigeon_record_seal(&c, PIGEON_RECORD_TYPE_CLOSE, NULL, 0, f, sizeof(f), &n) != 0) abort();
    ev(&s, EV_PRIMARY, f, n); // close (counter 2)
    ev(&s, EV_FIN(0), NULL, 0);
    write_seed("pairing_ceremony", "responder-accept", &s);

    // Initiator, accepting, via the step calls.
    s.n = 0;
    put_u8(&s, 0x07);
    ev(&s, EV_PRIMARY, m, message2(m, secret, sizeof(secret)));
    c.counter = 0;
    if (pigeon_record_seal(&c, PIGEON_RECORD_TYPE_DATA, &accept, 1, f, sizeof(f), &n) != 0) abort();
    ev(&s, EV_PRIMARY, f, n); // verdict (counter 0)
    if (pigeon_record_seal(&c, PIGEON_RECORD_TYPE_CLOSE, NULL, 0, f, sizeof(f), &n) != 0) abort();
    ev(&s, EV_PRIMARY, f, n); // close (counter 1)
    ev(&s, EV_FIN(0), NULL, 0);
    write_seed("pairing_ceremony", "initiator-accept", &s);

    // Initiator, rejecting.
    s.b[0] = 0x05;
    write_seed("pairing_ceremony", "initiator-reject", &s);
}

// Connect admission (fuzz_admission.c): [mode][R][message 1 or script].
static void admission_seeds(void)
{
    uint8_t m[512], req[600];
    uint8_t r[32];
    memset(r, 0x52, sizeof(r));
    uint8_t session_payload[36] = {0};
    memcpy(session_payload, r, 32);
    session_payload[32] = 3;
    memcpy(session_payload + 33, "api", 3);
    seed s = {0};

    // The session check, a message 1 that carries R and a route.
    put_u8(&s, 0x00);
    put(&s, r, sizeof(r));
    put(&s, m, message1(m, session_payload, sizeof(session_payload)));
    write_seed("admission", "session", &s);

    // The pairing check, a message 1 whose payload is R.
    s.n = 0;
    put_u8(&s, 0x01);
    put(&s, r, sizeof(r));
    put(&s, m, message1(m, r, sizeof(r)));
    write_seed("admission", "pairing", &s);

    // The serve loop: an admit request (seq || R || message 1), a short
    // one, a malformed one, then the end of the control stream.
    s.n = 0;
    put_u8(&s, 0x02);
    put(&s, r, sizeof(r));
    size_t n1 = message1(m, session_payload, sizeof(session_payload));
    memset(req, 0, 8);
    req[0] = 7;
    memcpy(req + 8, r, 32);
    memcpy(req + 40, m, n1);
    ev(&s, EV_PRIMARY, req, 40 + n1);
    ev(&s, EV_PRIMARY, req, 5);
    ev(&s, EV_PRIMARY, req, 12);
    ev(&s, EV_FIN(0), NULL, 0);
    write_seed("admission", "serve", &s);
}

static void noise_seeds(void)
{
    uint8_t m[512];
    seed s = {0};
    put_u8(&s, 0x00);
    put_u8(&s, 64);
    const uint8_t route[4] = {3, 'a', 'p', 'i'};
    put(&s, m, message1(m, route, sizeof(route)));
    write_seed("noise", "responder", &s);
    s.n = 0;
    put_u8(&s, 0x01);
    put_u8(&s, 64);
    uint8_t secret[32];
    memset(secret, 0x77, sizeof(secret));
    put(&s, m, message2(m, secret, sizeof(secret)));
    write_seed("noise", "initiator", &s);
}

static void codec_seeds(void)
{
    pigeon_pairing_token *t = NULL;
    pigeon_pairing_token_args ta = {
        .responder_static_public = g_res.public_key,
        .relay_instance_id = "AbCdEfGhIjKlMnOpQrStUv",
        .relay_url = "https://relay.example:4433",
        .expiry = 1900000000,
    };
    uint8_t bin[PIGEON_PAIRING_TOKEN_MAX_LEN];
    size_t n = 0;
    char text[PIGEON_PAIRING_TOKEN_TEXT_CAP];
    if (pigeon_pairing_token_new(&ta, &t) != 0 ||
        pigeon_pairing_token_encode(t, bin, sizeof(bin), &n) != 0 ||
        pigeon_pairing_token_encode_text(t, text, sizeof(text)) != 0) {
        abort();
    }
    pigeon_pairing_token_free(t);
    seed s = {0};
    put_u8(&s, 0);
    put(&s, bin, n);
    write_seed("pairing_codec", "token", &s);
    s.n = 0;
    put_u8(&s, 1);
    put(&s, text, strlen(text));
    write_seed("pairing_codec", "token-text", &s);

    pigeon_pairing_record r;
    memset(&r, 0, sizeof(r));
    r.role = PIGEON_PAIRING_ROLE_INITIATOR;
    memcpy(r.local_static_public, g_ini.public_key, 32);
    memcpy(r.peer_static_public, g_res.public_key, 32);
    memset(r.pairing_secret, 0x77, 32);
    snprintf(r.relay_url, sizeof(r.relay_url), "%s", "https://relay.example:4433");
    if (pigeon_instance_id_from_public_key(g_res.public_key, r.peer_instance_id,
                                           sizeof(r.peer_instance_id)) != 0) {
        abort();
    }
    uint8_t enc[PIGEON_PAIRING_RECORD_MAX_LEN];
    if (pigeon_pairing_record_encode(&r, enc, sizeof(enc), &n) != 0) abort();
    s.n = 0;
    put_u8(&s, 2);
    put(&s, enc, n);
    write_seed("pairing_codec", "record", &s);
}

static void chunk(seed *s, const uint8_t *p, size_t n)
{
    put_u16(s, n);
    put(s, p, n);
}

static void record_seeds(void)
{
    uint8_t f[512];
    seed s = {0};
    put_u8(&s, 0);
    put_u8(&s, 0); // counter from 0
    pigeon_record_cipher c = {.counter = 0};
    size_t n = 0;
    const char *msgs[] = {"one", "", "three"};
    for (size_t i = 0; i < 3; i++) {
        if (pigeon_record_seal(&c, PIGEON_RECORD_TYPE_DATA, (const uint8_t *)msgs[i], strlen(msgs[i]),
                               f, sizeof(f), &n) != 0) {
            abort();
        }
        chunk(&s, f, n);
    }
    if (pigeon_record_seal(&c, PIGEON_RECORD_TYPE_CLOSE, NULL, 0, f, sizeof(f), &n) != 0) abort();
    chunk(&s, f, n);
    write_seed("record", "streams", &s);

    s.n = 0;
    put_u8(&s, 1);
    chunk(&s, f, open_frame(f, 1, "chat"));
    chunk(&s, f, open_frame(f, 3, "x"));
    chunk(&s, f, open_frame_n(f, 2, "\0pigeon.goaway", 14));
    chunk(&s, f, open_frame(f, 3, "dup"));
    chunk(&s, f, open_frame(f, 2000, "far"));
    chunk(&s, f, open_frame(f, 1, "old"));
    write_seed("record", "first-frames", &s);

    s.n = 0;
    put_u8(&s, 2);
    chunk(&s, f, datagram(f, 0, 1, 0, 0, 1, "a"));
    chunk(&s, f, datagram(f, 2, 1, 4, 0, 3, "b"));
    chunk(&s, f, datagram(f, 1, 1, 4, 1, 3, "c"));
    chunk(&s, f, datagram(f, 100, 2, 0, 0, 1, "d"));
    chunk(&s, f, datagram(f, 2, 1, 4, 0, 3, "b"));
    chunk(&s, f, datagram(f, 40, 1, 0, 0, 1, "e"));
    write_seed("record", "datagrams", &s);
}

// fuzz_record mode 3: chunks of candidate stream names.
static void name_seeds(void)
{
    seed s = {0};
    put_u8(&s, 3);
    const char *names[] = {"chat", "caf\xc3\xa9", "a\xed\xa0\x80z", "\xf4\x90\x80\x80", "x"};
    for (size_t i = 0; i < 5; i++) chunk(&s, (const uint8_t *)names[i], strlen(names[i]));
    chunk(&s, (const uint8_t *)"\0pigeon.lan", 11);
    write_seed("record", "names", &s);
}

// fuzz_lan_offer: the offer Go's encoding/json writes, and variants.
static void lan_offer_seeds(void)
{
    seed s = {0};
    const char *good = "{\"addr\":\"192.168.1.20:4433\",\"challenge\":\"AAECAwQFBgcICQoLDA0ODw==\","
                       "\"cert_hash\":\"AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=\"}";
    put(&s, good, strlen(good));
    write_seed("lan_offer", "with-hash", &s);
    s.n = 0;
    const char *v6 = "{ \"addr\" : \"[fe80::1]:4433\" , \"challenge\" : \"AAEC\" }";
    put(&s, v6, strlen(v6));
    write_seed("lan_offer", "ipv6", &s);
    s.n = 0;
    const char *esc = "{\"addr\":\"h\\u0061.lan:9\",\"challenge\":\"AA==\",\"x\":\"\\/\"}";
    put(&s, esc, strlen(esc));
    write_seed("lan_offer", "escapes", &s);
}

// fuzz_trust: [mode][bytes].
static void trust_seeds(void)
{
    seed s = {0};
    put_u8(&s, 0);
    const char *pem = "-----BEGIN CERTIFICATE-----\nMIIBkTCB+wIJAKHBfpegPjMCMA0GCSqGSIb3DQEBCwUAMA0xCzAJBgNVBAYTAkFV\n"
                      "-----END CERTIFICATE-----\n";
    put(&s, pem, strlen(pem));
    write_seed("trust", "pem-truncated", &s);
    s.n = 0;
    put_u8(&s, 1);
    put(&s, pem, strlen(pem));
    write_seed("trust", "pem-file", &s);
    s.n = 0;
    put_u8(&s, 2);
    put(&s, "2001:db8::1", 11);
    write_seed("trust", "host-v6", &s);
    s.n = 0;
    put_u8(&s, 2);
    put(&s, "relay.example", 13);
    write_seed("trust", "host-dns", &s);
}

// fuzz_stateful operations: [op][a][b], and a fourth byte after a net op
// (OP_NET). The op numbers are the harness's enum: 0 send on a stream,
// 1 send a datagram, 2 close a stream, 3 attacker op, 4 deliver the
// oldest, 5 receive on a stream, 6 receive a datagram, 7 accept a
// stream, 8 bare FIN or reset, 9 close the session. `a` bit 0 is the
// side, bit 1 the opener of the stream, bits 2+ the stream slot.
static void stateful_seeds(void)
{
    seed s = {0};
    // A sends three messages on a stream and closes it; every frame is
    // delivered in order; B accepts and reads three messages and the
    // clean end; then one datagram each way.
    const uint8_t sends[] = {0, 0, 5, 0, 0, 10, 0, 0, 0, 2, 0, 0};
    put(&s, sends, sizeof(sends));
    for (int i = 0; i < 6; i++) { const uint8_t o[] = {4, 0, 0}; put(&s, o, 3); }
    const uint8_t acc[] = {7, 1, 0};
    put(&s, acc, 3);
    for (int i = 0; i < 5; i++) { const uint8_t o[] = {5, 1, 0}; put(&s, o, 3); }
    const uint8_t dg[] = {1, 0, 10, 4, 0, 0, 6, 1, 0, 1, 1, 7, 4, 0, 0, 6, 0, 0};
    put(&s, dg, sizeof(dg));
    write_seed("stateful", "happy", &s);

    // The attacker: replies on an accepted stream, a datagram of three
    // parts, a duplicate, a flipped bit, a truncation, a splice, a bare FIN.
    s.n = 0;
    const uint8_t att[] = {
        0, 0, 3, 4, 0, 0, 7, 1, 0, 0, 1, 4, 4, 0, 0, 5, 1, 0, 5, 0, 0,
        1, 0, 200, 1, 0, 3, 3, 1, 2, 0, 3, 0, 3, 1, 6, 1, 0, 6, 1, 1,
        3, 0, 2, 0, 3, 0, 3, 9, 5, 1, 0, 8, 0, 3, 5, 1, 0, 3, 0, 5, 7, 5, 1, 0,
        3, 0, 4, 2, 3, 0, 6, 1, 3, 0, 7, 0, 9, 0, 0,
    };
    put(&s, att, sizeof(att));
    write_seed("stateful", "attacks", &s);

    // The same datagram delivered twice: the replay window must refuse the
    // second. (net: [3][index][mode][arg]; mode 2 delivers and keeps.)
    s.n = 0;
    const uint8_t dgdup[] = {1, 0, 10, 3, 0, 2, 0, 3, 0, 0, 0, 6, 1, 0, 6, 1, 0};
    put(&s, dgdup, sizeof(dgdup));
    write_seed("stateful", "datagram-duplicate", &s);

    // Three messages arrive out of order (m1, m0, m2): the record counters
    // must refuse them, not deliver them in the wrong order.
    s.n = 0;
    const uint8_t reorder[] = {0, 0, 3, 0, 0, 4, 0, 0, 5, 4, 0, 0, 7, 1, 0,
                               3, 1, 0, 0, 3, 0, 0, 0, 3, 0, 0, 0, 5, 1, 0, 5, 1, 0, 5, 1, 0};
    put(&s, reorder, sizeof(reorder));
    write_seed("stateful", "stream-reorder", &s);

    // The middle message is dropped; the one after it must not be delivered.
    s.n = 0;
    const uint8_t drop[] = {0, 0, 3, 0, 0, 4, 0, 0, 5, 4, 0, 0, 7, 1, 0,
                            3, 0, 0, 0, 3, 0, 1, 0, 3, 0, 0, 0, 5, 1, 0, 5, 1, 0, 5, 1, 0};
    put(&s, drop, sizeof(drop));
    write_seed("stateful", "stream-drop", &s);

    // A message delivered twice must not be delivered twice.
    s.n = 0;
    const uint8_t dup[] = {0, 0, 3, 0, 0, 4, 4, 0, 0, 7, 1, 0,
                           3, 0, 2, 0, 3, 0, 0, 0, 3, 0, 0, 0, 5, 1, 0, 5, 1, 0, 5, 1, 0};
    put(&s, dup, sizeof(dup));
    write_seed("stateful", "stream-duplicate", &s);

    // A frame of one stream delivered on another (mode 6 retargets it).
    s.n = 0;
    const uint8_t cross[] = {0, 0, 3, 0, 4, 3, 4, 0, 0, 3, 1, 0, 0, 7, 1, 0, 7, 1, 0,
                             3, 1, 6, 1, 3, 0, 6, 2, 5, 1, 0, 5, 5, 0};
    put(&s, cross, sizeof(cross));
    write_seed("stateful", "stream-cross", &s);

    // The sender's own frame reflected back to it (mode 7).
    s.n = 0;
    const uint8_t reflect[] = {0, 0, 3, 4, 0, 0, 3, 0, 7, 0, 5, 0, 0};
    put(&s, reflect, sizeof(reflect));
    write_seed("stateful", "stream-reflect", &s);

    // A bare FIN where a close record should be, then a read.
    s.n = 0;
    const uint8_t fin[] = {0, 0, 3, 4, 0, 0, 7, 1, 0, 5, 1, 0, 8, 1, 0, 5, 1, 0};
    put(&s, fin, sizeof(fin));
    write_seed("stateful", "stream-bare-fin", &s);
}

static void wire_seeds(void)
{
    seed s = {0};
    const uint8_t varint[] = {0, 32, 0xac, 0x02};
    put(&s, varint, sizeof(varint));
    write_seed("wire", "uvarint", &s);
    s.n = 0;
    const uint8_t cut[] = {0, 32, 0xac}; // a continuation byte, then the input ends
    put(&s, cut, sizeof(cut));
    write_seed("wire", "uvarint-truncated", &s);
    s.n = 0;
    put(&s, varint, sizeof(varint));
    const char *greetings[] = {"connect:AbCd", "register:tok:id", "listen::id", "register"};
    for (size_t i = 0; i < 4; i++) {
        s.n = 0;
        put_u8(&s, 1);
        put_u8(&s, 32);
        put(&s, greetings[i], strlen(greetings[i]));
        char name[32];
        snprintf(name, sizeof(name), "greeting-%zu", i);
        write_seed("wire", name, &s);
    }
    s.n = 0;
    put_u8(&s, 2);
    put_u8(&s, 0);
    for (uint8_t k = 0; k < 24; k++) {
        put_u8(&s, k);
        put_u8(&s, (uint8_t)(k / 2));
    }
    write_seed("wire", "machines", &s);

    s.n = 0;
    put_u8(&s, 3);
    put_u8(&s, 0);
    const uint8_t frame[] = {0, 0, 0, 5, 'h', 'e', 'l', 'l', 'o'};
    put(&s, frame, sizeof(frame));
    write_seed("wire", "frame-header", &s);
}

// fuzz_ngtcp2_recv operations: [op][arg] (+ [len u16][bytes]). arg
// 0x21 names peer stream 33 and handle 1; arg 0 the primary (handle 0).
#define NG_OPEN 0
#define NG_DATA 1
#define NG_DATA_FIN 0x81
#define NG_CLOSE 2
#define NG_RESET_CB 3
#define NG_ACCEPT 5
#define NG_READ 6
#define NG_RESET 7
#define NG_RELEASE 8
#define NG_DGRAM_IN 10
#define NG_DGRAM_READ 11
#define NG_DEADLINE 13
#define NG_READ_CAP 17
#define NG_DISCARD 18
#define NG_GREETING_ACK 14
#define NG_CHALLENGE 15
#define NG_PEER_ARG 0x21
#define NG_PRIMARY_ARG 0

static void ng_op(seed *s, uint8_t op, uint8_t arg)
{
    put_u8(s, op);
    put_u8(s, arg);
}

static void ng_data(seed *s, uint8_t op, uint8_t arg, const uint8_t *p, size_t n)
{
    ng_op(s, op, arg);
    put_u16(s, n);
    put(s, p, n);
}

static void ngtcp2_seeds(void)
{
    const uint8_t frame[] = {0, 0, 0, 3, 'y', 'e', 's'};
    seed s = {0};
    ng_op(&s, NG_OPEN, NG_PEER_ARG);
    ng_data(&s, NG_DATA, NG_PEER_ARG, frame, 3);
    ng_data(&s, NG_DATA_FIN, NG_PEER_ARG, frame + 3, sizeof(frame) - 3);
    ng_op(&s, NG_ACCEPT, NG_PEER_ARG);
    ng_op(&s, NG_READ, NG_PEER_ARG);
    put_u16(&s, 8);
    ng_op(&s, NG_READ, NG_PEER_ARG);
    put_u16(&s, 8);
    ng_op(&s, NG_CLOSE, NG_PEER_ARG);
    ng_op(&s, NG_RELEASE, NG_PEER_ARG);
    write_seed("ngtcp2_recv", "peer-stream", &s);

    s.n = 0;
    ng_data(&s, NG_DATA, NG_PRIMARY_ARG, frame, sizeof(frame));
    ng_data(&s, NG_DATA, NG_PRIMARY_ARG, frame, sizeof(frame));
    ng_op(&s, NG_DEADLINE | 0x40, 5);
    ng_op(&s, NG_READ, NG_PRIMARY_ARG);
    put_u16(&s, 8);
    ng_op(&s, NG_RESET_CB, NG_PRIMARY_ARG);
    ng_op(&s, NG_READ, NG_PRIMARY_ARG);
    put_u16(&s, 8);
    write_seed("ngtcp2_recv", "primary", &s);

    s.n = 0;
    for (uint8_t i = 0; i < 4; i++) {
        uint8_t d[16] = {i};
        ng_data(&s, NG_DGRAM_IN, i, d, sizeof(d));
    }
    ng_op(&s, NG_DGRAM_READ, 0);
    put_u16(&s, 4);
    ng_op(&s, NG_DGRAM_READ, 0);
    put_u16(&s, 64);
    ng_op(&s, NG_OPEN, NG_PEER_ARG);
    ng_op(&s, NG_ACCEPT, NG_PEER_ARG);
    ng_op(&s, NG_RESET, NG_PEER_ARG);
    ng_op(&s, NG_CLOSE | 0x80, NG_PEER_ARG);
    write_seed("ngtcp2_recv", "datagrams-reset", &s);

    // A length over 1 MiB (section 4), the read cap, and the discard of
    // datagrams that arrived before key confirmation (section 7).
    s.n = 0;
    {
        const uint8_t over[] = {0x00, 0x10, 0x00, 0x01};
        ng_op(&s, NG_OPEN, NG_PEER_ARG);
        ng_data(&s, NG_DATA, NG_PEER_ARG, over, sizeof(over));
        ng_op(&s, NG_ACCEPT, NG_PEER_ARG);
        ng_op(&s, NG_READ, NG_PEER_ARG);
        put_u16(&s, 8);
        uint8_t d[16] = {9};
        ng_data(&s, NG_DGRAM_IN, 0, d, sizeof(d));
        ng_data(&s, NG_DGRAM_IN, 1, d, sizeof(d));
        // A frame arrives and is read (the confirm record), then two more
        // datagrams: the discard keeps those and drops the first two.
        ng_data(&s, NG_DATA, NG_PRIMARY_ARG, frame, sizeof(frame));
        ng_op(&s, NG_READ, NG_PRIMARY_ARG);
        put_u16(&s, 8);
        ng_data(&s, NG_DGRAM_IN, 2, d, sizeof(d));
        ng_data(&s, NG_DGRAM_IN, 3, d, sizeof(d));
        ng_op(&s, NG_DISCARD, 0);
        ng_op(&s, NG_DGRAM_READ, 0);
        put_u16(&s, 64);
        ng_op(&s, NG_READ_CAP, 1);
        ng_op(&s, NG_READ_CAP | 0x80, 0);
        ng_op(&s, NG_DEADLINE | 0x40, 5);
        ng_op(&s, NG_READ_CAP, 1);
        ng_op(&s, NG_DGRAM_READ, 0);
        put_u16(&s, 64);
    }
    write_seed("ngtcp2_recv", "oversize-cap-discard", &s);

    // The relay's greeting ack (a REGISTER ack: instance ID, then a
    // 32-byte listen capability) and its 32-byte ownership challenge.
    s.n = 0;
    {
        uint8_t ack[4 + 3 + PIGEON_LISTEN_CAPABILITY_LEN] = {0, 0, 0, 3 + PIGEON_LISTEN_CAPABILITY_LEN};
        memcpy(ack + 4, "abc", 3);
        ng_data(&s, NG_DATA, NG_PRIMARY_ARG, ack, sizeof(ack));
        ng_op(&s, NG_GREETING_ACK, 1); // REGISTER, no preset ID
        uint8_t chal[4 + PIGEON_RELAY_AUTH_CHALLENGE_LEN] = {0, 0, 0, PIGEON_RELAY_AUTH_CHALLENGE_LEN};
        ng_data(&s, NG_DATA, NG_PRIMARY_ARG, chal, sizeof(chal));
        ng_op(&s, NG_CHALLENGE, 5);
    }
    write_seed("ngtcp2_recv", "relay-frames", &s);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: gen_seeds <corpus-dir>\n");
        return 2;
    }
    g_dir = argv[1];
    mkdir(g_dir, 0755);
    if (sodium_init() < 0) return 1;
    fuzz_keypair(&g_ini, 0x10);
    fuzz_keypair(&g_res, 0x40);
    fuzz_keypair(&g_eph, 0x70);
    session_seeds();
    pairing_seeds();
    admission_seeds();
    noise_seeds();
    codec_seeds();
    record_seeds();
    wire_seeds();
    name_seeds();
    lan_offer_seeds();
    trust_seeds();
    stateful_seeds();
    ngtcp2_seeds();
    return 0;
}
