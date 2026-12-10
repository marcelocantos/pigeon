// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Protocol v2 pairing (🎯T73.5): token and record codecs, the "pair"
// handshake over the in-memory loopback, single use, expiry, verdicts,
// and the attacker and tampering cases of the acceptance list. Each
// ceremony is stepped on one thread: the loopback queues every message,
// so a side's read finds what the peer has already sent.

#include "pigeon.h"
#include "loopback.h"
#include "ctl_transport.h"

#include <sodium.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int tests_run = 0;
static int tests_passed = 0;

#define TEST(name) \
    do { \
        tests_run++; \
        printf("  %-66s", name); \
    } while (0)

#define PASS() \
    do { \
        tests_passed++; \
        printf("OK\n"); \
    } while (0)

#define FAIL(msg) \
    do { \
        printf("FAIL: %s (line %d)\n", msg, __LINE__); \
    } while (0)

#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { FAIL(msg); goto out; } \
    } while (0)

// A token lives this long in the tests that do not exercise expiry.
#define TEST_TOKEN_TTL_SECONDS 600
// The expiry test waits past a token this short-lived.
#define TEST_SHORT_TTL_SECONDS 1
#define TEST_SHORT_TTL_WAIT_SECONDS 2
// A listen parked on a token that expires in TEST_SHORT_TTL_SECONDS must
// return within TEST_PARKED_BOUND_MS of the call; the alarm kills the
// process (a red run) if it hangs instead.
#define TEST_PARKED_BOUND_MS 3000
#define TEST_PARKED_ALARM_SECONDS 15

static const char k_relay_id[] = "0123456789abcdef0123456789abcdef"; // relay-assigned: 32 hex
static const char k_relay_url[] = "https://relay.example.com/p"; // 75 + 32 + 27: not a multiple of 3

static uint64_t now_seconds(void)
{
    return (uint64_t)time(NULL);
}

// --- A tampering transport: wraps another and flips one byte of the
// N-th frame it sends (0-based), as a hostile relay could. ---

typedef struct {
    pigeon_transport inner;
    int              sent;
    int              target;      // frame index to tamper, or -1
    size_t           flip_offset; // byte to flip within that frame
} tamper_transport;

static int tamper_send(void *ud, pigeon_stream_handle *h, const uint8_t *data, size_t len)
{
    tamper_transport *t = (tamper_transport *)ud;
    int index = t->sent++;
    if (index != t->target || t->flip_offset >= len) {
        return t->inner.send_on_stream(t->inner.userdata, h, data, len);
    }
    uint8_t copy[PIGEON_MAX_MSG < 4096 ? PIGEON_MAX_MSG : 4096];
    if (len > sizeof(copy)) return -1;
    memcpy(copy, data, len);
    copy[t->flip_offset] ^= 0x01;
    return t->inner.send_on_stream(t->inner.userdata, h, copy, len);
}

static int tamper_recv(void *ud, pigeon_stream_handle *h, uint8_t *buf, size_t cap, size_t *out_len)
{
    tamper_transport *t = (tamper_transport *)ud;
    return t->inner.recv_on_stream(t->inner.userdata, h, buf, cap, out_len);
}

static int tamper_close(void *ud, pigeon_stream_handle *h)
{
    tamper_transport *t = (tamper_transport *)ud;
    return t->inner.close_stream(t->inner.userdata, h);
}

static int tamper_deadline(void *ud, uint32_t timeout_ms, unsigned flags)
{
    tamper_transport *t = (tamper_transport *)ud;
    return t->inner.set_read_deadline(t->inner.userdata, timeout_ms, flags);
}

static void tamper_abort(void *ud, uint64_t code)
{
    tamper_transport *t = (tamper_transport *)ud;
    t->inner.abort(t->inner.userdata, code);
}

static void tamper_fill(pigeon_transport *out, tamper_transport *t)
{
    memset(out, 0, sizeof(*out));
    out->userdata = t;
    out->send_on_stream = tamper_send;
    out->recv_on_stream = tamper_recv;
    out->close_stream = tamper_close;
    out->set_read_deadline = tamper_deadline;
    out->abort = tamper_abort;
}

// --- Fixture: two identities, a responder token and a connected pair
// of loopback endpoints with the primary stream open. ---

typedef struct {
    pigeon_keypair           ini_kp, res_kp;
    pigeon_noise_static_key  ini_id, res_id;
    pigeon_pairing_token    *res_token; // minted by the responder
    pigeon_pairing_token    *ini_token; // decoded by the initiator from the text
    pigeon_loopback_endpoint *ini_ep, *res_ep;
    pigeon_transport         ini_lb, res_lb;           // loopback transports
    tamper_transport         ini_tamper, res_tamper;   // what each side sends through
    pigeon_transport         ini_t, res_t;
    pigeon_stream_handle    *ini_primary, *res_primary;
    pigeon_pairing          *ini, *res;
} fixture;

static void fixture_free(fixture *f)
{
    pigeon_pairing_free(f->ini);
    pigeon_pairing_free(f->res);
    pigeon_pairing_token_free(f->ini_token);
    pigeon_pairing_token_free(f->res_token);
    pigeon_loopback_free(f->ini_ep);
    pigeon_loopback_free(f->res_ep);
    sodium_memzero(f, sizeof(*f));
}

// Reconnects the transport (a fresh bridged connection) without
// touching identities or tokens.
static int fixture_connect(fixture *f)
{
    pigeon_pairing_free(f->ini);
    pigeon_pairing_free(f->res);
    f->ini = f->res = NULL;
    pigeon_loopback_free(f->ini_ep);
    pigeon_loopback_free(f->res_ep);
    f->ini_ep = pigeon_loopback_new();
    f->res_ep = pigeon_loopback_new();
    if (!f->ini_ep || !f->res_ep) return -1;
    pigeon_loopback_pair(f->ini_ep, f->res_ep);
    pigeon_loopback_fill_transport(&f->ini_lb, f->ini_ep);
    pigeon_loopback_fill_transport(&f->res_lb, f->res_ep);
    f->ini_tamper = (tamper_transport){.inner = f->ini_lb, .target = -1};
    f->res_tamper = (tamper_transport){.inner = f->res_lb, .target = -1};
    tamper_fill(&f->ini_t, &f->ini_tamper);
    tamper_fill(&f->res_t, &f->res_tamper);
    if (f->ini_lb.open_stream(f->ini_lb.userdata, &f->ini_primary) != 0) return -1;
    if (f->res_lb.accept_stream(f->res_lb.userdata, &f->res_primary) != 0) return -1;
    return 0;
}

// Text round trip: what the QR code carries.
static int token_via_text(const pigeon_pairing_token *t, pigeon_pairing_token **out)
{
    char text[PIGEON_PAIRING_TOKEN_TEXT_CAP];
    if (pigeon_pairing_token_encode_text(t, text, sizeof(text)) != PIGEON_OK) return -1;
    return pigeon_pairing_token_decode_text(text, strlen(text), out) == PIGEON_OK ? 0 : -1;
}

