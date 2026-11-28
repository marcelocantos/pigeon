// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// JNI shim for the Pigeon C peer library (T30).
//
// This shim exposes the post-T22 pigeon_session / pigeon_stream /
// pigeon_datagram API to Kotlin/Java via JNI. Native objects are
// allocated on the C heap and referenced from the JVM via opaque jlong
// handles; the Kotlin wrappers (Session, Stream, Datagram) own them
// and free via close().
//
// Two transport flavours are supported:
//
//   1. The library's in-process loopback transport (loopback.h). Used
//      by the JNI unit tests to exercise the full multi-stream wire end
//      to end without a live ngtcp2 stack. See newLoopbackPair below.
//
//   2. A JVM-callback transport (T36): each pigeon_transport vtable
//      entry thunks through JNI back into a Kotlin object that
//      implements com.marcelocantos.pigeon.peer.JniQuicTransport. This
//      lets the Kotlin side own the underlying QUIC stack (Kwik on
//      desktop JVM, Cronet / native ngtcp2 on Android) while libpigeon
//      drives all AEAD / wire framing. See jniTransportSessionPair
//      and the jni_transport_* helpers below.
//
// Sessions exist only after a handshake: the loopback and JVM-transport
// pairs run a real in-memory Noise handshake (pigeon_test_session_pair),
// and connectionActivate runs v1 activation. No JNI call builds a
// session from key material.
//
// Build:
//   clang -shared -fPIC \
//     -I${JNI_HEADERS} -Idist -Ic/vendor/build/include \
//     -DPIGEON_CRYPTO_LIBSODIUM \
//     dist/pigeon.c c/jni/pigeon_jni.c \
//     c/vendor/build/lib/libsodium.a \
//     -o libpigeon-jni.dylib
//
// All JNI methods follow the canonical naming convention for the
// class com.marcelocantos.pigeon.jni.PigeonNative, registered in
// PigeonNative.kt with `external fun` declarations.

#include <jni.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "pigeon.h"
#include "loopback.h"
#include "pigeon/ngtcp2_transport.h"

// Protocol v1 AEAD (pigeon_channel_*, pigeon_derive_session_key) for the
// Kotlin v1 Channel and crypto vectors. Internal to libpigeon: it is not
// in the public headers, and 🎯T73.8 removes this use.
#include "../src/v1_internal.h"

// ----------------------------------------------------------------------------
// JavaVM* cache (T36).
//
// Every JVM-callback transport thunk needs a JNIEnv* on the current
// thread. Per the JNI spec the JNIEnv* is per-thread, so we cache the
// JavaVM* once (it's process-global) and recover the JNIEnv* on each
// call via GetEnv / AttachCurrentThread. For our use cases the calls
// always happen on the calling thread (libpigeon is single-threaded;
// the caller is already in JNI), so GetEnv almost always succeeds and
// we don't need to detach.
// ----------------------------------------------------------------------------

static JavaVM *g_jvm = NULL;

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *reserved)
{
    (void)reserved;
    g_jvm = vm;
    return JNI_VERSION_1_6;
}

// Fetch the JNIEnv* for the current thread, attaching to the JVM if
// the thread isn't already attached. On success *out_attached signals
// whether the caller is responsible for DetachCurrentThread.
//
// In practice libpigeon's JVM-callback transport is always invoked on
// the same JVM thread that called into the JNI surface, so GetEnv
// succeeds and *out_attached stays false. We still handle the attach
// case for robustness (e.g. future native callback dispatch threads).
static JNIEnv *jni_env_for_thread(bool *out_attached)
{
    if (out_attached) *out_attached = false;
    if (!g_jvm) return NULL;
    JNIEnv *env = NULL;
    jint rc = (*g_jvm)->GetEnv(g_jvm, (void **)&env, JNI_VERSION_1_6);
    if (rc == JNI_OK) return env;
    if (rc == JNI_EDETACHED) {
        if ((*g_jvm)->AttachCurrentThread(g_jvm, (void **)&env, NULL) != JNI_OK) {
            return NULL;
        }
        if (out_attached) *out_attached = true;
        return env;
    }
    return NULL;
}

static void jni_env_release(bool attached)
{
    if (attached && g_jvm) {
        (*g_jvm)->DetachCurrentThread(g_jvm);
    }
}

// ----------------------------------------------------------------------------
// JNI utilities.
// ----------------------------------------------------------------------------

static void throw_runtime(JNIEnv *env, const char *msg)
{
    jclass cls = (*env)->FindClass(env, "java/lang/RuntimeException");
    if (cls) (*env)->ThrowNew(env, cls, msg);
}

static jbyteArray bytes_to_jba(JNIEnv *env, const uint8_t *buf, size_t len)
{
    jbyteArray arr = (*env)->NewByteArray(env, (jsize)len);
    if (!arr) return NULL;
    (*env)->SetByteArrayRegion(env, arr, 0, (jsize)len, (const jbyte *)buf);
    return arr;
}

// ----------------------------------------------------------------------------
// Crypto: keypair, derive session key, derive confirmation code.
// ----------------------------------------------------------------------------

JNIEXPORT jbyteArray JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_keypair(JNIEnv *env, jclass cls)
{
    (void)cls;
    pigeon_keypair kp;
    if (pigeon_generate_keypair(&kp) != 0) {
        throw_runtime(env, "pigeon_generate_keypair failed");
        return NULL;
    }
    uint8_t out[64];
    memcpy(out, kp.private_key, 32);
    memcpy(out + 32, kp.public_key, 32);
    return bytes_to_jba(env, out, 64);
}

JNIEXPORT jbyteArray JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_deriveSessionKey(
    JNIEnv *env, jclass cls,
    jbyteArray priv, jbyteArray peerPub, jbyteArray info)
{
    (void)cls;
    if ((*env)->GetArrayLength(env, priv) != 32 ||
        (*env)->GetArrayLength(env, peerPub) != 32) {
        throw_runtime(env, "key length must be 32");
        return NULL;
    }
    jbyte *p_priv = (*env)->GetByteArrayElements(env, priv, NULL);
    jbyte *p_pub  = (*env)->GetByteArrayElements(env, peerPub, NULL);
    jsize info_len = info ? (*env)->GetArrayLength(env, info) : 0;
    jbyte *p_info = info ? (*env)->GetByteArrayElements(env, info, NULL) : NULL;

    uint8_t key[32];
    int rc = pigeon_derive_session_key(
        (const uint8_t *)p_priv,
        (const uint8_t *)p_pub,
        (const uint8_t *)p_info, (size_t)info_len,
        key);

    (*env)->ReleaseByteArrayElements(env, priv, p_priv, JNI_ABORT);
    (*env)->ReleaseByteArrayElements(env, peerPub, p_pub, JNI_ABORT);
    if (info) (*env)->ReleaseByteArrayElements(env, info, p_info, JNI_ABORT);

    if (rc != 0) {
        throw_runtime(env, "pigeon_derive_session_key failed");
        return NULL;
    }
    return bytes_to_jba(env, key, 32);
}

