// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Platform trust for the ngtcp2 transport on Android: the system CA
// certificates, read from the updatable Conscrypt module's directory
// (Android 14 and later) or else from /system/etc/security/cacerts.
// #included by ngtcp2_transport.c.
//
// Those directories name each file by OpenSSL's pre-1.0 subject hash,
// which OpenSSL 3's hashed-directory lookup does not compute, so every
// file is read and added to one store instead. The store is built once
// per process and shared by every connection (X509_STORE is reference
// counted and safe for concurrent lookups). Roots the user disabled in
// Settings and user-added CAs are not consulted, matching the platform
// default for apps since Android 7.

#include <dirent.h>

static const char *const android_ca_dirs[] = {
    "/apex/com.android.conscrypt/cacerts",
    "/system/etc/security/cacerts",
};

static pthread_once_t android_store_once = PTHREAD_ONCE_INIT;
static X509_STORE *android_store; // NULL if no directory held a certificate

// Adds every certificate file in dir to store. Returns how many.
static int android_add_dir(X509_STORE *store, const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) return 0;
    int total = 0;
    struct dirent *e;
    char path[512];
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        if (snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) >= (int)sizeof(path)) continue;
        int n = store_add_pem_file(store, path);
        if (n > 0) total += n;
    }
    closedir(d);
    return total;
}

static void android_store_build(void)
{
    X509_STORE *store = X509_STORE_new();
    if (!store) return;
    // The first directory that holds certificates is the platform's
    // current set (the module's supersedes the system image's).
    for (size_t i = 0; i < sizeof(android_ca_dirs) / sizeof(android_ca_dirs[0]); i++) {
        if (android_add_dir(store, android_ca_dirs[i]) > 0) {
            android_store = store;
            return;
        }
    }
    X509_STORE_free(store);
}

static int platform_trust_configure(pigeon_ngtcp2_transport *t, SSL_CTX *ctx)
{
    pthread_once(&android_store_once, android_store_build);
    if (!android_store) {
        set_error(t, "relay TLS: no system CA certificates found");
        return -1;
    }
    SSL_CTX_set1_cert_store(ctx, android_store);
    return 0;
}

// Caller-supplied roots need nothing more here: OpenSSL verifies the
// chain and host against the store configure_explicit_trust filled.
static int platform_explicit_trust_configure(pigeon_ngtcp2_transport *t, SSL_CTX *ctx)
{
    (void)t;
    (void)ctx;
    return 0;
}
