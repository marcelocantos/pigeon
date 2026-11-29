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
// callback, which replaces OpenSSL's own chain building; a refusal
// fails the QUIC handshake (SSL_VERIFY_PEER is set by init_ssl).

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
static int apple_x509_error(CFErrorRef err)
{
    switch (err ? CFErrorGetCode(err) : 0) {
    case errSecHostNameMismatch:   return X509_V_ERR_HOSTNAME_MISMATCH;
    case errSecCertificateExpired: return X509_V_ERR_CERT_HAS_EXPIRED;
    case errSecNotTrusted:         return X509_V_ERR_CERT_UNTRUSTED;
    default:                       return X509_V_ERR_CERT_REJECTED;
    }
}

static int apple_verify_cb(X509_STORE_CTX *xctx, void *arg)
{
    pigeon_ngtcp2_transport *t = arg;
    X509 *leaf = X509_STORE_CTX_get0_cert(xctx);
    STACK_OF(X509) *sent = X509_STORE_CTX_get0_untrusted(xctx);
    CFMutableArrayRef certs = CFArrayCreateMutable(kCFAllocatorDefault, 0, &kCFTypeArrayCallBacks);
    CFStringRef host = CFStringCreateWithCString(kCFAllocatorDefault, t->host, kCFStringEncodingUTF8);
    SecPolicyRef policy = host ? SecPolicyCreateSSL(true, host) : NULL;
    SecTrustRef trust = NULL;
    CFErrorRef err = NULL;
    bool ok = certs && policy && leaf && apple_append_cert(certs, leaf) == 0;
    // The leaf first, then the intermediates the relay sent.
    for (int i = 0; ok && sent && i < sk_X509_num(sent); i++) {
        X509 *x = sk_X509_value(sent, i);
        if (X509_cmp(x, leaf) == 0) continue;
        ok = apple_append_cert(certs, x) == 0;
    }
    if (ok) ok = SecTrustCreateWithCertificates(certs, policy, &trust) == errSecSuccess;
    if (ok) ok = SecTrustEvaluateWithError(trust, &err);
    X509_STORE_CTX_set_error(xctx, ok ? X509_V_OK : apple_x509_error(err));
    if (err) CFRelease(err);
    if (trust) CFRelease(trust);
    if (policy) CFRelease(policy);
    if (host) CFRelease(host);
    if (certs) CFRelease(certs);
    return ok ? 1 : 0;
}

static int platform_trust_configure(pigeon_ngtcp2_transport *t, SSL_CTX *ctx)
{
    SSL_CTX_set_cert_verify_callback(ctx, apple_verify_cb, t);
    return 0;
}