JNIEXPORT jstring JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_deriveConfirmationCode(
    JNIEnv *env, jclass cls,
    jbyteArray pubA, jbyteArray pubB)
{
    (void)cls;
    if ((*env)->GetArrayLength(env, pubA) != 32 ||
        (*env)->GetArrayLength(env, pubB) != 32) {
        throw_runtime(env, "pubkey length must be 32");
        return NULL;
    }
    jbyte *a = (*env)->GetByteArrayElements(env, pubA, NULL);
    jbyte *b = (*env)->GetByteArrayElements(env, pubB, NULL);
    char code[7] = {0};
    int rc = pigeon_derive_confirmation_code(
        (const uint8_t *)a, (const uint8_t *)b, code);
    (*env)->ReleaseByteArrayElements(env, pubA, a, JNI_ABORT);
    (*env)->ReleaseByteArrayElements(env, pubB, b, JNI_ABORT);
    if (rc != 0) {
        throw_runtime(env, "pigeon_derive_confirmation_code failed");
        return NULL;
    }
    return (*env)->NewStringUTF(env, code);
}

// ----------------------------------------------------------------------------
// Wire helpers (varint, stream-header).
// ----------------------------------------------------------------------------

JNIEXPORT jbyteArray JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_uvarintEncode(
    JNIEnv *env, jclass cls, jlong v)
{
    (void)cls;
    uint8_t buf[PIGEON_MAX_VARINT_LEN];
    int n = pigeon_uvarint_encode((uint64_t)v, buf, sizeof(buf));
    if (n < 0) {
        throw_runtime(env, "pigeon_uvarint_encode failed");
        return NULL;
    }
    return bytes_to_jba(env, buf, (size_t)n);
}

JNIEXPORT jbyteArray JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_encodeStreamHeader(
    JNIEnv *env, jclass cls, jstring jname)
{
    (void)cls;
    const char *name = NULL;
    size_t name_len = 0;
    if (jname) {
        name = (*env)->GetStringUTFChars(env, jname, NULL);
        name_len = strlen(name);
    }
    uint8_t out[PIGEON_MAX_STREAM_HEADER];
    int n = pigeon_wire_stream_header_encode(name, name_len, out, sizeof(out));
    if (jname) (*env)->ReleaseStringUTFChars(env, jname, name);
    if (n < 0) {
        throw_runtime(env, "pigeon_wire_stream_header_encode failed");
        return NULL;
    }
    return bytes_to_jba(env, out, (size_t)n);
}

// ----------------------------------------------------------------------------
// Channel.
// ----------------------------------------------------------------------------

JNIEXPORT jlong JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_channelInit(
    JNIEnv *env, jclass cls,
    jbyteArray sendKey, jbyteArray recvKey, jint mode)
{
    (void)cls;
    if ((*env)->GetArrayLength(env, sendKey) != 32 ||
        (*env)->GetArrayLength(env, recvKey) != 32) {
        throw_runtime(env, "key length must be 32");
        return 0;
    }
    pigeon_channel *ch = calloc(1, sizeof(pigeon_channel));
    if (!ch) {
        throw_runtime(env, "alloc failed");
        return 0;
    }
    jbyte *s = (*env)->GetByteArrayElements(env, sendKey, NULL);
    jbyte *r = (*env)->GetByteArrayElements(env, recvKey, NULL);
    pigeon_channel_init(ch,
        (const uint8_t *)s, (const uint8_t *)r,
        (pigeon_channel_mode)mode);
    (*env)->ReleaseByteArrayElements(env, sendKey, s, JNI_ABORT);
    (*env)->ReleaseByteArrayElements(env, recvKey, r, JNI_ABORT);
    return (jlong)(intptr_t)ch;
}

JNIEXPORT void JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_channelFree(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)env; (void)cls;
    if (handle) free((void *)(intptr_t)handle);
}

JNIEXPORT jbyteArray JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_channelEncrypt(
    JNIEnv *env, jclass cls, jlong handle, jbyteArray plaintext)
{
    (void)cls;
    pigeon_channel *ch = (pigeon_channel *)(intptr_t)handle;
    if (!ch) { throw_runtime(env, "null channel"); return NULL; }
    jsize pn = (*env)->GetArrayLength(env, plaintext);
    jbyte *p = (*env)->GetByteArrayElements(env, plaintext, NULL);
    size_t out_cap = (size_t)pn + 8 + 16; // seq + GCM tag
    uint8_t *out = malloc(out_cap);
    if (!out) {
        (*env)->ReleaseByteArrayElements(env, plaintext, p, JNI_ABORT);
        throw_runtime(env, "alloc failed");
        return NULL;
    }
    int n = pigeon_channel_encrypt(ch,
        (const uint8_t *)p, (size_t)pn,
        out, out_cap);
    (*env)->ReleaseByteArrayElements(env, plaintext, p, JNI_ABORT);
    if (n < 0) {
        free(out);
        throw_runtime(env, "pigeon_channel_encrypt failed");
        return NULL;
    }
    jbyteArray res = bytes_to_jba(env, out, (size_t)n);
    free(out);
    return res;
}

JNIEXPORT jbyteArray JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_channelDecrypt(
    JNIEnv *env, jclass cls, jlong handle, jbyteArray ciphertext)
{
    (void)cls;
    pigeon_channel *ch = (pigeon_channel *)(intptr_t)handle;
    if (!ch) { throw_runtime(env, "null channel"); return NULL; }
    jsize cn = (*env)->GetArrayLength(env, ciphertext);
    jbyte *c = (*env)->GetByteArrayElements(env, ciphertext, NULL);
    uint8_t *out = malloc((size_t)cn);
    if (!out) {
        (*env)->ReleaseByteArrayElements(env, ciphertext, c, JNI_ABORT);
        throw_runtime(env, "alloc failed");
        return NULL;
    }
    int n = pigeon_channel_decrypt(ch,
        (const uint8_t *)c, (size_t)cn,
        out, (size_t)cn);
    (*env)->ReleaseByteArrayElements(env, ciphertext, c, JNI_ABORT);
    if (n < 0) {
        free(out);
        throw_runtime(env, "pigeon_channel_decrypt failed");
        return NULL;
    }
    jbyteArray res = bytes_to_jba(env, out, (size_t)n);
    free(out);
    return res;
}

// ----------------------------------------------------------------------------
// Loopback session pair.
// ----------------------------------------------------------------------------
//
// The two loopback endpoints are shared by both sessions of a pair
// (refcounted); the last sessionFree releases them.

typedef struct loopback_pair {
    pigeon_loopback_endpoint *a;
    pigeon_loopback_endpoint *b;
    int ref_count;  // sessions that reference this pair (0..2)
} loopback_pair;

// Forward declaration — defined in the JVM-callback transport section
// below. session_holder needs the type so it can own a pointer.
typedef struct jni_transport_udata jni_transport_udata;
static void jni_transport_udata_free(jni_transport_udata *u);

typedef struct native_connection {
    pigeon_ngtcp2_transport transport;
    unsigned int sessions; // connectionClose refuses while a session or pipe borrows the transport
} native_connection;

