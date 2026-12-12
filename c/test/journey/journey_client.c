// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// journey_client is the C SDK's journey client (cmd/pigeon-journey,
// 🎯T73.13). Usage: journey_client <dir>. <dir>/token holds the pairing
// token; the client writes <dir>/code, waits for <dir>/ready, and writes
// <dir>/result (the contract in cmd/pigeon-journey/main.go). It uses the
// public C API only: the pairing ceremony on an ngtcp2 transport, then
// pigeon_connect for the reconnect.
//
// Built by `make journey` from dist/pigeon.c, c/src/ngtcp2_transport.c
// and c/src/listener_ngtcp2.c against the vendored libraries.

#include "pigeon/ngtcp2_transport.h"
#include "pigeon/pigeon.h"
#include "pigeon/pairing.h"
#include "pigeon/connect.h"

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SDK "c"
#define MSG_CAP 4096
#define READY_WAIT_MS (180 * 1000)
#define POLL_MS 100
#define DATAGRAM_TRIES 20
#define DATAGRAM_WAIT_MS 500

static const char *dir;
// <dir>/relay-ca.pem: the run's CA. Both dials verify the relay's
// certificate against it (🎯T72.2).
static char relay_ca[1024];

static int fail(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("ERROR ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    return 1;
}

static void path_of(char *out, size_t cap, const char *name)
{
    snprintf(out, cap, "%s/%s", dir, name);
}

// Reads a whole small file. Returns its length, or -1.
static long read_file(const char *name, uint8_t *buf, size_t cap)
{
    char p[1024];
    path_of(p, sizeof(p), name);
    FILE *f = fopen(p, "rb");
    if (!f) return -1;
    size_t n = fread(buf, 1, cap, f);
    int bad = ferror(f) || !feof(f); // an error, or more than cap bytes
    fclose(f);
    return bad ? -1 : (long)n;
}

// Writes a file with mode 0600 through a temporary name and a rename.
static int write_secret(const char *name, const void *data, size_t len)
{
    char p[1024], tmp[1100];
    path_of(p, sizeof(p), name);
    snprintf(tmp, sizeof(tmp), "%s.tmp", p);
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;
    int ok = chmod(tmp, 0600) == 0 && fwrite(data, 1, len, f) == len;
    ok = (fclose(f) == 0) && ok;
    if (!ok || rename(tmp, p) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

// The client ends when the harness that started it is gone or its run
// directory has been removed (🎯T100). The harness kills its clients when
// it ends, and its watchdog does when the harness itself is killed; this
// is what is left when neither ran. internal/proctree sets
// PIGEON_HARNESS_PID.
#define HARNESS_POLL_MS 1000
#define HARNESS_GONE_EXIT 3

static void *harness_watch(void *arg)
{
    (void)arg;
    const char *text = getenv("PIGEON_HARNESS_PID");
    long pid = text ? strtol(text, NULL, 10) : 0;
    struct stat st;
    for (;;) {
        if (pid > 1 && kill((pid_t)pid, 0) != 0 && errno == ESRCH) {
            fprintf(stderr, "ERROR the harness (pid %ld) is gone\n", pid);
            _exit(HARNESS_GONE_EXIT);
        }
        if (stat(dir, &st) != 0) {
            fprintf(stderr, "ERROR the run directory %s is gone\n", dir);
            _exit(HARNESS_GONE_EXIT);
        }
        usleep(HARNESS_POLL_MS * 1000);
    }
    return NULL;
}

static int wait_file(const char *name, int ms)
{
    char p[1024];
    path_of(p, sizeof(p), name);
    struct stat st;
    for (int waited = 0; stat(p, &st) != 0; waited += POLL_MS) {
        if (waited >= ms) return -1;
        usleep(POLL_MS * 1000);
    }
    return 0;
}

// Splits "https://host:port" into host and port.
static int split_url(const char *url, char *host, size_t host_cap, char *port, size_t port_cap)
{
    const char *prefix = "https://";
    if (strncmp(url, prefix, strlen(prefix)) != 0) return -1;
    const char *hp = url + strlen(prefix);
    const char *colon = strrchr(hp, ':');
    if (!colon || colon == hp) return -1;
    size_t hl = (size_t)(colon - hp);
    const char *pt = colon + 1;
    size_t pl = strcspn(pt, "/");
    if (hl >= host_cap || pl == 0 || pl >= port_cap) return -1;
    memcpy(host, hp, hl);
    host[hl] = '\0';
    memcpy(port, pt, pl);
    port[pl] = '\0';
    return 0;
}

// Pairs as the initiator and stores the record and the private key.
static int pair_and_store(char code[PIGEON_PAIRING_CODE_LEN + 1])
{
    uint8_t tokbuf[1024];
    long tn = read_file("token", tokbuf, sizeof(tokbuf) - 1);
    if (tn <= 0) return fail("read token");
    while (tn > 0 && (tokbuf[tn - 1] == '\n' || tokbuf[tn - 1] == '\r')) tn--;

    pigeon_pairing_token *token = NULL;
    int rv = pigeon_pairing_token_decode_text((const char *)tokbuf, (size_t)tn, &token);
    if (rv != PIGEON_OK) return fail("decode token: %d", rv);
    if (pigeon_pairing_token_expired(token, (uint64_t)time(NULL))) {
        pigeon_pairing_token_free(token);
        return fail("token expired");
    }
    char host[256], port[16];
    if (split_url(pigeon_pairing_token_relay_url(token), host, sizeof(host), port, sizeof(port)) != 0) {
        pigeon_pairing_token_free(token);
        return fail("token relay URL");
    }

    pigeon_keypair kp;
    if (pigeon_generate_keypair(&kp) != 0) {
        pigeon_pairing_token_free(token);
        return fail("generate key pair");
    }

    pigeon_ngtcp2_transport *conn = calloc(1, sizeof(*conn));
    if (!conn) {
        pigeon_pairing_token_free(token);
        return fail("out of memory");
    }
    pigeon_ngtcp2_config cfg = {
        .host = host, .port = port,
        .instance_id = pigeon_pairing_token_relay_instance_id(token),
        .role = PIGEON_ROLE_CONNECT,
        .tls = { .ca_file = relay_ca },
    };
    if (pigeon_ngtcp2_transport_init(conn, &cfg) != 0) {
        int r = fail("pairing dial: %s", conn->last_error);
        free(conn);
        pigeon_pairing_token_free(token);
        return r;
    }
    pigeon_noise_static_key key;
    pigeon_noise_static_key_from_keypair(&key, &kp);
    pigeon_pairing_args a = {
        .token = token, .identity = &key,
        .transport = pigeon_ngtcp2_as_transport(conn),
        .primary = pigeon_ngtcp2_transport_primary_handle(conn),
        .challenge = pigeon_ngtcp2_transport_admit_challenge(conn), // section 5.5
    };
    pigeon_pairing *p = NULL;
    pigeon_pairing_record rec;
    memset(&rec, 0, sizeof(rec));
    rv = a.primary ? pigeon_pairing_initiator_new(&a, &p) : PIGEON_ERR;
    if (rv == PIGEON_OK) rv = pigeon_pairing_handshake(p);
    if (rv == PIGEON_OK) rv = pigeon_pairing_code(p, code);
    if (rv == PIGEON_OK && write_secret("code", code, strlen(code)) != 0) rv = PIGEON_ERR;
    if (rv == PIGEON_OK) rv = pigeon_pairing_finish(p, true, &rec);
    pigeon_pairing_free(p);
    pigeon_pairing_token_free(token); // a bearer secret: never kept after the ceremony
    pigeon_ngtcp2_transport_close(conn);
    free(conn);
    if (rv != PIGEON_OK) {
        pigeon_secure_zero(&kp, sizeof(kp));
        return fail("pairing: %d", rv);
    }

    uint8_t blob[PIGEON_PAIRING_RECORD_MAX_LEN];
    size_t blob_len = 0;
    rv = pigeon_pairing_record_encode(&rec, blob, sizeof(blob), &blob_len);
    pigeon_pairing_record_wipe(&rec);
    if (rv != PIGEON_OK ||
        write_secret("record", blob, blob_len) != 0 ||
        write_secret("identity", kp.private_key, sizeof(kp.private_key)) != 0) {
        pigeon_secure_zero(&kp, sizeof(kp));
        pigeon_secure_zero(blob, sizeof(blob));
        return fail("store record and identity");
    }
    pigeon_secure_zero(&kp, sizeof(kp));
    pigeon_secure_zero(blob, sizeof(blob));
    return 0;
}

// Reconnects from what was stored and runs the exchange.
static int reconnect_and_talk(const char *code)
{
    uint8_t priv[64];
    pigeon_keypair kp;
    if (read_file("identity", priv, sizeof(priv)) != 32 || pigeon_keypair_from_private(&kp, priv) != 0) {
        return fail("load identity");
    }
    pigeon_secure_zero(priv, sizeof(priv));
    uint8_t blob[PIGEON_PAIRING_RECORD_MAX_LEN + 1];
    long bn = read_file("record", blob, sizeof(blob));
    pigeon_pairing_record rec;
    if (bn <= 0 || pigeon_pairing_record_decode(blob, (size_t)bn, kp.public_key, &rec) != PIGEON_OK) {
        pigeon_secure_zero(&kp, sizeof(kp));
        return fail("load record");
    }
    pigeon_secure_zero(blob, sizeof(blob));
    char host[256], port[16];
    if (split_url(rec.relay_url, host, sizeof(host), port, sizeof(port)) != 0) {
        pigeon_secure_zero(&kp, sizeof(kp));
        pigeon_pairing_record_wipe(&rec);
        return fail("record relay URL");
    }

    pigeon_dgchannel_def dgs[1];
    memset(dgs, 0, sizeof(dgs));
    snprintf(dgs[0].name, sizeof(dgs[0].name), "dg");
    dgs[0].channel_id = 1;
    pigeon_connect_args ca = {
        .relay_host = host, .relay_port = port,
        .identity = &kp, .record = &rec,
        .datagrams = dgs, .datagram_count = 1,
        .tls = { .ca_file = relay_ca },
    };
    pigeon_connection *conn = NULL;
    int rv = pigeon_connect(&ca, &conn);
    pigeon_secure_zero(&kp, sizeof(kp));
    pigeon_pairing_record_wipe(&rec);
    if (rv != 0) return fail("reconnect: %d", rv);
    pigeon_session *s = pigeon_connect_session(conn);
    pigeon_transport *t = pigeon_ngtcp2_as_transport(pigeon_connect_transport(conn));

    int result = 1;
    pigeon_stream *st = NULL;
    uint8_t buf[MSG_CAP];
    const char *up = "up from " SDK, *down = "down to " SDK;
    const char *dg_up = "dg up from " SDK, *dg_down = "dg down to " SDK;
    char peer[PIGEON_INSTANCE_ID_LEN + 1];
    snprintf(peer, sizeof(peer), "%s", pigeon_session_peer_instance_id(s));

    if ((rv = pigeon_session_open_stream(s, "echo", &st)) != 0) { fail("open stream: %d", rv); goto out; }
    if ((rv = pigeon_stream_send(st, (const uint8_t *)up, strlen(up))) != 0) { fail("stream send: %d", rv); goto out; }
    rv = pigeon_stream_recv(st, buf, sizeof(buf));
    if (rv < 0 || (size_t)rv != strlen(down) || memcmp(buf, down, (size_t)rv) != 0) {
        fail("stream reply: %d", rv);
        goto out;
    }
    if ((rv = pigeon_stream_recv(st, buf, sizeof(buf))) != PIGEON_ERR_EOF) {
        fail("stream end: %d, want the backend's close record", rv);
        goto out;
    }

    // Datagrams are unreliable: resend until the reply arrives, each
    // receive bounded by the transport's read deadline.
    pigeon_datagram dg;
    if (pigeon_session_get_datagram(s, "dg", &dg) != 0) { fail("datagram channel"); goto out; }
    int got = 0;
    for (int i = 0; i < DATAGRAM_TRIES && !got; i++) {
        if ((rv = pigeon_datagram_send(&dg, (const uint8_t *)dg_up, strlen(dg_up))) != 0) {
            fail("datagram send: %d", rv);
            goto out;
        }
        if (t->set_read_deadline(t->userdata, DATAGRAM_WAIT_MS, 0) != 0) { fail("read deadline"); goto out; }
        pigeon_datagram_part part;
        rv = pigeon_datagram_recv(&dg, buf, sizeof(buf), &part);
        (void)t->set_read_deadline(t->userdata, 0, 0);
        got = rv >= 0 && (size_t)rv == strlen(dg_down) && memcmp(buf, dg_down, (size_t)rv) == 0;
    }
    if (!got) { fail("no datagram reply"); goto out; }

    if ((rv = pigeon_stream_close_write(st)) != 0) { fail("stream close: %d", rv); goto out; }
    if ((rv = pigeon_session_close(s)) != 0) { fail("session close: %d", rv); goto out; }
    // The Go backend answers a close record with its own.
    if ((rv = pigeon_session_await_close(s)) != 0) { fail("peer close record: %d", rv); goto out; }

    char line[256];
    int n = snprintf(line, sizeof(line),
                     "JOURNEY-RESULT sdk=%s code=%s peer=%s stream=ok datagram=ok close=ok\n",
                     SDK, code, peer);
    fputs(line, stdout);
    if (n <= 0 || write_secret("result", line, (size_t)n) != 0) { fail("write result"); goto out; }
    result = 0;
out:
    pigeon_stream_free(st);
    pigeon_connect_close(conn);
    return result;
}

int main(int argc, char **argv)
{
    if (argc != 2) return fail("usage: journey_client <dir>");
    dir = argv[1];
    pthread_t watch;
    if (pthread_create(&watch, NULL, harness_watch, NULL) != 0) return fail("harness watch thread");
    pthread_detach(watch);
    path_of(relay_ca, sizeof(relay_ca), "relay-ca.pem");
    char code[PIGEON_PAIRING_CODE_LEN + 1];
    if (pair_and_store(code) != 0) return 1;
    if (wait_file("ready", READY_WAIT_MS) != 0) return fail("no ready file");
    return reconnect_and_talk(code);
}
