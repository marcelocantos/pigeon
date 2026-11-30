// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Platform trust for the ngtcp2 transport on Apple platforms (macOS,
// iOS): the relay's chain is evaluated by the Security framework
// (SecTrust with an SSL server policy for the host dialled), so the
// system and user trust settings apply exactly as they do to the
// platform's own TLS. #included by ngtcp2_transport.c; link with
// -framework Security -framework CoreFoundation.
//
// OpenSSL hands the chain the relay sent to the certificate verify
// callback, which replaces OpenSSL's own chain building and host check;
// a refusal fails the QUIC handshake (SSL_VERIFY_PEER is set by
// init_ssl). That holds for caller-supplied roots too: the certificates
// configure_explicit_trust loaded become SecTrust's only anchors, so on
// Apple platforms one verifier (and one host check) decides every
// connection, and every test that supplies a CA exercises it.

#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>

// Appends x as a SecCertificate to certs. Returns 0, or -1.
static int apple_append_cert(CFMutableArrayRef certs, X509 *x)
{
    unsigned char *der = NULL;
    int len = i2d_X509(x, &der);
    if (len <= 0) return -1;
    CFDataRef data = CFDataCreate(kCFAllocatorDefault, der, len);
    OPENSSL_free(der);
    if (!data) return -1;
    SecCertificateRef cert = SecCertificateCreateWithData(kCFAllocatorDefault, data);
    CFRelease(data);
    if (!cert) return -1;
    CFArrayAppendValue(certs, cert);
    CFRelease(cert);
    return 0;
}

// The OpenSSL verify error closest to a SecTrust failure, so that
// check_peer_verified can name it.
static int apple_x509_error(CFErrorRef err, bool ip_host)
{
    switch (err ? CFErrorGetCode(err) : 0) {
    case errSecHostNameMismatch:
        return ip_host ? X509_V_ERR_IP_ADDRESS_MISMATCH : X509_V_ERR_HOSTNAME_MISMATCH;
    case errSecCertificateExpired: return X509_V_ERR_CERT_HAS_EXPIRED;
    case errSecNotTrusted:         return X509_V_ERR_CERT_UNTRUSTED;
    default:                       return X509_V_ERR_CERT_REJECTED;
    }
}

// Every certificate in store, as SecCertificates. NULL on failure or if
// the store holds none.
static CFArrayRef apple_store_anchors(X509_STORE *store)
{
    CFMutableArrayRef anchors = CFArrayCreateMutable(kCFAllocatorDefault, 0, &kCFTypeArrayCallBacks);
    if (!anchors) return NULL;
    bool ok = X509_STORE_lock(store) == 1;
    STACK_OF(X509_OBJECT) *objs = ok ? X509_STORE_get0_objects(store) : NULL;
    for (int i = 0; ok && objs && i < sk_X509_OBJECT_num(objs); i++) {
        X509 *x = X509_OBJECT_get0_X509(sk_X509_OBJECT_value(objs, i));
        if (x) ok = apple_append_cert(anchors, x) == 0;
    }
    X509_STORE_unlock(store);
    if (!ok || CFArrayGetCount(anchors) == 0) {
        CFRelease(anchors);
        return NULL;
    }
    return anchors;
}

// Evaluates the relay's chain with SecTrust for the host dialled: against
// the system's roots, or (explicit) against the certificates in the
// SSL_CTX's store alone, without network fetches.
static int apple_verify(X509_STORE_CTX *xctx, pigeon_ngtcp2_transport *t, bool explicit)
{
    X509 *leaf = X509_STORE_CTX_get0_cert(xctx);
    STACK_OF(X509) *sent = X509_STORE_CTX_get0_untrusted(xctx);
    CFMutableArrayRef certs = CFArrayCreateMutable(kCFAllocatorDefault, 0, &kCFTypeArrayCallBacks);
    CFStringRef host = CFStringCreateWithCString(kCFAllocatorDefault, t->host, kCFStringEncodingUTF8);
    SecPolicyRef policy = host ? SecPolicyCreateSSL(true, host) : NULL;
    CFArrayRef anchors = explicit ? apple_store_anchors(X509_STORE_CTX_get0_store(xctx)) : NULL;
    SecTrustRef trust = NULL;
    CFErrorRef err = NULL;
    bool ok = certs && policy && leaf && (!explicit || anchors) && apple_append_cert(certs, leaf) == 0;
    // The leaf first, then the intermediates the relay sent.
    for (int i = 0; ok && sent && i < sk_X509_num(sent); i++) {
        X509 *x = sk_X509_value(sent, i);
        if (X509_cmp(x, leaf) == 0) continue;
        ok = apple_append_cert(certs, x) == 0;
    }
    if (ok) ok = SecTrustCreateWithCertificates(certs, policy, &trust) == errSecSuccess;
    if (ok && explicit) {
        ok = SecTrustSetAnchorCertificates(trust, anchors) == errSecSuccess &&
             SecTrustSetAnchorCertificatesOnly(trust, true) == errSecSuccess &&
             SecTrustSetNetworkFetchAllowed(trust, false) == errSecSuccess;
    }
    if (ok) ok = SecTrustEvaluateWithError(trust, &err);
    X509_STORE_CTX_set_error(xctx, ok ? X509_V_OK : apple_x509_error(err, host_is_ip(t->host)));
    if (err) CFRelease(err);
    if (trust) CFRelease(trust);
    if (anchors) CFRelease(anchors);
    if (policy) CFRelease(policy);
    if (host) CFRelease(host);
    if (certs) CFRelease(certs);
    return ok ? 1 : 0;
}

static int apple_verify_system_cb(X509_STORE_CTX *xctx, void *arg)
{
    return apple_verify(xctx, arg, false);
}

static int apple_verify_explicit_cb(X509_STORE_CTX *xctx, void *arg)
{
    return apple_verify(xctx, arg, true);
}

static int platform_trust_configure(pigeon_ngtcp2_transport *t, SSL_CTX *ctx)
{
    SSL_CTX_set_cert_verify_callback(ctx, apple_verify_system_cb, t);
    return 0;
}

static int platform_explicit_trust_configure(pigeon_ngtcp2_transport *t, SSL_CTX *ctx)
{
    SSL_CTX_set_cert_verify_callback(ctx, apple_verify_explicit_cb, t);
    return 0;
}