typedef struct session_holder {
    pigeon_session *session;  // owned
    // For loopback-pair sessions: shared loopback transport.
    loopback_pair  *pair;     // shared with the peer holder, or NULL
    // For JNI-callback sessions: heap-allocated bridge to the Kotlin
    // transport object. NULL for loopback sessions. Owned by this
    // holder — released by sessionFree.
    jni_transport_udata *jni_transport;
    native_connection *connection; // borrowed; Session does not close the transport
} session_holder;

static jobject new_long_array_pair(JNIEnv *env, jlong a, jlong b)
{
    jlongArray arr = (*env)->NewLongArray(env, 2);
    if (!arr) return NULL;
    jlong vals[2] = { a, b };
    (*env)->SetLongArrayRegion(env, arr, 0, 2, vals);
    return arr;
}

// Reads the (names, ids) datagram declaration. Returns -1 with an
// exception pending on a malformed declaration.
static int jni_datagrams(JNIEnv *env, jobjectArray dgnames, jlongArray dgids,
                         pigeon_dgchannel_def chans[PIGEON_MAX_DATAGRAM_CHANNELS],
                         size_t *out_n)
{
    *out_n = 0;
    if (!dgnames || !dgids) return 0;
    jsize n = (*env)->GetArrayLength(env, dgnames);
    if ((*env)->GetArrayLength(env, dgids) != n) {
        throw_runtime(env, "dgnames / dgids length mismatch");
        return -1;
    }
    if (n > PIGEON_MAX_DATAGRAM_CHANNELS) {
        throw_runtime(env, "too many datagram channels");
        return -1;
    }
    jlong *ids = (*env)->GetLongArrayElements(env, dgids, NULL);
    if (!ids) return -1;
    for (jsize i = 0; i < n; i++) {
        jstring jn = (jstring)(*env)->GetObjectArrayElement(env, dgnames, i);
        const char *cn = (*env)->GetStringUTFChars(env, jn, NULL);
        memset(&chans[i], 0, sizeof(chans[i]));
        strncpy(chans[i].name, cn, PIGEON_MAX_NAME_LEN - 1);
        chans[i].channel_id = (uint64_t)ids[i];
        (*env)->ReleaseStringUTFChars(env, jn, cn);
        (*env)->DeleteLocalRef(env, jn);
    }
    (*env)->ReleaseLongArrayElements(env, dgids, ids, JNI_ABORT);
    *out_n = (size_t)n;
    return 0;
}

// Runs the in-memory session handshake over two connected transports.
static int jni_session_pair(const pigeon_transport *ti, const pigeon_transport *tr,
                            const pigeon_dgchannel_def *chans, size_t n,
                            pigeon_session **si, pigeon_session **sr)
{
    pigeon_test_session_pair_args args = {
        .initiator = ti,
        .responder = tr,
        .datagrams = n ? chans : NULL,
        .datagram_count = n,
    };
    return pigeon_test_session_pair(&args, si, sr);
}

// Kotlin: newLoopbackPair(dgNames, dgIds): LongArray(initiator, responder).
JNIEXPORT jlongArray JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_newLoopbackPair(
    JNIEnv *env, jclass cls,
    jobjectArray dgnames, jlongArray dgids)
{
    (void)cls;
    pigeon_dgchannel_def chans[PIGEON_MAX_DATAGRAM_CHANNELS];
    size_t nchans = 0;
    if (jni_datagrams(env, dgnames, dgids, chans, &nchans) != 0) return NULL;

    loopback_pair *lp = calloc(1, sizeof(loopback_pair));
    session_holder *ha = calloc(1, sizeof(session_holder));
    session_holder *hb = calloc(1, sizeof(session_holder));
    if (lp) {
        lp->a = pigeon_loopback_new();
        lp->b = pigeon_loopback_new();
    }
    if (!lp || !lp->a || !lp->b || !ha || !hb) {
        if (lp) { pigeon_loopback_free(lp->a); pigeon_loopback_free(lp->b); }
        free(ha); free(hb); free(lp);
        throw_runtime(env, "alloc failed");
        return NULL;
    }
    pigeon_loopback_pair(lp->a, lp->b);
    pigeon_transport ta, tb;
    pigeon_loopback_fill_transport(&ta, lp->a);
    pigeon_loopback_fill_transport(&tb, lp->b);
    if (jni_session_pair(&ta, &tb, chans, nchans, &ha->session, &hb->session) != 0) {
        pigeon_loopback_free(lp->a); pigeon_loopback_free(lp->b);
        free(ha); free(hb); free(lp);
        throw_runtime(env, "in-memory session handshake failed");
        return NULL;
    }
    ha->pair = lp;
    hb->pair = lp;
    lp->ref_count = 2;
    return new_long_array_pair(env,
        (jlong)(intptr_t)ha, (jlong)(intptr_t)hb);
}

JNIEXPORT void JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_sessionFree(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)env; (void)cls;
    session_holder *h = (session_holder *)(intptr_t)handle;
    if (!h) return;
    pigeon_session_free(h->session);
    h->session = NULL;
    if (h->connection) h->connection->sessions--;
    if (h->pair && --h->pair->ref_count == 0) {
        pigeon_loopback_free(h->pair->a);
        pigeon_loopback_free(h->pair->b);
        free(h->pair);
    }
    if (h->jni_transport) {
        jni_transport_udata_free(h->jni_transport);
        h->jni_transport = NULL;
    }
    free(h);
}

// ----------------------------------------------------------------------------
// Stream.
// ----------------------------------------------------------------------------
//
// Stream handles are pigeon_stream pointers; streamFree frees them.

JNIEXPORT jlong JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_sessionOpenStream(
    JNIEnv *env, jclass cls, jlong sessionHandle, jstring jname)
{
    (void)cls;
    session_holder *h = (session_holder *)(intptr_t)sessionHandle;
    if (!h) { throw_runtime(env, "null session"); return 0; }
    const char *name = (*env)->GetStringUTFChars(env, jname, NULL);
    pigeon_stream *s = NULL;
    int rc = pigeon_session_open_stream(h->session, name, &s);
    (*env)->ReleaseStringUTFChars(env, jname, name);
    if (rc != 0) {
        throw_runtime(env, "pigeon_session_open_stream failed");
        return 0;
    }
    return (jlong)(intptr_t)s;
}

// Accept the next peer-opened stream, whatever its name (the name is in
// its sealed open record). Returns 0 with no exception when the transport
// has no stream to accept; throws if the stream was refused because the
// session aborted. out_name is filled in via a String[] (size 1).
static jlong jni_accept_next(JNIEnv *env, session_holder *h, jobjectArray nameOut)
{
    pigeon_stream *ps = NULL;
    int rc = pigeon_session_accept_next_stream(h->session, &ps);
    if (rc == PIGEON_ERR) return 0;
    if (rc != PIGEON_OK) {
        throw_runtime(env, "accept stream failed (session aborted)");
        return 0;
    }
    if (nameOut && (*env)->GetArrayLength(env, nameOut) > 0) {
        (*env)->SetObjectArrayElement(env, nameOut, 0,
            (*env)->NewStringUTF(env, pigeon_stream_name(ps)));
    }
    return (jlong)(intptr_t)ps;
}