static int fixture_init(fixture *f, uint64_t expiry)
{
    memset(f, 0, sizeof(*f));
    if (pigeon_generate_keypair(&f->ini_kp) != 0 || pigeon_generate_keypair(&f->res_kp) != 0) return -1;
    pigeon_noise_static_key_from_keypair(&f->ini_id, &f->ini_kp);
    pigeon_noise_static_key_from_keypair(&f->res_id, &f->res_kp);
    pigeon_pairing_token_args ta = {
        .responder_static_public = f->res_kp.public_key,
        .relay_instance_id = k_relay_id,
        .relay_url = k_relay_url,
        .expiry = expiry,
    };
    if (pigeon_pairing_token_new(&ta, &f->res_token) != PIGEON_OK) return -1;
    if (token_via_text(f->res_token, &f->ini_token) != 0) return -1;
    return fixture_connect(f);
}

// The relay's admission challenge (section 5.5); with no relay in these
// tests, any 32 bytes.
static const uint8_t k_challenge[PIGEON_ADMIT_CHALLENGE_LEN] = {
    0x5a, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
    0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0xa5,
};

static int fixture_new_ceremonies(fixture *f)
{
    pigeon_pairing_args ia = {
        .token = f->ini_token, .identity = &f->ini_id,
        .transport = &f->ini_t, .primary = f->ini_primary, .challenge = k_challenge,
    };
    pigeon_pairing_args ra = {
        .token = f->res_token, .identity = &f->res_id,
        .transport = &f->res_t, .primary = f->res_primary,
    };
    int rv = pigeon_pairing_initiator_new(&ia, &f->ini);
    if (rv != PIGEON_OK) return rv;
    return pigeon_pairing_responder_new(&ra, &f->res);
}

// Both handshakes, stepped in wire order.
static int fixture_handshake(fixture *f)
{
    int rv = pigeon_pairing_write_message1(f->ini);
    if (rv == PIGEON_OK) rv = pigeon_pairing_read_message1(f->res);
    if (rv == PIGEON_OK) rv = pigeon_pairing_read_message2(f->ini);
    if (rv == PIGEON_OK) rv = pigeon_pairing_read_confirm(f->res);
    return rv;
}

// --- Tests ---

