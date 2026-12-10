// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// The transport's TLS trust inputs that are bytes or strings
// (🎯T72.2, docs/protocol-v2.md section 4.1): the caller-supplied CA
// roots (PEM in memory, as pigeon_tls_config.ca_pem carries them, and as a
// file, as ca_file does) and the host name that decides IP versus DNS
// verification. It #includes the transport (its test seam), so the
// platform trust code for the build host is compiled in too.
//
// What it does not reach: the certificate chain a relay presents is
// parsed by OpenSSL and evaluated by OpenSSL or, on Apple platforms,
// by Security.framework; see c/fuzz/surface-exclusions.txt.
//
// Input: [mode u8][bytes]. Mode % 3: 0 = ca_pem through
// configure_explicit_trust, 1 = a CA file through the same function,
// 2 = a host name.

#include "../src/ngtcp2_transport.c"

#include "fuzz_common.h"

#include <unistd.h>

static SSL_CTX *g_ctx;
static char g_ca_path[64];
static pigeon_ngtcp2_transport *g_t;

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    (void)argc; (void)argv;
    if (sodium_init() < 0) abort();
    g_ctx = SSL_CTX_new(TLS_client_method());
    g_t = (pigeon_ngtcp2_transport *)calloc(1, sizeof(*g_t));
    if (!g_ctx || !g_t) abort();
    snprintf(g_ca_path, sizeof(g_ca_path), "/tmp/pigeon-fuzz-trust-%d.pem", (int)getpid());
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 1) return 0;
    uint8_t mode = data[0];
    size_t len = size - 1;
    char *in = (char *)malloc(len + 1);
    if (!in) abort();
    memcpy(in, data + 1, len);
    in[len] = '\0';

    switch (mode % 3) {
    case 0: {
        // A fresh store each run: configure_explicit_trust adds to the
        // context's store, so reset it to keep runs independent.
        X509_STORE *fresh = X509_STORE_new();
        if (!fresh) abort();
        SSL_CTX_set_cert_store(g_ctx, fresh);
        pigeon_tls_config tls = {0};
        tls.ca_pem = in;
        int rv = configure_explicit_trust(g_t, g_ctx, &tls);
        FUZZ_ASSERT(rv == 0 || rv == -1);
        // The same bytes through the PEM reader directly.
        BIO *bio = BIO_new_mem_buf(data + 1, (int)len);
        FUZZ_ASSERT(bio != NULL);
        int n = store_add_pem(fresh, bio);
        BIO_free(bio);
        FUZZ_ASSERT(n >= -1);
        break;
    }
    case 1: {
        X509_STORE *fresh = X509_STORE_new();
        if (!fresh) abort();
        FILE *f = fopen(g_ca_path, "wb");
        if (!f) abort();
        if (len > 0 && fwrite(data + 1, 1, len, f) != len) abort();
        fclose(f);
        int n = store_add_pem_file(fresh, g_ca_path);
        FUZZ_ASSERT(n >= -1);
        X509_STORE_free(fresh);
        break;
    }
    default: {
        bool ip = host_is_ip(in);
        // An IP literal holds only hex digits, '.', ':' and, on some libcs,
        // a "%zone" suffix (macOS accepts "::%1"); a name with any other
        // character before a '%' is never an IP literal.
        for (size_t i = 0; i < strlen(in) && ip; i++) {
            char ch = in[i];
            if (ch == '%') break;
            FUZZ_ASSERT((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') ||
                        (ch >= 'A' && ch <= 'F') || ch == '.' || ch == ':');
        }
        break;
    }
    }
    free(in);
    return 0;
}