JNIEXPORT jlong JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_sessionAcceptStream(
    JNIEnv *env, jclass cls, jlong sessionHandle, jobjectArray nameOut)
{
    (void)cls;
    session_holder *h = (session_holder *)(intptr_t)sessionHandle;
    if (!h) { throw_runtime(env, "null session"); return 0; }
    return jni_accept_next(env, h, nameOut);
}

JNIEXPORT void JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_streamFree(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)env; (void)cls;
    pigeon_stream_free((pigeon_stream *)(intptr_t)handle);
}

JNIEXPORT void JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_streamSend(
    JNIEnv *env, jclass cls, jlong handle, jbyteArray msg)
{
    (void)cls;
    pigeon_stream *s = (pigeon_stream *)(intptr_t)handle;
    if (!s) { throw_runtime(env, "null stream"); return; }
    jsize n = (*env)->GetArrayLength(env, msg);
    jbyte *p = (*env)->GetByteArrayElements(env, msg, NULL);
    int rc = pigeon_stream_send(s, (const uint8_t *)p, (size_t)n);
    (*env)->ReleaseByteArrayElements(env, msg, p, JNI_ABORT);
    if (rc != 0) throw_runtime(env, "pigeon_stream_send failed");
}

JNIEXPORT jbyteArray JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_streamRecv(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)cls;
    pigeon_stream *s = (pigeon_stream *)(intptr_t)handle;
    if (!s) { throw_runtime(env, "null stream"); return NULL; }
    uint8_t *buf = malloc(PIGEON_MAX_MSG);
    if (!buf) { throw_runtime(env, "alloc failed"); return NULL; }
    int n = pigeon_stream_recv(s, buf, PIGEON_MAX_MSG);
    if (n < 0) {
        free(buf);
        throw_runtime(env, n == PIGEON_ERR_EOF ? "end of stream"
                         : n == PIGEON_ERR_TRUNCATED ? "stream truncated"
                         : "pigeon_stream_recv failed");
        return NULL;
    }
    jbyteArray res = bytes_to_jba(env, buf, (size_t)n);
    free(buf);
    return res;
}

JNIEXPORT void JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_streamClose(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)env; (void)cls;
    pigeon_stream *s = (pigeon_stream *)(intptr_t)handle;
    if (s) pigeon_stream_close(s);
}

// ----------------------------------------------------------------------------
// Datagram.
// ----------------------------------------------------------------------------

JNIEXPORT jlong JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_sessionGetDatagram(
    JNIEnv *env, jclass cls, jlong sessionHandle, jstring jname)
{
    (void)cls;
    session_holder *h = (session_holder *)(intptr_t)sessionHandle;
    if (!h) { throw_runtime(env, "null session"); return 0; }
    const char *name = (*env)->GetStringUTFChars(env, jname, NULL);
    pigeon_datagram *d = calloc(1, sizeof(pigeon_datagram));
    if (!d) {
        (*env)->ReleaseStringUTFChars(env, jname, name);
        throw_runtime(env, "alloc failed");
        return 0;
    }
    int rc = pigeon_session_get_datagram(h->session, name, d);
    (*env)->ReleaseStringUTFChars(env, jname, name);
    if (rc != 0) {
        free(d);
        throw_runtime(env, "pigeon_session_get_datagram failed");
        return 0;
    }
    return (jlong)(intptr_t)d;
}

JNIEXPORT void JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_datagramFree(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)env; (void)cls;
    if (handle) free((void *)(intptr_t)handle);
}

JNIEXPORT void JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_datagramSend(
    JNIEnv *env, jclass cls, jlong handle, jbyteArray payload)
{
    (void)cls;
    pigeon_datagram *d = (pigeon_datagram *)(intptr_t)handle;
    if (!d) { throw_runtime(env, "null datagram"); return; }
    jsize n = (*env)->GetArrayLength(env, payload);
    jbyte *p = (*env)->GetByteArrayElements(env, payload, NULL);
    int rc = pigeon_datagram_send(d, (const uint8_t *)p, (size_t)n);
    (*env)->ReleaseByteArrayElements(env, payload, p, JNI_ABORT);
    if (rc != 0) throw_runtime(env, "pigeon_datagram_send failed");
}

JNIEXPORT jbyteArray JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_datagramRecv(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)cls;
    pigeon_datagram *d = (pigeon_datagram *)(intptr_t)handle;
    if (!d) { throw_runtime(env, "null datagram"); return NULL; }
    uint8_t *buf = malloc(PIGEON_MAX_MSG);
    if (!buf) { throw_runtime(env, "alloc failed"); return NULL; }
    pigeon_datagram_part part;
    int n = pigeon_datagram_recv(d, buf, PIGEON_MAX_MSG, &part);
    if (n < 0) {
        free(buf);
        throw_runtime(env, "pigeon_datagram_recv failed");
        return NULL;
    }
    // Wrong-channel (PIGEON_ERR_WRONG_CHANNEL) is negative and failed
    // above. Meta (msg_id/index/total) is not yet exposed through JNI — each
    // part's payload is returned; multi-part messages surface as
    // multiple recv calls (🎯T59).
    jbyteArray res = bytes_to_jba(env, buf, (size_t)n);
    free(buf);
    return res;
}

// ----------------------------------------------------------------------------
// JVM-callback transport (T36).
//
// A pigeon_transport whose vtable entries thunk through JNI back into a
// Kotlin object that implements com.marcelocantos.pigeon.peer.JniQuicTransport.
// libpigeon drives all AEAD / wire framing; the Kotlin side owns the
// underlying QUIC stack (Kwik / Cronet / ngtcp2).
//
// Memory model: one heap-allocated `jni_transport_udata` per session.
// The udata box owns one global ref to the Kotlin transport object and
// the cached jmethodIDs for each vtable entry. The C transport vtable's
// `userdata` pointer is the udata pointer; cwire uses the same shape
// (cwire_go_udata) so this stays familiar for cross-language reviewers.
//
// Threading: libpigeon's stream/datagram entry points are called on
// the JVM thread that drove into the JNI surface, so GetEnv succeeds
// and no AttachCurrentThread round-trip happens on the hot path.
// jni_env_for_thread handles the rare attach case for robustness.
// ----------------------------------------------------------------------------

struct jni_transport_udata {
    // Global ref to the Kotlin transport object (implements
    // JniQuicTransport). NULL after jni_transport_udata_free.
    jobject  obj;

    // Cached jmethodIDs (resolved once at construction). jmethodIDs
    // remain valid as long as the class is loaded; the global ref on
    // `obj` keeps the class alive transitively.
    jmethodID m_open_stream;     // ()J
    jmethodID m_accept_stream;   // ()J
    jmethodID m_send_on_stream;  // (J[B)V
    jmethodID m_recv_on_stream;  // (J)[B
    jmethodID m_close_stream;    // (J)V
    jmethodID m_send_datagram;   // ([B)V
    jmethodID m_recv_datagram;   // ()[B
};

