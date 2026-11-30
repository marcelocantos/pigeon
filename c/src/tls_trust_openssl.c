// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Platform trust for the ngtcp2 transport on Linux and other Unix
// systems: the system CA bundle. #included by ngtcp2_transport.c.
//
// The vendored OpenSSL's compiled-in default paths name the build
// host's install tree, so they are not relied on. The store holds, in
// this order: the files and directories that SSL_CERT_FILE and
// SSL_CERT_DIR name; the first well-known distribution bundle that
// exists (the list Go's crypto/x509 uses); and /etc/ssl/certs as a
// hashed directory when no bundle was found. The store is built once per
// process and shared by every connection.

static const char *const openssl_ca_bundles[] = {
    "/etc/ssl/certs/ca-certificates.crt",                // Debian, Ubuntu, Gentoo, Arch
    "/etc/pki/tls/certs/ca-bundle.crt",                  // Fedora, RHEL 6
    "/etc/ssl/ca-bundle.pem",                            // openSUSE
    "/etc/pki/tls/cacert.pem",                           // OpenELEC
    "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem", // CentOS, RHEL 7
    "/etc/ssl/cert.pem",                                 // Alpine, macOS, BSDs
    "/usr/local/share/certs/ca-root-nss.crt",            // FreeBSD
};

static pthread_once_t openssl_store_once = PTHREAD_ONCE_INIT;
static X509_STORE *openssl_store; // NULL if nothing was found

static void openssl_store_build(void)
{
    X509_STORE *store = X509_STORE_new();
    if (!store) return;
    bool found = false;

    const char *env_file = getenv("SSL_CERT_FILE");
    if (env_file && env_file[0] && store_add_pem_file(store, env_file) > 0) found = true;
    const char *env_dir = getenv("SSL_CERT_DIR");
    if (env_dir && env_dir[0] && access(env_dir, R_OK) == 0) {
        X509_LOOKUP *dir = X509_STORE_add_lookup(store, X509_LOOKUP_hash_dir());
        if (dir && X509_LOOKUP_add_dir(dir, env_dir, X509_FILETYPE_PEM) == 1) found = true;
    }

    bool bundle = false;
    for (size_t i = 0; i < sizeof(openssl_ca_bundles) / sizeof(openssl_ca_bundles[0]); i++) {
        if (store_add_pem_file(store, openssl_ca_bundles[i]) > 0) {
            bundle = true;
            break;
        }
    }
    if (!bundle && access("/etc/ssl/certs", R_OK) == 0) {
        X509_LOOKUP *dir = X509_STORE_add_lookup(store, X509_LOOKUP_hash_dir());
        if (dir && X509_LOOKUP_add_dir(dir, "/etc/ssl/certs", X509_FILETYPE_PEM) == 1) {
            bundle = true;
        }
    }
    ERR_clear_error();
    if (!found && !bundle) {
        X509_STORE_free(store);
        return;
    }
    openssl_store = store;
}

static int platform_trust_configure(pigeon_ngtcp2_transport *t, SSL_CTX *ctx)
{
    pthread_once(&openssl_store_once, openssl_store_build);
    if (!openssl_store) {
        set_error(t, "relay TLS: no system CA bundle found (set SSL_CERT_FILE)");
        return -1;
    }
    SSL_CTX_set1_cert_store(ctx, openssl_store);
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