static void test_token_roundtrip(void)
{
    TEST("token: binary and base64url-nopad text round trip");
    fixture f;
    uint64_t expiry = now_seconds() + TEST_TOKEN_TTL_SECONDS;
    CHECK(fixture_init(&f, expiry) == 0, "fixture");

    uint8_t a[PIGEON_PAIRING_TOKEN_MAX_LEN], b[PIGEON_PAIRING_TOKEN_MAX_LEN];
    size_t alen = 0, blen = 0;
    CHECK(pigeon_pairing_token_encode(f.res_token, a, sizeof(a), &alen) == PIGEON_OK, "encode");
    CHECK(alen == 75 + strlen(k_relay_id) + strlen(k_relay_url), "length is 75 + N + U");
    CHECK(a[0] == PIGEON_PAIRING_TOKEN_VERSION, "version byte");
    CHECK(pigeon_pairing_token_encode(f.ini_token, b, sizeof(b), &blen) == PIGEON_OK, "re-encode");
    CHECK(alen == blen && memcmp(a, b, alen) == 0, "text round trip is byte-exact");
    CHECK(pigeon_pairing_token_expiry(f.ini_token) == expiry, "expiry");
    CHECK(strcmp(pigeon_pairing_token_relay_instance_id(f.ini_token), k_relay_id) == 0, "relay ID");
    CHECK(strcmp(pigeon_pairing_token_relay_url(f.ini_token), k_relay_url) == 0, "relay URL");
    uint8_t rs[PIGEON_NOISE_KEY_LEN];
    CHECK(pigeon_pairing_token_responder_static(f.ini_token, rs) == PIGEON_OK &&
              memcmp(rs, f.res_kp.public_key, sizeof(rs)) == 0, "responder static key");

    char text[PIGEON_PAIRING_TOKEN_TEXT_CAP];
    CHECK(pigeon_pairing_token_encode_text(f.res_token, text, sizeof(text)) == PIGEON_OK, "text");
    for (const char *c = text; *c; c++) {
        CHECK((*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') ||
                  *c == '-' || *c == '_', "text is base64url without padding");
    }
    PASS();
out:
    fixture_free(&f);
}

static void test_token_decode_rejects(void)
{
    TEST("token: decoder rejects malformed binary and text");
    fixture f;
    pigeon_pairing_token *t = NULL;
    CHECK(fixture_init(&f, now_seconds() + TEST_TOKEN_TTL_SECONDS) == 0, "fixture");
    uint8_t good[PIGEON_PAIRING_TOKEN_MAX_LEN + 1];
    size_t len = 0;
    CHECK(pigeon_pairing_token_encode(f.res_token, good, sizeof(good), &len) == PIGEON_OK, "encode");
    uint8_t bad[PIGEON_PAIRING_TOKEN_MAX_LEN + 1];

    memcpy(bad, good, len);
    bad[0] = 0x01;
    CHECK(pigeon_pairing_token_decode(bad, len, &t) == PIGEON_ERR_MALFORMED, "version 0x01");

    memcpy(bad, good, len);
    bad[len] = 0x00;
    CHECK(pigeon_pairing_token_decode(bad, len + 1, &t) == PIGEON_ERR_MALFORMED, "trailing byte");
    CHECK(pigeon_pairing_token_decode(good, len - 1, &t) == PIGEON_ERR_MALFORMED, "truncated");

    memcpy(bad, good, len);
    bad[73] = 0; // N = 0
    CHECK(pigeon_pairing_token_decode(bad, len, &t) == PIGEON_ERR_MALFORMED, "N = 0");

    memcpy(bad, good, len);
    bad[74] = ' '; // not printable ASCII without space
    CHECK(pigeon_pairing_token_decode(bad, len, &t) == PIGEON_ERR_MALFORMED, "bad relay ID char");

    memcpy(bad, good, len);
    bad[74 + strlen(k_relay_id) + 1] = 0xFF; // not UTF-8
    CHECK(pigeon_pairing_token_decode(bad, len, &t) == PIGEON_ERR_MALFORMED, "relay URL not UTF-8");

    char text[PIGEON_PAIRING_TOKEN_TEXT_CAP + 2];
    CHECK(pigeon_pairing_token_encode_text(f.res_token, text, sizeof(text)) == PIGEON_OK, "text");
    size_t tlen = strlen(text);
    char bad_text[sizeof(text)];
    memcpy(bad_text, text, tlen + 1);
    bad_text[3] = '+'; // standard alphabet, not base64url
    CHECK(pigeon_pairing_token_decode_text(bad_text, tlen, &t) == PIGEON_ERR_MALFORMED, "'+' rejected");
    memcpy(bad_text, text, tlen);
    bad_text[tlen] = '=';
    CHECK(pigeon_pairing_token_decode_text(bad_text, tlen + 1, &t) == PIGEON_ERR_MALFORMED, "padding");
    // The last character carries unused low bits when 3 does not divide
    // the length; setting them gives a non-canonical encoding.
    CHECK(len % 3 != 0, "fixture length leaves unused bits");
    memcpy(bad_text, text, tlen + 1);
    const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    const char *pos = strchr(alphabet, text[tlen - 1]);
    CHECK(pos != NULL, "last char in alphabet");
    bad_text[tlen - 1] = alphabet[((size_t)(pos - alphabet)) | 1];
    CHECK(bad_text[tlen - 1] != text[tlen - 1], "flipped an unused bit");
    CHECK(pigeon_pairing_token_decode_text(bad_text, tlen, &t) == PIGEON_ERR_MALFORMED, "non-canonical");
    CHECK(t == NULL, "no token on failure");
    PASS();
out:
    pigeon_pairing_token_free(t);
    fixture_free(&f);
}

// Checks one side's record against the identities it should name.
static int check_record(const pigeon_pairing_record *r, uint8_t role,
                        const pigeon_keypair *local, const pigeon_keypair *peer)
{
    char peer_id[PIGEON_INSTANCE_ID_LEN + 1];
    if (pigeon_instance_id_from_public_key(peer->public_key, peer_id, sizeof(peer_id)) != 0) return -1;
    if (r->role != role) return -1;
    if (memcmp(r->local_static_public, local->public_key, PIGEON_NOISE_KEY_LEN) != 0) return -1;
    if (memcmp(r->peer_static_public, peer->public_key, PIGEON_NOISE_KEY_LEN) != 0) return -1;
    if (strcmp(r->peer_instance_id, peer_id) != 0) return -1;
    if (strcmp(r->relay_url, k_relay_url) != 0) return -1;
    return 0;
}

static void test_happy_path(void)
{
    TEST("pairing: happy path, matching codes and records");
    fixture f;
    pigeon_pairing_record ir, rr;
    memset(&ir, 0, sizeof(ir));
    memset(&rr, 0, sizeof(rr));
    CHECK(fixture_init(&f, now_seconds() + TEST_TOKEN_TTL_SECONDS) == 0, "fixture");
    CHECK(fixture_new_ceremonies(&f) == PIGEON_OK, "new");

    char code[PIGEON_PAIRING_CODE_LEN + 1];
    CHECK(pigeon_pairing_code(f.ini, code) == PIGEON_ERR_STATE, "no initiator code before the handshake");
    CHECK(pigeon_pairing_send_verdict(f.ini, true) == PIGEON_ERR_STATE, "no verdict before the code");

    CHECK(pigeon_pairing_write_message1(f.ini) == PIGEON_OK, "message 1");
    CHECK(pigeon_pairing_read_message1(f.res) == PIGEON_OK, "read message 1");
    CHECK(pigeon_pairing_code(f.res, code) == PIGEON_ERR_STATE, "no responder code before confirm");
    CHECK(pigeon_pairing_read_message2(f.ini) == PIGEON_OK, "read message 2");
    CHECK(!pigeon_pairing_token_used(f.res_token), "psk not consumed before confirm");
    CHECK(pigeon_pairing_read_confirm(f.res) == PIGEON_OK, "read confirm");
    CHECK(pigeon_pairing_token_used(f.res_token), "confirm consumes the psk");

    char icode[PIGEON_PAIRING_CODE_LEN + 1], rcode[PIGEON_PAIRING_CODE_LEN + 1];
    CHECK(pigeon_pairing_code(f.ini, icode) == PIGEON_OK, "initiator code");
    CHECK(pigeon_pairing_code(f.res, rcode) == PIGEON_OK, "responder code");
    CHECK(strlen(icode) == PIGEON_PAIRING_CODE_LEN, "6 digits");
    CHECK(strcmp(icode, rcode) == 0, "codes match");

    CHECK(pigeon_pairing_send_verdict(f.ini, true) == PIGEON_OK, "initiator verdict");
    CHECK(pigeon_pairing_send_verdict(f.res, true) == PIGEON_OK, "responder verdict");
    CHECK(pigeon_pairing_send_verdict(f.res, true) == PIGEON_ERR_STATE, "one verdict only");
    CHECK(pigeon_pairing_read_verdict(f.ini) == PIGEON_OK, "initiator reads accept");
    CHECK(pigeon_pairing_read_verdict(f.res) == PIGEON_OK, "responder reads accept");
    CHECK(pigeon_pairing_close(f.ini) == PIGEON_OK, "initiator close");
    CHECK(pigeon_pairing_close(f.res) == PIGEON_OK, "responder close");
    CHECK(pigeon_pairing_await_close(f.ini) == PIGEON_OK, "initiator sees close");
    CHECK(pigeon_pairing_await_close(f.res) == PIGEON_OK, "responder sees close");

    CHECK(pigeon_pairing_get_record(f.ini, &ir) == PIGEON_OK, "initiator record");
    CHECK(pigeon_pairing_get_record(f.res, &rr) == PIGEON_OK, "responder record");
    CHECK(check_record(&ir, PIGEON_PAIRING_ROLE_INITIATOR, &f.ini_kp, &f.res_kp) == 0, "initiator record fields");
    CHECK(check_record(&rr, PIGEON_PAIRING_ROLE_RESPONDER, &f.res_kp, &f.ini_kp) == 0, "responder record fields");
    CHECK(sodium_memcmp(ir.pairing_secret, rr.pairing_secret, sizeof(ir.pairing_secret)) == 0,
          "same pairing secret");
    CHECK(!sodium_is_zero(ir.pairing_secret, sizeof(ir.pairing_secret)), "secret is set");
    PASS();
out:
    pigeon_pairing_record_wipe(&ir);
    pigeon_pairing_record_wipe(&rr);
    fixture_free(&f);
}

// Runs a full ceremony with the given verdicts; *ini_rv / *res_rv get
// each side's pigeon_pairing_read_verdict result (or the send result
// for a side that rejected).
static int run_verdicts(fixture *f, bool ini_accept, bool res_accept, int *ini_rv, int *res_rv)
{
    if (fixture_new_ceremonies(f) != PIGEON_OK || fixture_handshake(f) != PIGEON_OK) return -1;
    if (pigeon_pairing_send_verdict(f->ini, ini_accept) != PIGEON_OK) return -1;
    if (pigeon_pairing_send_verdict(f->res, res_accept) != PIGEON_OK) return -1;
    *ini_rv = pigeon_pairing_read_verdict(f->ini);
    *res_rv = pigeon_pairing_read_verdict(f->res);
    return 0;
}

static void test_reject_verdicts(void)
{
    TEST("pairing: a reject verdict on either side stores nothing");
    fixture f;
    memset(&f, 0, sizeof(f));
    pigeon_pairing_record r;
    for (int side = 0; side < 2; side++) {
        fixture_free(&f);
        CHECK(fixture_init(&f, now_seconds() + TEST_TOKEN_TTL_SECONDS) == 0, "fixture");
        int irv = 0, rrv = 0;
        bool ini_accept = side != 0;
        bool res_accept = side == 0;
        CHECK(run_verdicts(&f, ini_accept, res_accept, &irv, &rrv) == 0, "ceremony");
        CHECK(irv == PIGEON_ERR_REJECTED, "initiator reports rejected");
        CHECK(rrv == PIGEON_ERR_REJECTED, "responder reports rejected");
        CHECK(pigeon_pairing_get_record(f.ini, &r) == PIGEON_ERR_STATE, "no initiator record");
        CHECK(pigeon_pairing_get_record(f.res, &r) == PIGEON_ERR_STATE, "no responder record");
    }
    PASS();
out:
    fixture_free(&f);
}

static void test_single_use(void)
{
    TEST("pairing: the psk is single use");
    fixture f;
    int irv = 0, rrv = 0;
    pigeon_pairing *late = NULL;
    CHECK(fixture_init(&f, now_seconds() + TEST_TOKEN_TTL_SECONDS) == 0, "fixture");

    // Two handshakes race on the same token: both read message 1, the
    // first confirm consumes the psk, the second confirm is refused.
    pigeon_loopback_endpoint *ini2 = pigeon_loopback_new();
    pigeon_loopback_endpoint *res2 = pigeon_loopback_new();
    CHECK(ini2 && res2, "endpoints");
    pigeon_loopback_pair(ini2, res2);
    pigeon_transport it2, rt2;
    pigeon_loopback_fill_transport(&it2, ini2);
    pigeon_loopback_fill_transport(&rt2, res2);
    pigeon_stream_handle *ip2 = NULL, *rp2 = NULL;
    CHECK(it2.open_stream(it2.userdata, &ip2) == 0 && rt2.accept_stream(rt2.userdata, &rp2) == 0, "streams");
    pigeon_pairing *ini_late = NULL;
    pigeon_pairing_args ia = {.token = f.ini_token, .identity = &f.ini_id, .transport = &it2, .primary = ip2,
                              .challenge = k_challenge};
    pigeon_pairing_args ra = {.token = f.res_token, .identity = &f.res_id, .transport = &rt2, .primary = rp2};
    CHECK(pigeon_pairing_initiator_new(&ia, &ini_late) == PIGEON_OK, "late initiator");
    CHECK(pigeon_pairing_responder_new(&ra, &late) == PIGEON_OK, "late responder");
    CHECK(pigeon_pairing_write_message1(ini_late) == PIGEON_OK, "late message 1");
    CHECK(pigeon_pairing_read_message1(late) == PIGEON_OK, "late read message 1");
    CHECK(pigeon_pairing_read_message2(ini_late) == PIGEON_OK, "late read message 2");

    CHECK(run_verdicts(&f, true, true, &irv, &rrv) == 0, "first ceremony");
    CHECK(irv == PIGEON_OK && rrv == PIGEON_OK, "first ceremony pairs");
    CHECK(pigeon_pairing_read_confirm(late) == PIGEON_ERR_TOKEN_USED, "second confirm refused");
    CHECK(pigeon_pairing_aborted(late), "second ceremony aborted");
    char code[PIGEON_PAIRING_CODE_LEN + 1];
    CHECK(pigeon_pairing_code(late, code) != PIGEON_OK, "no code on the refused side");

    // A third attempt is refused before any I/O.
    CHECK(fixture_connect(&f) == 0, "reconnect");
    pigeon_pairing *third = NULL;
    pigeon_pairing_args ta = {.token = f.res_token, .identity = &f.res_id,
                              .transport = &f.res_t, .primary = f.res_primary};
    CHECK(pigeon_pairing_responder_new(&ta, &third) == PIGEON_ERR_TOKEN_USED, "used token refused");
    CHECK(third == NULL, "no ceremony");
    char text[PIGEON_PAIRING_TOKEN_TEXT_CAP];
    CHECK(pigeon_pairing_token_encode_text(f.res_token, text, sizeof(text)) == PIGEON_ERR_TOKEN_USED,
          "a used token cannot be shown again");
    pigeon_pairing_free(ini_late);
    pigeon_loopback_free(ini2);
    pigeon_loopback_free(res2);
    PASS();
out:
    pigeon_pairing_free(late);
    fixture_free(&f);
}

static void test_expiry(void)
{
    TEST("pairing: an expired token fails on both sides");
    fixture f;
    pigeon_pairing *p = NULL;
    pigeon_pairing_token *fresh = NULL;
    CHECK(fixture_init(&f, 1) == 0, "fixture (expired in 1970)");
    pigeon_pairing_args ia = {.token = f.ini_token, .identity = &f.ini_id,
                              .transport = &f.ini_t, .primary = f.ini_primary,
                              .challenge = k_challenge};
    pigeon_pairing_args ra = {.token = f.res_token, .identity = &f.res_id,
                              .transport = &f.res_t, .primary = f.res_primary};
    CHECK(pigeon_pairing_initiator_new(&ia, &p) == PIGEON_ERR_TOKEN_EXPIRED, "initiator refuses");
    CHECK(pigeon_pairing_responder_new(&ra, &p) == PIGEON_ERR_TOKEN_EXPIRED, "responder refuses");
    CHECK(p == NULL, "no ceremony");
    CHECK(f.ini_tamper.sent == 0, "the initiator sent nothing");
    fixture_free(&f);

    // The responder's clock is authoritative: an initiator whose copy
    // of the token claims a later expiry still fails once the
    // responder's token has expired mid-handshake.
    CHECK(fixture_init(&f, now_seconds() + TEST_SHORT_TTL_SECONDS) == 0, "fixture (short-lived)");
    uint8_t bin[PIGEON_PAIRING_TOKEN_MAX_LEN];
    size_t len = 0;
    CHECK(pigeon_pairing_token_encode(f.res_token, bin, sizeof(bin), &len) == PIGEON_OK, "encode");
    uint64_t later = now_seconds() + TEST_TOKEN_TTL_SECONDS;
    for (int i = 0; i < 8; i++) bin[65 + i] = (uint8_t)(later >> (8 * i));
    CHECK(pigeon_pairing_token_decode(bin, len, &fresh) == PIGEON_OK, "decode rewritten expiry");
    pigeon_pairing_token_free(f.ini_token);
    f.ini_token = fresh;
    fresh = NULL;
    CHECK(fixture_new_ceremonies(&f) == PIGEON_OK, "new");
    CHECK(pigeon_pairing_write_message1(f.ini) == PIGEON_OK, "message 1");
    sleep(TEST_SHORT_TTL_WAIT_SECONDS);
    CHECK(pigeon_pairing_read_message1(f.res) == PIGEON_ERR_TOKEN_EXPIRED, "responder enforces its expiry");
    CHECK(pigeon_pairing_read_message2(f.ini) != PIGEON_OK, "initiator gets no message 2");
    PASS();
out:
    pigeon_pairing_free(p);
    pigeon_pairing_token_free(fresh);
    fixture_free(&f);
}

static void test_message_lengths(void)
{
    TEST("pairing: exact message lengths, checked before any DH");
    fixture f;
    CHECK(fixture_init(&f, now_seconds() + TEST_TOKEN_TTL_SECONDS) == 0, "fixture");
    CHECK(fixture_new_ceremonies(&f) == PIGEON_OK, "new");
    // A session-shaped message 1 (129 bytes) on a pairing listener.
    uint8_t m[129];
    randombytes_buf(m, sizeof(m));
    CHECK(f.ini_lb.send_on_stream(f.ini_lb.userdata, f.ini_primary, m, sizeof(m)) == 0, "send");
    CHECK(pigeon_pairing_read_message1(f.res) == PIGEON_ERR_HANDSHAKE, "129 bytes refused");
    CHECK(pigeon_pairing_aborted(f.res), "responder aborted");

    CHECK(fixture_connect(&f) == 0, "reconnect");
    CHECK(fixture_new_ceremonies(&f) == PIGEON_OK, "new");
    CHECK(pigeon_pairing_write_message1(f.ini) == PIGEON_OK, "message 1");
    // A session-shaped message 2 (48 bytes).
    CHECK(f.res_lb.send_on_stream(f.res_lb.userdata, f.res_primary, m, 48) == 0, "send");
    CHECK(pigeon_pairing_read_message2(f.ini) == PIGEON_ERR_HANDSHAKE, "48 bytes refused");
    PASS();
out:
    fixture_free(&f);
}

static void test_tampered_handshake(void)
{
    TEST("pairing: a relay flipping a byte of message 1 or 2 fails both");
    fixture f;
    memset(&f, 0, sizeof(f));
    // Frame 0 from the initiator is message 1; frame 0 from the
    // responder is message 2. Flip a byte in the cleartext ephemeral
    // key and one inside the ciphertext.
    const size_t offsets[] = {0, 40, 95};
    for (int which = 0; which < 2; which++) {
        for (size_t k = 0; k < sizeof(offsets) / sizeof(offsets[0]); k++) {
            size_t off = which == 0 ? offsets[k] : (offsets[k] < 80 ? offsets[k] : 79);
            fixture_free(&f);
            CHECK(fixture_init(&f, now_seconds() + TEST_TOKEN_TTL_SECONDS) == 0, "fixture");
            tamper_transport *t = which == 0 ? &f.ini_tamper : &f.res_tamper;
            t->target = 0;
            t->flip_offset = off;
            CHECK(fixture_new_ceremonies(&f) == PIGEON_OK, "new");
            CHECK(pigeon_pairing_write_message1(f.ini) == PIGEON_OK, "message 1");
            int rrv = pigeon_pairing_read_message1(f.res);
            int irv = pigeon_pairing_read_message2(f.ini);
            if (rrv == PIGEON_OK) rrv = pigeon_pairing_read_confirm(f.res);
            CHECK(irv != PIGEON_OK, "initiator fails");
            CHECK(rrv != PIGEON_OK, "responder fails");
            char code[PIGEON_PAIRING_CODE_LEN + 1];
            CHECK(pigeon_pairing_code(f.ini, code) != PIGEON_OK, "no initiator code");
            CHECK(pigeon_pairing_code(f.res, code) != PIGEON_OK, "no responder code");
            CHECK(!pigeon_pairing_token_used(f.res_token), "psk not consumed");
        }
    }
    // A flipped confirm record: the responder refuses it.
    fixture_free(&f);
    CHECK(fixture_init(&f, now_seconds() + TEST_TOKEN_TTL_SECONDS) == 0, "fixture");
    f.ini_tamper.target = 1;
    f.ini_tamper.flip_offset = 5;
    CHECK(fixture_new_ceremonies(&f) == PIGEON_OK, "new");
    CHECK(fixture_handshake(&f) == PIGEON_ERR_HANDSHAKE, "confirm refused");
    CHECK(!pigeon_pairing_token_used(f.res_token), "psk not consumed");
    // The abort closed the connection with 0x1 (section 14).
    uint64_t code = 0;
    CHECK(pigeon_loopback_aborted(f.res_ep, &code) && code == PIGEON_ABORT_ERROR_CODE,
          "abort closes the connection with 0x1");
    PASS();
out:
    fixture_free(&f);
}

static void test_attacker_without_responder_key(void)
{
    TEST("pairing: token but no responder key cannot complete initiator");
    fixture f;
    pigeon_noise_handshake *mitm = NULL;
    CHECK(fixture_init(&f, now_seconds() + TEST_TOKEN_TTL_SECONDS) == 0, "fixture");
    CHECK(fixture_new_ceremonies(&f) == PIGEON_OK, "new");
    CHECK(pigeon_pairing_write_message1(f.ini) == PIGEON_OK, "message 1");

    // The attacker holds the token (so the psk) but its own static key.
    pigeon_keypair evil;
    CHECK(pigeon_generate_keypair(&evil) == 0, "keypair");
    uint8_t prologue[9 + 4 + sizeof(k_relay_id) - 1];
    memcpy(prologue, "pigeon/v2pair", 13);
    memcpy(prologue + 13, k_relay_id, sizeof(k_relay_id) - 1);
    CHECK(pigeon_noise_responder_new(&mitm, evil.private_key, prologue, sizeof(prologue)) == PIGEON_NOISE_OK,
          "attacker responder");
    uint8_t m1[160];
    size_t n = 0;
    CHECK(f.res_lb.recv_on_stream(f.res_lb.userdata, f.res_primary, m1, sizeof(m1), &n) == 0 && n == 128,
          "attacker reads message 1");
    uint8_t p1[PIGEON_ADMIT_CHALLENGE_LEN];
    size_t plen = 0;
    CHECK(pigeon_noise_read_message1(mitm, m1, n, p1, sizeof(p1), &plen) == PIGEON_NOISE_ERR_DECRYPT,
          "message 1 does not decrypt without the responder key");

    // Its best effort is a well-formed but forged message 2.
    uint8_t forged[80];
    randombytes_buf(forged, sizeof(forged));
    CHECK(f.res_lb.send_on_stream(f.res_lb.userdata, f.res_primary, forged, sizeof(forged)) == 0, "send");
    CHECK(pigeon_pairing_read_message2(f.ini) == PIGEON_ERR_HANDSHAKE, "initiator refuses message 2");
    char code[PIGEON_PAIRING_CODE_LEN + 1];
    CHECK(pigeon_pairing_code(f.ini, code) != PIGEON_OK, "no code");
    PASS();
out:
    pigeon_noise_handshake_free(mitm);
    fixture_free(&f);
}

static void test_attacker_without_token(void)
{
    TEST("pairing: no token cannot complete responder; psk survives");
    fixture f;
    pigeon_pairing_token *forged = NULL;
    pigeon_pairing *evil = NULL;
    CHECK(fixture_init(&f, now_seconds() + TEST_TOKEN_TTL_SECONDS) == 0, "fixture");
    CHECK(fixture_new_ceremonies(&f) == PIGEON_OK, "new");
    pigeon_pairing_free(f.ini);
    f.ini = NULL;

    // The attacker knows the responder's static key and P (both public)
    // but not the psk: it mints a token with a psk of its own.
    pigeon_pairing_token_args ta = {
        .responder_static_public = f.res_kp.public_key,
        .relay_instance_id = k_relay_id,
        .relay_url = k_relay_url,
        .expiry = now_seconds() + TEST_TOKEN_TTL_SECONDS,
    };
    CHECK(pigeon_pairing_token_new(&ta, &forged) == PIGEON_OK, "forged token");
    pigeon_keypair evil_kp;
    pigeon_noise_static_key evil_id;
    CHECK(pigeon_generate_keypair(&evil_kp) == 0, "keypair");
    pigeon_noise_static_key_from_keypair(&evil_id, &evil_kp);
    // The attacker's own code would not close the connection when its
    // handshake fails, so its transport has no abort hook.
    pigeon_transport evil_t = f.ini_t;
    evil_t.abort = NULL;
    pigeon_pairing_args ea = {.token = forged, .identity = &evil_id,
                              .transport = &evil_t, .primary = f.ini_primary,
                              .challenge = k_challenge};
    CHECK(pigeon_pairing_initiator_new(&ea, &evil) == PIGEON_OK, "attacker initiator");
    CHECK(pigeon_pairing_write_message1(evil) == PIGEON_OK, "message 1");
    CHECK(pigeon_pairing_read_message1(f.res) == PIGEON_OK, "responder answers (psk unused in message 1)");
    CHECK(pigeon_pairing_read_message2(evil) == PIGEON_ERR_HANDSHAKE, "message 2 fails without the psk");
    // Its best effort is a forged confirm record.
    uint8_t confirm[17];
    randombytes_buf(confirm, sizeof(confirm));
    confirm[0] = 0x01;
    CHECK(f.ini_lb.send_on_stream(f.ini_lb.userdata, f.ini_primary, confirm, sizeof(confirm)) == 0, "send");
    CHECK(pigeon_pairing_read_confirm(f.res) == PIGEON_ERR_HANDSHAKE, "responder refuses confirm");
    char code[PIGEON_PAIRING_CODE_LEN + 1];
    CHECK(pigeon_pairing_code(f.res, code) != PIGEON_OK, "no responder code");
    CHECK(!pigeon_pairing_token_used(f.res_token), "a failed attempt does not consume the psk");

    // The genuine initiator still pairs with the same token.
    CHECK(fixture_connect(&f) == 0, "reconnect");
    int irv = 0, rrv = 0;
    CHECK(run_verdicts(&f, true, true, &irv, &rrv) == 0, "genuine ceremony");
    CHECK(irv == PIGEON_OK && rrv == PIGEON_OK, "genuine ceremony pairs");
    PASS();
out:
    pigeon_pairing_free(evil);
    pigeon_pairing_token_free(forged);
    fixture_free(&f);
}

static int zero_dh(void *userdata, const uint8_t peer_public[PIGEON_NOISE_KEY_LEN],
                   uint8_t out[PIGEON_NOISE_KEY_LEN])
{
    (void)userdata;
    (void)peer_public;
    memset(out, 0, PIGEON_NOISE_KEY_LEN);
    return 0;
}

static void test_static_key_callback(void)
{
    TEST("pairing: an all-zero identity-store DH result is refused");
    fixture f;
    CHECK(fixture_init(&f, now_seconds() + TEST_TOKEN_TTL_SECONDS) == 0, "fixture");
    pigeon_noise_static_key broken = f.ini_id;
    broken.dh = zero_dh;
    pigeon_pairing_args ia = {.token = f.ini_token, .identity = &broken,
                              .transport = &f.ini_t, .primary = f.ini_primary,
                              .challenge = k_challenge};
    CHECK(pigeon_pairing_initiator_new(&ia, &f.ini) == PIGEON_OK, "new");
    CHECK(pigeon_pairing_write_message1(f.ini) == PIGEON_ERR_HANDSHAKE, "ss with a zero DH fails");
    PASS();
out:
    fixture_free(&f);
}

static void test_record_codec(void)
{
    TEST("record: PGR v2 round trip and tamper rejection");
    fixture f;
    pigeon_pairing_record r, back, bad;
    memset(&r, 0, sizeof(r));
    memset(&back, 0, sizeof(back));
    memset(&bad, 0, sizeof(bad));
    CHECK(fixture_init(&f, now_seconds() + TEST_TOKEN_TTL_SECONDS) == 0, "fixture");
    int irv = 0, rrv = 0;
    CHECK(run_verdicts(&f, true, true, &irv, &rrv) == 0 && irv == PIGEON_OK, "pair");
    CHECK(pigeon_pairing_get_record(f.ini, &r) == PIGEON_OK, "record");

    uint8_t enc[PIGEON_PAIRING_RECORD_MAX_LEN + 1];
    size_t len = 0;
    CHECK(pigeon_pairing_record_encode(&r, enc, sizeof(enc), &len) == PIGEON_OK, "encode");
    CHECK(len == 124 + strlen(k_relay_url), "length is 124 + U");
    CHECK(memcmp(enc, "PGR\x02", 4) == 0, "magic and version");
    CHECK(pigeon_pairing_record_decode(enc, len, f.ini_kp.public_key, &back) == PIGEON_OK, "decode");
    CHECK(memcmp(&r, &back, sizeof(r)) == 0, "round trip");

    uint8_t t[sizeof(enc)];
    memcpy(t, enc, len);
    t[69] ^= 0x01; // peer instance ID no longer matches the peer key
    CHECK(pigeon_pairing_record_decode(t, len, f.ini_kp.public_key, &back) == PIGEON_ERR_MALFORMED,
          "wrong peer instance ID");
    memcpy(t, enc, len);
    t[37] ^= 0x01; // peer key changed, stored ID not
    CHECK(pigeon_pairing_record_decode(t, len, f.ini_kp.public_key, &back) == PIGEON_ERR_MALFORMED,
          "peer key does not match the stored ID");
    CHECK(pigeon_pairing_record_decode(enc, len, f.res_kp.public_key, &back) == PIGEON_ERR_MALFORMED,
          "another identity's record");
    memcpy(t, enc, len);
    t[3] = 0x01;
    CHECK(pigeon_pairing_record_decode(t, len, f.ini_kp.public_key, &back) == PIGEON_ERR_MALFORMED, "v1 record");
    memcpy(t, enc, len);
    t[4] = 0x03;
    CHECK(pigeon_pairing_record_decode(t, len, f.ini_kp.public_key, &back) == PIGEON_ERR_MALFORMED, "bad role");
    memcpy(t, enc, len);
    t[len] = 0x00;
    CHECK(pigeon_pairing_record_decode(t, len + 1, f.ini_kp.public_key, &back) == PIGEON_ERR_MALFORMED,
          "trailing byte");

    bad = r;
    bad.peer_instance_id[0] ^= 0x01;
    CHECK(pigeon_pairing_record_encode(&bad, enc, sizeof(enc), &len) == PIGEON_ERR_MALFORMED,
          "encoder refuses a wrong instance ID");
    PASS();
out:
    pigeon_pairing_record_wipe(&r);
    pigeon_pairing_record_wipe(&back);
    pigeon_pairing_record_wipe(&bad);
    fixture_free(&f);
}

// --- Handshake deadline (section 14, 🎯T73.12) ---

static uint64_t ctl_ms_since(uint64_t t0) { return (ctl_now_ns() - t0) / 1000000ull; }

// The responder reads message 1; the initiator then goes silent. The
// deadline, armed from that first byte, ends the ceremony with a timeout
// and an abort, and the psk is not consumed.
static void test_deadline_responder(void)
{
    TEST("pairing deadline: responder, message 1 then silence");
    fixture f;
    ctl_pair *p = ctl_pair_new();
    CHECK(fixture_init(&f, now_seconds() + TEST_TOKEN_TTL_SECONDS) == 0, "fixture");
    pigeon_stream_handle *ip = NULL, *rp = NULL;
    p->end[0].vt.open_stream(&p->end[0], &ip);
    p->end[1].vt.accept_stream(&p->end[1], &rp);
    pigeon_pairing_args ia = {.token = f.ini_token, .identity = &f.ini_id,
                              .transport = &p->end[0].vt, .primary = ip,
                              .challenge = k_challenge};
    pigeon_pairing_args ra = {.token = f.res_token, .identity = &f.res_id,
                              .transport = &p->end[1].vt, .primary = rp};
    CHECK(pigeon_pairing_initiator_new(&ia, &f.ini) == PIGEON_OK &&
          pigeon_pairing_responder_new(&ra, &f.res) == PIGEON_OK, "new");
    CHECK(pigeon_pairing_write_message1(f.ini) == PIGEON_OK, "message 1");
    uint64_t t0 = ctl_now_ns();
    CHECK(pigeon_pairing_handshake(f.res) == PIGEON_ERR_TIMEOUT, "timeout");
    CHECK(ctl_ms_since(t0) < 5000, "bounded");
    CHECK(p->end[1].armed_ms == PIGEON_PAIRING_DEADLINE_MS &&
          p->end[1].armed_flags == PIGEON_TRANSPORT_DEADLINE_FROM_FIRST_BYTE, "armed from the first byte");
    CHECK(p->aborted && p->abort_code == PIGEON_ABORT_ERROR_CODE, "aborted with 0x1");
    CHECK(pigeon_pairing_aborted(f.res) && !pigeon_pairing_token_used(f.res_token), "nothing consumed");
    PASS();
out:
    fixture_free(&f);
    ctl_pair_free(p);
}

// The responder never answers message 1: the initiator's deadline
// (armed when it sent message 1) ends its ceremony.
static void test_deadline_initiator(void)
{
    TEST("pairing deadline: initiator, responder never answers");
    fixture f;
    ctl_pair *p = ctl_pair_new();
    CHECK(fixture_init(&f, now_seconds() + TEST_TOKEN_TTL_SECONDS) == 0, "fixture");
    pigeon_stream_handle *ip = NULL;
    p->end[0].vt.open_stream(&p->end[0], &ip);
    pigeon_pairing_args ia = {.token = f.ini_token, .identity = &f.ini_id,
                              .transport = &p->end[0].vt, .primary = ip,
                              .challenge = k_challenge};
    CHECK(pigeon_pairing_initiator_new(&ia, &f.ini) == PIGEON_OK, "new");
    CHECK(pigeon_pairing_handshake(f.ini) == PIGEON_ERR_TIMEOUT, "timeout");
    CHECK(p->end[0].armed_ms == PIGEON_PAIRING_DEADLINE_MS && p->end[0].armed_flags == 0, "armed at message 1");
    CHECK(p->aborted && p->abort_code == PIGEON_ABORT_ERROR_CODE, "aborted with 0x1");
    PASS();
out:
    fixture_free(&f);
    ctl_pair_free(p);
}

// 🎯T97.11 L4, section 8.3: a responder parked before the first byte is
// woken at token expiry and fails with the token-expired error. The
// handshake deadline does not run before the first byte, so only the
// expiry can end this wait; a hang is the failure, and the alarm turns
// it into one.
static void test_expiry_wakes_parked_listen(void)
{
    TEST("pairing expiry: a listen parked before the first byte wakes at expiry");
    fixture f;
    ctl_pair *p = ctl_pair_new();
    uint64_t expiry = now_seconds() + TEST_SHORT_TTL_SECONDS;
    CHECK(fixture_init(&f, expiry) == 0, "fixture");
    pigeon_stream_handle *rp = NULL;
    p->end[0].vt.open_stream(&p->end[0], &rp);
    pigeon_stream_handle *res_primary = NULL;
    p->end[1].vt.accept_stream(&p->end[1], &res_primary);
    pigeon_pairing_args ra = {.token = f.res_token, .identity = &f.res_id,
                              .transport = &p->end[1].vt, .primary = res_primary};
    CHECK(pigeon_pairing_responder_new(&ra, &f.res) == PIGEON_OK, "new");
    alarm(TEST_PARKED_ALARM_SECONDS);
    uint64_t t0 = ctl_now_ns();
    int rv = pigeon_pairing_read_message1(f.res); // no peer ever sends
    alarm(0);
    CHECK(rv == PIGEON_ERR_TOKEN_EXPIRED, "token expired");
    CHECK(now_seconds() >= expiry, "not before the expiry");
    CHECK(ctl_ms_since(t0) < TEST_PARKED_BOUND_MS, "within a second or so of the expiry");
    CHECK(p->end[1].cap_arms == 1 && p->end[1].cap_ms <= TEST_SHORT_TTL_SECONDS * 1000u,
          "the read was capped at the time left to expiry");
    CHECK(p->end[1].armed_flags == PIGEON_TRANSPORT_DEADLINE_FROM_FIRST_BYTE,
          "the handshake deadline stays armed from the first byte");
    CHECK(p->aborted && p->abort_code == PIGEON_ABORT_ERROR_CODE, "aborted with 0x1");
    CHECK(p->end[1].cap_ns == 0 && p->end[1].cap_clears >= 1, "the cap is cleared on abort");
    CHECK(pigeon_pairing_aborted(f.res) && !pigeon_pairing_token_used(f.res_token), "psk not consumed");
    PASS();
out:
    alarm(0);
    fixture_free(&f);
    ctl_pair_free(p);
}

// A wake with the token still valid is a timeout, not an expiry: the
// handshake deadline firing first keeps its own error.
static void test_cap_does_not_relabel_timeouts(void)
{
    TEST("pairing expiry: a timeout before the expiry stays a timeout");
    fixture f;
    ctl_pair *p = ctl_pair_new();
    CHECK(fixture_init(&f, now_seconds() + TEST_TOKEN_TTL_SECONDS) == 0, "fixture");
    pigeon_stream_handle *ip = NULL, *rp = NULL;
    p->end[0].vt.open_stream(&p->end[0], &ip);
    p->end[1].vt.accept_stream(&p->end[1], &rp);
    pigeon_pairing_args ia = {.token = f.ini_token, .identity = &f.ini_id,
                              .transport = &p->end[0].vt, .primary = ip,
                              .challenge = k_challenge};
    pigeon_pairing_args ra = {.token = f.res_token, .identity = &f.res_id,
                              .transport = &p->end[1].vt, .primary = rp};
    CHECK(pigeon_pairing_initiator_new(&ia, &f.ini) == PIGEON_OK &&
          pigeon_pairing_responder_new(&ra, &f.res) == PIGEON_OK, "new");
    CHECK(pigeon_pairing_write_message1(f.ini) == PIGEON_OK, "message 1");
    CHECK(pigeon_pairing_handshake(f.res) == PIGEON_ERR_TIMEOUT, "the deadline, not the expiry");
    CHECK(p->end[1].cap_arms >= 1 && p->end[1].cap_ms > TEST_SHORT_TTL_SECONDS * 1000u,
          "capped at the far expiry");
    PASS();
out:
    fixture_free(&f);
    ctl_pair_free(p);
}

// --- Connect admission (🎯T97.7, section 5.5) ---

// The responder's check admits only a 128-byte message 1 that decrypts
// under the token's prologue and key and carries this connect's R, and
// only while the ceremony is open.
static void test_admit_check(void)
{
    TEST("pairing: admission check admits only message 1 under its own R, ceremony open");
    fixture f;
    memset(&f, 0, sizeof(f));
    CHECK(fixture_init(&f, now_seconds() + TEST_TOKEN_TTL_SECONDS) == 0, "fixture");
    CHECK(fixture_new_ceremonies(&f) == PIGEON_OK, "new");
    CHECK(pigeon_pairing_write_message1(f.ini) == PIGEON_OK, "message 1");
    uint8_t m[256];
    size_t n = 0;
    CHECK(f.res_lb.recv_on_stream(f.res_lb.userdata, f.res_primary, m, sizeof(m), &n) == 0,
          "read message 1");
    CHECK(n == 128, "message 1 is 128 bytes");
    pigeon_pairing_admit_args a = {.token = f.res_token, .identity = &f.res_id};
    CHECK(pigeon_pairing_admit_check(&a, k_challenge, m, n) == PIGEON_OK, "genuine admitted");

    uint8_t other[PIGEON_ADMIT_CHALLENGE_LEN];
    memcpy(other, k_challenge, sizeof(other));
    other[31] ^= 0x01;
    CHECK(pigeon_pairing_admit_check(&a, other, m, n) == PIGEON_ERR_HANDSHAKE,
          "message 1 under another R refused");
    for (size_t i = 0; i < n; i++) {
        m[i] ^= 0x80;
        int rv = pigeon_pairing_admit_check(&a, k_challenge, m, n);
        m[i] ^= 0x80;
        CHECK(rv != PIGEON_OK, "tampered message 1 refused");
    }
    uint8_t g[128];
    randombytes_buf(g, sizeof(g));
    CHECK(pigeon_pairing_admit_check(&a, k_challenge, g, sizeof(g)) == PIGEON_ERR_HANDSHAKE,
          "garbage refused");
    CHECK(pigeon_pairing_admit_check(&a, k_challenge, m, 129) == PIGEON_ERR_HANDSHAKE,
          "session-shaped length refused");
    CHECK(pigeon_pairing_admit_check(&a, k_challenge, m, 96) == PIGEON_ERR_HANDSHAKE,
          "v1-shaped length refused");
    // Another responder key cannot decrypt it, and is refused anyway.
    pigeon_pairing_admit_args wrong = {.token = f.res_token, .identity = &f.ini_id};
    CHECK(pigeon_pairing_admit_check(&wrong, k_challenge, m, n) != PIGEON_OK, "wrong key refused");

    fixture_free(&f);

    // The ceremony closes once the psk is consumed.
    CHECK(fixture_init(&f, now_seconds() + TEST_TOKEN_TTL_SECONDS) == 0, "fixture");
    CHECK(fixture_new_ceremonies(&f) == PIGEON_OK, "new");
    CHECK(fixture_handshake(&f) == PIGEON_OK, "handshake");
    CHECK(pigeon_pairing_token_used(f.res_token), "psk consumed");
    pigeon_pairing_admit_args used = {.token = f.res_token, .identity = &f.res_id};
    CHECK(pigeon_pairing_admit_check(&used, k_challenge, g, sizeof(g)) == PIGEON_ERR_TOKEN_USED,
          "used token refused");
    fixture_free(&f);

    CHECK(fixture_init(&f, 1) == 0, "fixture (expired in 1970)");
    pigeon_pairing_admit_args expired = {.token = f.res_token, .identity = &f.res_id};
    CHECK(pigeon_pairing_admit_check(&expired, k_challenge, g, sizeof(g)) == PIGEON_ERR_TOKEN_EXPIRED,
          "expired token refused");
    PASS();
out:
    fixture_free(&f);
}

int main(void)
{
    if (sodium_init() < 0) {
        fprintf(stderr, "sodium_init failed\n");
        return 1;
    }
    printf("pigeon v2 pairing tests\n\n");

    test_token_roundtrip();
    test_token_decode_rejects();
    test_happy_path();
    test_reject_verdicts();
    test_single_use();
    test_expiry();
    test_message_lengths();
    test_tampered_handshake();
    test_attacker_without_responder_key();
    test_attacker_without_token();
    test_static_key_callback();
    test_record_codec();
    test_deadline_responder();
    test_deadline_initiator();
    test_expiry_wakes_parked_listen();
    test_cap_does_not_relabel_timeouts();
    test_admit_check();

    printf("\n%d/%d tests passed\n", tests_passed, tests_run);
    return tests_passed == tests_run ? 0 : 1;
}