// Free the udata. Releases the global ref via the calling thread's
// JNIEnv (recovered via jni_env_for_thread). Idempotent on NULL.
static void jni_transport_udata_free(jni_transport_udata *u)
{
    if (!u) return;
    if (u->obj) {
        bool attached = false;
        JNIEnv *env = jni_env_for_thread(&attached);
        if (env) {
            (*env)->DeleteGlobalRef(env, u->obj);
            jni_env_release(attached);
        }
        u->obj = NULL;
    }
    free(u);
}

// Check for a pending Java exception. If one is set, clear it (so the
// C library doesn't re-enter Java with the exception still set) and
// return -1. Otherwise return 0. The original exception is lost; for
// our use case the transport is expected to throw only on hard errors
// where -1 propagation is the correct response.
//
// (A future enhancement could log the exception via spdlog; for now
// the Kotlin layer surfaces failures as RuntimeException at the API
// boundary, which is good enough for the loopback tests.)
static int jni_clear_pending(JNIEnv *env)
{
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionDescribe(env);
        (*env)->ExceptionClear(env);
        return -1;
    }
    return 0;
}

// --- vtable thunks ---
//
// Each one recovers the JNIEnv*, invokes the Kotlin method, checks for
// a pending exception, and translates errors into a -1 return.

static int jni_tr_open_stream(void *ud, pigeon_stream_handle **out)
{
    jni_transport_udata *u = (jni_transport_udata *)ud;
    bool attached = false;
    JNIEnv *env = jni_env_for_thread(&attached);
    if (!env || !u || !u->obj) return -1;
    jlong h = (*env)->CallLongMethod(env, u->obj, u->m_open_stream);
    int rc = jni_clear_pending(env);
    jni_env_release(attached);
    if (rc != 0) return -1;
    if (h == 0) return -1;
    *out = (pigeon_stream_handle *)(intptr_t)h;
    return 0;
}

static int jni_tr_accept_stream(void *ud, pigeon_stream_handle **out)
{
    jni_transport_udata *u = (jni_transport_udata *)ud;
    bool attached = false;
    JNIEnv *env = jni_env_for_thread(&attached);
    if (!env || !u || !u->obj) return -1;
    jlong h = (*env)->CallLongMethod(env, u->obj, u->m_accept_stream);
    int rc = jni_clear_pending(env);
    jni_env_release(attached);
    if (rc != 0) return -1;
    if (h == 0) return -1;
    *out = (pigeon_stream_handle *)(intptr_t)h;
    return 0;
}

static int jni_tr_send_on_stream(void *ud, pigeon_stream_handle *h,
                                 const uint8_t *data, size_t len)
{
    jni_transport_udata *u = (jni_transport_udata *)ud;
    bool attached = false;
    JNIEnv *env = jni_env_for_thread(&attached);
    if (!env || !u || !u->obj) return -1;
    jbyteArray arr = (*env)->NewByteArray(env, (jsize)len);
    if (!arr) { jni_env_release(attached); return -1; }
    if (len > 0) {
        (*env)->SetByteArrayRegion(env, arr, 0, (jsize)len, (const jbyte *)data);
    }
    (*env)->CallVoidMethod(env, u->obj, u->m_send_on_stream,
                           (jlong)(intptr_t)h, arr);
    int rc = jni_clear_pending(env);
    (*env)->DeleteLocalRef(env, arr);
    jni_env_release(attached);
    return rc;
}

static int jni_tr_recv_on_stream(void *ud, pigeon_stream_handle *h,
                                 uint8_t *buf, size_t buf_len, size_t *out_len)
{
    jni_transport_udata *u = (jni_transport_udata *)ud;
    bool attached = false;
    JNIEnv *env = jni_env_for_thread(&attached);
    if (!env || !u || !u->obj) return -1;
    jobject jres = (*env)->CallObjectMethod(env, u->obj, u->m_recv_on_stream,
                                            (jlong)(intptr_t)h);
    if (jni_clear_pending(env) != 0) {
        if (jres) (*env)->DeleteLocalRef(env, jres);
        jni_env_release(attached);
        return -1;
    }
    if (!jres) {
        jni_env_release(attached);
        return -1;
    }
    jsize n = (*env)->GetArrayLength(env, (jbyteArray)jres);
    if ((size_t)n > buf_len) {
        (*env)->DeleteLocalRef(env, jres);
        jni_env_release(attached);
        return -1;
    }
    if (n > 0) {
        (*env)->GetByteArrayRegion(env, (jbyteArray)jres, 0, n, (jbyte *)buf);
    }
    *out_len = (size_t)n;
    (*env)->DeleteLocalRef(env, jres);
    jni_env_release(attached);
    return 0;
}

static int jni_tr_close_stream(void *ud, pigeon_stream_handle *h)
{
    jni_transport_udata *u = (jni_transport_udata *)ud;
    bool attached = false;
    JNIEnv *env = jni_env_for_thread(&attached);
    if (!env || !u || !u->obj) return -1;
    (*env)->CallVoidMethod(env, u->obj, u->m_close_stream, (jlong)(intptr_t)h);
    int rc = jni_clear_pending(env);
    jni_env_release(attached);
    return rc;
}

static int jni_tr_send_datagram(void *ud, const uint8_t *data, size_t len)
{
    jni_transport_udata *u = (jni_transport_udata *)ud;
    bool attached = false;
    JNIEnv *env = jni_env_for_thread(&attached);
    if (!env || !u || !u->obj) return -1;
    jbyteArray arr = (*env)->NewByteArray(env, (jsize)len);
    if (!arr) { jni_env_release(attached); return -1; }
    if (len > 0) {
        (*env)->SetByteArrayRegion(env, arr, 0, (jsize)len, (const jbyte *)data);
    }
    (*env)->CallVoidMethod(env, u->obj, u->m_send_datagram, arr);
    int rc = jni_clear_pending(env);
    (*env)->DeleteLocalRef(env, arr);
    jni_env_release(attached);
    return rc;
}

static int jni_tr_recv_datagram(void *ud, uint8_t *buf, size_t buf_len, size_t *out_len)
{
    jni_transport_udata *u = (jni_transport_udata *)ud;
    bool attached = false;
    JNIEnv *env = jni_env_for_thread(&attached);
    if (!env || !u || !u->obj) return -1;
    jobject jres = (*env)->CallObjectMethod(env, u->obj, u->m_recv_datagram);
    if (jni_clear_pending(env) != 0) {
        if (jres) (*env)->DeleteLocalRef(env, jres);
        jni_env_release(attached);
        return -1;
    }
    if (!jres) {
        jni_env_release(attached);
        return -1;
    }
    jsize n = (*env)->GetArrayLength(env, (jbyteArray)jres);
    if ((size_t)n > buf_len) {
        (*env)->DeleteLocalRef(env, jres);
        jni_env_release(attached);
        return -1;
    }
    if (n > 0) {
        (*env)->GetByteArrayRegion(env, (jbyteArray)jres, 0, n, (jbyte *)buf);
    }
    *out_len = (size_t)n;
    (*env)->DeleteLocalRef(env, jres);
    jni_env_release(attached);
    return 0;
}

// Build a jni_transport_udata around the supplied Kotlin object. The
// Kotlin object must implement
// com.marcelocantos.pigeon.peer.JniQuicTransport. On success returns a
// heap-allocated box; the caller (sessionInitWithJniTransport) takes
// ownership. Returns NULL and throws a Java RuntimeException on
// failure.
static jni_transport_udata *jni_transport_udata_new(JNIEnv *env, jobject transport)
{
    jclass cls = (*env)->GetObjectClass(env, transport);
    if (!cls) { throw_runtime(env, "GetObjectClass(transport) failed"); return NULL; }

    jni_transport_udata *u = calloc(1, sizeof(*u));
    if (!u) { throw_runtime(env, "alloc failed"); return NULL; }

    u->m_open_stream    = (*env)->GetMethodID(env, cls, "openStream",    "()J");
    u->m_accept_stream  = (*env)->GetMethodID(env, cls, "acceptStream",  "()J");
    u->m_send_on_stream = (*env)->GetMethodID(env, cls, "sendOnStream",  "(J[B)V");
    u->m_recv_on_stream = (*env)->GetMethodID(env, cls, "recvOnStream",  "(J)[B");
    u->m_close_stream   = (*env)->GetMethodID(env, cls, "closeStream",   "(J)V");
    u->m_send_datagram  = (*env)->GetMethodID(env, cls, "sendDatagram",  "([B)V");
    u->m_recv_datagram  = (*env)->GetMethodID(env, cls, "recvDatagram",  "()[B");

    // GetMethodID throws NoSuchMethodError on miss — check once.
    if ((*env)->ExceptionCheck(env)) {
        free(u);
        return NULL;  // exception propagates to Java caller
    }
    if (!u->m_open_stream || !u->m_accept_stream ||
        !u->m_send_on_stream || !u->m_recv_on_stream ||
        !u->m_close_stream || !u->m_send_datagram ||
        !u->m_recv_datagram) {
        free(u);
        throw_runtime(env, "JniQuicTransport method lookup failed");
        return NULL;
    }

    u->obj = (*env)->NewGlobalRef(env, transport);
    if (!u->obj) {
        free(u);
        throw_runtime(env, "NewGlobalRef(transport) failed");
        return NULL;
    }
    return u;
}

static void jni_make_transport(pigeon_transport *t, jni_transport_udata *u)
{
    memset(t, 0, sizeof(*t));
    t->userdata        = u;
    t->open_stream     = jni_tr_open_stream;
    t->accept_stream   = jni_tr_accept_stream;
    t->send_on_stream  = jni_tr_send_on_stream;
    t->recv_on_stream  = jni_tr_recv_on_stream;
    t->close_stream    = jni_tr_close_stream;
    t->send_datagram   = jni_tr_send_datagram;
    t->recv_datagram   = jni_tr_recv_datagram;
}

// Kotlin: jniTransportSessionPair(initiator, responder, dgNames, dgIds):
// LongArray. TEST ONLY: runs the in-memory Noise session handshake over
// two connected JVM-callback transports (the initiator opens the
// primary stream, the responder accepts it) and returns both sessions.
// Each session takes ownership of its JNI transport bridge (a global ref
// plus cached jmethodIDs); sessionFree releases it. The transports'
// own lifetimes stay with the application.
JNIEXPORT jlongArray JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_jniTransportSessionPair(
    JNIEnv *env, jclass cls,
    jobject initiator, jobject responder,
    jobjectArray dgnames, jlongArray dgids)
{
    (void)cls;
    if (!initiator || !responder) { throw_runtime(env, "null transport"); return NULL; }
    pigeon_dgchannel_def chans[PIGEON_MAX_DATAGRAM_CHANNELS];
    size_t nchans = 0;
    if (jni_datagrams(env, dgnames, dgids, chans, &nchans) != 0) return NULL;

    jni_transport_udata *ui = jni_transport_udata_new(env, initiator);
    if (!ui) return NULL;  // exception already pending
    jni_transport_udata *ur = jni_transport_udata_new(env, responder);
    if (!ur) { jni_transport_udata_free(ui); return NULL; }

    session_holder *hi = calloc(1, sizeof(session_holder));
    session_holder *hr = calloc(1, sizeof(session_holder));
    pigeon_transport ti, tr;
    jni_make_transport(&ti, ui);
    jni_make_transport(&tr, ur);
    if (!hi || !hr ||
        jni_session_pair(&ti, &tr, chans, nchans, &hi->session, &hr->session) != 0) {
        jni_transport_udata_free(ui);
        jni_transport_udata_free(ur);
        free(hi); free(hr);
        if (!(*env)->ExceptionCheck(env)) throw_runtime(env, "in-memory session handshake failed");
        return NULL;
    }
    hi->jni_transport = ui;
    hr->jni_transport = ur;
    return new_long_array_pair(env, (jlong)(intptr_t)hi, (jlong)(intptr_t)hr);
}

// Accept the next inbound stream over a JVM-callback transport. Same as
// sessionAcceptStream: the session reads and verifies the stream's
// sealed open record. Returns 0 (no exception) if accept_stream signals
// "no stream available" — the Kotlin layer translates this to
// acceptStream() == null.
JNIEXPORT jlong JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_sessionAcceptStreamGeneric(
    JNIEnv *env, jclass cls, jlong sessionHandle, jobjectArray nameOut)
{
    (void)cls;
    session_holder *h = (session_holder *)(intptr_t)sessionHandle;
    if (!h) { throw_runtime(env, "null session"); return 0; }
    if ((*env)->ExceptionCheck(env)) return 0;
    return jni_accept_next(env, h, nameOut);
}

// ----------------------------------------------------------------------------
// Native ngtcp2 connection (T66.2). A connection owns the QUIC socket/TLS;
// a Session (or pairing pipe) borrows the connection. Close streams/datagrams,
// then Session, then Connection. Neither sessionFree nor pigeon_session_free
// destroys this transport. Calls are single-threaded.
// ----------------------------------------------------------------------------

static void throw_argument(JNIEnv *env, const char *msg)
{
    jclass cls = (*env)->FindClass(env, "java/lang/IllegalArgumentException");
    if (cls) (*env)->ThrowNew(env, cls, msg);
}

static void throw_state(JNIEnv *env, const char *msg)
{
    jclass cls = (*env)->FindClass(env, "java/lang/IllegalStateException");
    if (cls) (*env)->ThrowNew(env, cls, msg);
}

// Kotlin: connectionOpen(String host, String port, String instanceId,
//     int role, String? token, boolean verifyPeer, String? caCertFile,
//     int timeoutMs, ByteArray? identityPrivateKey,
//     ByteArray? listenCapability): Long. Production callers pass
// verifyPeer=true; disabling verification is an explicit
// test/development decision.
//
// Ownership proof (🎯T73.10): REGISTER with a non-empty instanceId and
// LISTEN on a key-derived ID need identityPrivateKey, the 32-byte X25519
// private key the ID derives from. LISTEN on a relay-assigned ID passes
// the 32-byte listenCapability from that ID's register ack instead.
// Both must be null for CONNECT.
JNIEXPORT jlong JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_connectionOpen(
    JNIEnv *env, jclass cls, jstring host, jstring port, jstring instanceId,
    jint role, jstring token, jboolean verifyPeer, jstring caCertFile,
    jint timeoutMs, jbyteArray identityPrivateKey, jbyteArray listenCapability)
{
    (void)cls;
    if (!host || !port || !instanceId || role < PIGEON_ROLE_CONNECT ||
        role > PIGEON_ROLE_LISTEN || timeoutMs < 0) {
        throw_argument(env, "invalid connection configuration");
        return 0;
    }
    if (identityPrivateKey &&
        (*env)->GetArrayLength(env, identityPrivateKey) != (jsize)sizeof(((pigeon_keypair *)0)->private_key)) {
        throw_argument(env, "identityPrivateKey must be 32 bytes");
        return 0;
    }
    if (listenCapability &&
        (*env)->GetArrayLength(env, listenCapability) != PIGEON_LISTEN_CAPABILITY_LEN) {
        throw_argument(env, "listenCapability must be 32 bytes");
        return 0;
    }
    if (role == PIGEON_ROLE_CONNECT && (identityPrivateKey || listenCapability)) {
        throw_argument(env, "CONNECT takes no identity or listen capability");
        return 0;
    }
    pigeon_keypair identity;
    bool have_identity = false;
    if (identityPrivateKey) {
        uint8_t priv[sizeof(identity.private_key)];
        (*env)->GetByteArrayRegion(env, identityPrivateKey, 0, (jsize)sizeof(priv), (jbyte *)priv);
        int rv = pigeon_keypair_from_private(&identity, priv);
        pigeon_secure_zero(priv, sizeof(priv));
        if (rv != 0) {
            throw_argument(env, "invalid identityPrivateKey");
            return 0;
        }
        have_identity = true;
    }
    uint8_t capability[PIGEON_LISTEN_CAPABILITY_LEN];
    if (listenCapability) {
        (*env)->GetByteArrayRegion(env, listenCapability, 0, PIGEON_LISTEN_CAPABILITY_LEN, (jbyte *)capability);
    }
    const char *h = (*env)->GetStringUTFChars(env, host, NULL);
    const char *p = (*env)->GetStringUTFChars(env, port, NULL);
    const char *id = (*env)->GetStringUTFChars(env, instanceId, NULL);
    const char *tok = token ? (*env)->GetStringUTFChars(env, token, NULL) : NULL;
    const char *ca = caCertFile ? (*env)->GetStringUTFChars(env, caCertFile, NULL) : NULL;
    jlong result = 0;
    if ((*env)->ExceptionCheck(env)) goto done;
    if (!*h || !*p || ((role == PIGEON_ROLE_CONNECT || role == PIGEON_ROLE_LISTEN) && !*id)) {
        throw_argument(env, "host, port and CONNECT/LISTEN instanceId must not be empty");
        goto done;
    }
    // CONNECT's wire format is connect:<instanceId>, with no token slot.
    // Never pretend that the relay authenticated a token it never received.
    if (role == PIGEON_ROLE_CONNECT && tok && *tok) {
        throw_argument(env, "CONNECT bearer token is not supported by the relay greeting");
        goto done;
    }
    native_connection *c = calloc(1, sizeof(*c));
    if (!c) { throw_runtime(env, "alloc failed"); goto done; }
    pigeon_ngtcp2_config cfg = {
        .host = h, .port = p, .instance_id = id,
        .role = (pigeon_role)role, .token = tok,
        .verify_peer = verifyPeer == JNI_TRUE, .ca_cert_file = ca,
        .timeout_ms = timeoutMs,
        .identity = have_identity ? &identity : NULL,
        .listen_capability = listenCapability ? capability : NULL,
    };
    if (pigeon_ngtcp2_transport_init(&c->transport, &cfg) != 0) {
        // init cleans up its own partial state on error.
        throw_runtime(env, c->transport.last_error[0] ? c->transport.last_error : "ngtcp2 connection failed");
        free(c);
        goto done;
    }
    result = (jlong)(intptr_t)c;
done:
    pigeon_secure_zero(&identity, sizeof(identity));
    pigeon_secure_zero(capability, sizeof(capability));
    if (ca) (*env)->ReleaseStringUTFChars(env, caCertFile, ca);
    if (tok) (*env)->ReleaseStringUTFChars(env, token, tok);
    if (id) (*env)->ReleaseStringUTFChars(env, instanceId, id);
    if (p) (*env)->ReleaseStringUTFChars(env, port, p);
    if (h) (*env)->ReleaseStringUTFChars(env, host, h);
    return result;
}

static int native_datagrams(JNIEnv *env, jobjectArray dgnames, jlongArray dgids,
    pigeon_dgchannel_def chans[PIGEON_MAX_DATAGRAM_CHANNELS], size_t *out_n)
{
    if ((dgnames == NULL) != (dgids == NULL)) {
        throw_argument(env, "datagram names and ids must both be null or both supplied");
        return -1;
    }
    if (dgnames) {
        jsize count = (*env)->GetArrayLength(env, dgnames);
        if (count > PIGEON_MAX_DATAGRAM_CHANNELS ||
            (*env)->GetArrayLength(env, dgids) != count) {
            throw_argument(env, "invalid datagram channel count");
            return -1;
        }
        jlong *ids = (*env)->GetLongArrayElements(env, dgids, NULL);
        if (!ids) return -1; // OOME pending
        for (jsize i = 0; i < count; i++) {
            jstring name = (jstring)(*env)->GetObjectArrayElement(env, dgnames, i);
            if (!name) {
                (*env)->ReleaseLongArrayElements(env, dgids, ids, JNI_ABORT);
                if (!(*env)->ExceptionCheck(env)) throw_argument(env, "null datagram name");
                return -1;
            }
            const char *str = (*env)->GetStringUTFChars(env, name, NULL);
            if (!str) {
                (*env)->DeleteLocalRef(env, name);
                (*env)->ReleaseLongArrayElements(env, dgids, ids, JNI_ABORT);
                return -1;
            }
            size_t len = strlen(str);
            if (len == 0 || len >= PIGEON_MAX_NAME_LEN || ids[i] <= 0) {
                (*env)->ReleaseStringUTFChars(env, name, str);
                (*env)->DeleteLocalRef(env, name);
                (*env)->ReleaseLongArrayElements(env, dgids, ids, JNI_ABORT);
                throw_argument(env, "invalid datagram name or id");
                return -1;
            }
            memcpy(chans[i].name, str, len);
            chans[i].channel_id = (uint64_t)ids[i];
            (*env)->ReleaseStringUTFChars(env, name, str);
            (*env)->DeleteLocalRef(env, name);
        }
        (*env)->ReleaseLongArrayElements(env, dgids, ids, JNI_ABORT);
        *out_n = (size_t)count;
    }
    return 0;
}

// Kotlin: connectionPairingPipe(Long connection): Long. Binds a pairing
// pipe to a CONNECT connection's primary stream and sends the v1 arrival
// marker. The pipe is not a session and has no record layer: it carries
// the pairing ceremony, which does its own crypto. Free it with
// pairingPipeFree before connectionClose.
JNIEXPORT jlong JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_connectionPairingPipe(
    JNIEnv *env, jclass cls, jlong connHandle)
{
    (void)cls;
    native_connection *c = (native_connection *)(intptr_t)connHandle;
    if (!c || c->transport.role != PIGEON_ROLE_CONNECT) {
        throw_argument(env, "a pairing pipe needs a CONNECT connection");
        return 0;
    }
    if (c->sessions) {
        throw_state(env, "connection already has a session or pipe");
        return 0;
    }
    pigeon_stream_handle *primary = pigeon_ngtcp2_transport_primary_handle(&c->transport);
    if (!primary) {
        throw_runtime(env, "ngtcp2 primary stream unavailable");
        return 0;
    }
    pigeon_pairing_pipe *pipe = calloc(1, sizeof(*pipe));
    if (!pipe) { throw_runtime(env, "alloc failed"); return 0; }
    if (pigeon_pairing_pipe_connect(pipe, pigeon_ngtcp2_as_transport(&c->transport), primary) != 0) {
        free(pipe);
        throw_runtime(env, "pairing arrival marker failed");
        return 0;
    }
    c->sessions++;
    return (jlong)(intptr_t)pipe;
}

JNIEXPORT void JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_pairingPipeSend(
    JNIEnv *env, jclass cls, jlong handle, jbyteArray msg)
{
    (void)cls;
    pigeon_pairing_pipe *p = (pigeon_pairing_pipe *)(intptr_t)handle;
    if (!p) { throw_argument(env, "null pairing pipe"); return; }
    jsize n = (*env)->GetArrayLength(env, msg);
    jbyte *b = (*env)->GetByteArrayElements(env, msg, NULL);
    int rc = pigeon_pairing_pipe_send(p, (const uint8_t *)b, (size_t)n);
    (*env)->ReleaseByteArrayElements(env, msg, b, JNI_ABORT);
    if (rc != 0) throw_runtime(env, "pairing pipe send failed");
}

JNIEXPORT jbyteArray JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_pairingPipeRecv(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)cls;
    pigeon_pairing_pipe *p = (pigeon_pairing_pipe *)(intptr_t)handle;
    if (!p) { throw_argument(env, "null pairing pipe"); return NULL; }
    uint8_t *buf = malloc(PIGEON_MAX_MSG);
    if (!buf) { throw_runtime(env, "alloc failed"); return NULL; }
    int n = pigeon_pairing_pipe_recv(p, buf, PIGEON_MAX_MSG);
    if (n < 0) {
        free(buf);
        throw_runtime(env, "pairing pipe recv failed");
        return NULL;
    }
    jbyteArray res = bytes_to_jba(env, buf, (size_t)n);
    free(buf);
    return res;
}

JNIEXPORT void JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_pairingPipeFree(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)env; (void)cls;
    pigeon_pairing_pipe *p = (pigeon_pairing_pipe *)(intptr_t)handle;
    if (!p) return;
    // The ngtcp2 vtable's userdata is the transport itself, which is the
    // first member of its native_connection.
    native_connection *c = (native_connection *)p->transport.userdata;
    if (c && c->sessions) c->sessions--;
    free(p);
}

// Kotlin: connectionClose(Long connection): Unit. Refuses while a Session
// borrows the connection so a Kotlin close-order bug cannot dangle it.
JNIEXPORT void JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_connectionClose(
    JNIEnv *env, jclass cls, jlong connHandle)
{
    (void)cls;
    native_connection *c = (native_connection *)(intptr_t)connHandle;
    if (!c) return;
    if (c->sessions) {
        throw_state(env, "close Session before Connection");
        return;
    }
    pigeon_ngtcp2_transport_close(&c->transport);
    free(c);
}

// Kotlin: connectionActivate(Long connection, String deviceId,
//     ByteArray pairingRecord, Array<String>? dgNames, LongArray? dgIds): Long.
// C PairingRecord wire format is exactly 420 bytes: P,G,R,version=1,
// ID[64], relayURL[256], localPrivate[32], localPublic[32], peerPublic[32].
// This runs v1 auth_request/auth_ok (🎯T73.4 replaces it), then builds the
// v2 session, whose record layer derives per-stream keys in C; no
// plaintext arrival marker is sent. Caller must not open a pairing pipe
// on the same connection first.
JNIEXPORT jlong JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_connectionActivate(
    JNIEnv *env, jclass cls, jlong connHandle, jstring deviceId,
    jbyteArray pairingRecord, jobjectArray dgnames, jlongArray dgids)
{
    (void)cls;
    native_connection *c = (native_connection *)(intptr_t)connHandle;
    if (!c || c->transport.role != PIGEON_ROLE_CONNECT || c->sessions ||
        !deviceId || !pairingRecord ||
        (*env)->GetArrayLength(env, pairingRecord) != PIGEON_V1_PAIRING_RECORD_SIZE) {
        throw_argument(env, "activation requires unused CONNECT, deviceId and 420-byte record");
        return 0;
    }
    const char *id = (*env)->GetStringUTFChars(env, deviceId, NULL);
    if (!id) return 0;
    if (!*id) {
        (*env)->ReleaseStringUTFChars(env, deviceId, id);
        throw_argument(env, "empty deviceId");
        return 0;
    }
    pigeon_v1_pairing_record rec = {0};
    jbyte bytes[PIGEON_V1_PAIRING_RECORD_SIZE];
    (*env)->GetByteArrayRegion(env, pairingRecord, 0, sizeof(bytes), bytes);
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ReleaseStringUTFChars(env, deviceId, id);
        return 0;
    }
    if (pigeon_v1_pairing_record_deserialize(&rec, (const uint8_t *)bytes, sizeof(bytes)) < 0 ||
        !memchr(rec.peer_instance_id, 0, sizeof(rec.peer_instance_id)) ||
        strcmp(rec.peer_instance_id, c->transport.instance_id) != 0) {
        (*env)->ReleaseStringUTFChars(env, deviceId, id);
        throw_argument(env, "invalid record or record peer ID differs from connection instance ID");
        return 0;
    }
    pigeon_dgchannel_def chans[PIGEON_MAX_DATAGRAM_CHANNELS] = {0};
    size_t n = 0;
    if (native_datagrams(env, dgnames, dgids, chans, &n) != 0) {
        (*env)->ReleaseStringUTFChars(env, deviceId, id);
        return 0;
    }
    session_holder *s = calloc(1, sizeof(*s));
    if (!s) {
        (*env)->ReleaseStringUTFChars(env, deviceId, id);
        throw_runtime(env, "alloc failed");
        return 0;
    }
    pigeon_stream_handle *primary = pigeon_ngtcp2_transport_primary_handle(&c->transport);
    int rc = primary ? pigeon_connect_on_transport(pigeon_ngtcp2_as_transport(&c->transport),
            primary, c->transport.instance_id, id, &rec,
            n ? chans : NULL, n, &s->session) : -1;
    pigeon_secure_zero(&rec, sizeof(rec));
    if (rc != 0) {
        free(s);
        (*env)->ReleaseStringUTFChars(env, deviceId, id);
        throw_runtime(env, "client activation or session initialization failed");
        return 0;
    }
    (*env)->ReleaseStringUTFChars(env, deviceId, id);
    s->connection = c;
    c->sessions++;
    return (jlong)(intptr_t)s;
}
