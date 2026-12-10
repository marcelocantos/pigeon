// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// JNI shim for the Pigeon C core (protocol v2).
//
// Kotlin does no handshake or AEAD work of its own (🎯T73 decision 6):
// pairing (pigeon/pairing.h), the session handshake (pigeon/connect.h)
// and the record layer (pigeon_session / pigeon_stream /
// pigeon_datagram) all run here, in the C core. Native objects live on
// the C heap behind opaque jlong handles.
//
// Lifetime: the Kotlin wrappers (peer/NativeRef.kt) refcount every
// handle. A free entry point below runs only once no call is in flight
// on the handle and every child (stream, datagram, session of a
// connection) has been freed, so no function here re-checks liveness.
// To unblock a call parked inside a transport before its handle is
// freed, Kotlin calls streamReset (wakes that stream's receiver) or
// connectionShutdown (wakes every call on the connection); neither
// frees memory.
//
// Transports:
//
//   1. The in-process loopback (loopback.h): newLoopbackPair, TEST ONLY.
//   2. A JVM-callback transport: each pigeon_transport vtable entry
//      thunks back into a Kotlin object implementing
//      com.marcelocantos.pigeon.peer.JniQuicTransport.
//      jniTransportSessionPair, TEST ONLY.
//   3. The native ngtcp2 connection (connectionOpen): pairing
//      (pairingInitiatorNew) and the session handshake (sessionConnect)
//      run on its bridged primary stream.
//
// Sessions exist only after a handshake: the test pairs run a real
// in-memory Noise handshake (pigeon_test_session_pair) and
// sessionConnect runs Noise_IKpsk2 against the paired peer. No JNI call
// builds a session from key material.
//
// Hygiene: every array and string argument is null-checked; key
// material copied into native buffers (identity private keys, stored
// records, which hold the pairing secret) is wiped with
// pigeon_secure_zero before returning; bytes that came from a peer or
// from a token (stream names, relay URLs) cross back as byte arrays,
// never through NewStringUTF, whose input must be valid modified UTF-8.
//
// Build: see android/pigeon/build.gradle.kts (desktop JVM tests) and
// android/pigeon/src/main/cpp/CMakeLists.txt (Android ABIs).

#include <jni.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pigeon.h"
#include "loopback.h"
#include "pigeon/ngtcp2_transport.h"

// ----------------------------------------------------------------------------
// JavaVM* cache.
//
// Every JVM-callback transport thunk needs a JNIEnv* on the current
// thread. The JNIEnv* is per-thread, so we cache the process-global
// JavaVM* once and recover the JNIEnv* on each call. The thunks run on
// the JVM thread that called into the JNI surface, so GetEnv succeeds;
// the attach path is kept for robustness.
// ----------------------------------------------------------------------------

static JavaVM *g_jvm = NULL;

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *reserved)
{
    (void)reserved;
    g_jvm = vm;
    return JNI_VERSION_1_6;
}

static JNIEnv *jni_env_for_thread(bool *out_attached)
{
    if (out_attached) *out_attached = false;
    if (!g_jvm) return NULL;
    JNIEnv *env = NULL;
    jint rc = (*g_jvm)->GetEnv(g_jvm, (void **)&env, JNI_VERSION_1_6);
    if (rc == JNI_OK) return env;
    if (rc == JNI_EDETACHED) {
#ifdef __ANDROID__
        // The NDK's jni.h types the out parameter as JNIEnv**; the JDK's as void**.
        if ((*g_jvm)->AttachCurrentThread(g_jvm, &env, NULL) != JNI_OK) {
#else
        if ((*g_jvm)->AttachCurrentThread(g_jvm, (void **)&env, NULL) != JNI_OK) {
#endif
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

static void throw_class(JNIEnv *env, const char *cls_name, const char *msg)
{
    if ((*env)->ExceptionCheck(env)) return; // keep the first exception
    jclass cls = (*env)->FindClass(env, cls_name);
    if (cls) (*env)->ThrowNew(env, cls, msg);
}

static void throw_runtime(JNIEnv *env, const char *msg)
{
    throw_class(env, "java/lang/RuntimeException", msg);
}

static void throw_argument(JNIEnv *env, const char *msg)
{
    throw_class(env, "java/lang/IllegalArgumentException", msg);
}

static void throw_state(JNIEnv *env, const char *msg)
{
    throw_class(env, "java/lang/IllegalStateException", msg);
}

static const char *pigeon_error_name(int rv)
{
    switch (rv) {
    case PIGEON_ERR_EOF:           return "end of stream";
    case PIGEON_ERR_TRUNCATED:     return "stream truncated";
    case PIGEON_ERR_RESET:         return "stream reset";
    case PIGEON_ERR_AUTH:          return "record authentication failed";
    case PIGEON_ERR_PROTOCOL:      return "protocol error";
    case PIGEON_ERR_EXHAUSTED:     return "counter exhausted";
    case PIGEON_ERR_ABORTED:       return "aborted";
    case PIGEON_ERR_NAME:          return "invalid stream name";
    case PIGEON_ERR_TOO_LARGE:     return "message too large";
    case PIGEON_ERR_HANDSHAKE:     return "handshake failed";
    case PIGEON_ERR_SESSION_LOST:  return "session lost";
    case PIGEON_ERR_REJECTED:      return "pairing rejected";
    case PIGEON_ERR_TOKEN_EXPIRED: return "pairing token expired";
    case PIGEON_ERR_TOKEN_USED:    return "pairing token already used";
    case PIGEON_ERR_MALFORMED:     return "malformed token or record";
    case PIGEON_ERR_STATE:         return "call out of order";
    case PIGEON_ERR_UNKNOWN_PEER:  return "no pairing record for the peer";
    case PIGEON_ERR_TIMEOUT:       return "handshake deadline passed";
    default:                       return "failed";
    }
}

// Throws com.marcelocantos.pigeon.PigeonException(message, code), where
// code is the C core's PIGEON_ERR_* value.
static void throw_pigeon(JNIEnv *env, const char *op, int rv)
{
    if ((*env)->ExceptionCheck(env)) return;
    char msg[160];
    snprintf(msg, sizeof(msg), "%s: %s (%d)", op, pigeon_error_name(rv), rv);
    jclass cls = (*env)->FindClass(env, "com/marcelocantos/pigeon/PigeonException");
    if (!cls) return; // NoClassDefFoundError pending
    jmethodID ctor = (*env)->GetMethodID(env, cls, "<init>", "(Ljava/lang/String;I)V");
    if (!ctor) return;
    jstring jmsg = (*env)->NewStringUTF(env, msg); // ASCII, built here
    if (!jmsg) return;
    jobject ex = (*env)->NewObject(env, cls, ctor, jmsg, (jint)rv);
    if (ex) (*env)->Throw(env, (jthrowable)ex);
}

static jbyteArray bytes_to_jba(JNIEnv *env, const uint8_t *buf, size_t len)
{
    jbyteArray arr = (*env)->NewByteArray(env, (jsize)len);
    if (!arr) return NULL; // OutOfMemoryError pending
    if (len > 0) (*env)->SetByteArrayRegion(env, arr, 0, (jsize)len, (const jbyte *)buf);
    return arr;
}

// Copy exactly `want` bytes of arr into out. Throws (and returns -1) for
// a null array or a different length.
static int copy_exact(JNIEnv *env, jbyteArray arr, uint8_t *out, size_t want, const char *what)
{
    if (!arr) { throw_argument(env, what); return -1; }
    if ((*env)->GetArrayLength(env, arr) != (jsize)want) { throw_argument(env, what); return -1; }
    (*env)->GetByteArrayRegion(env, arr, 0, (jsize)want, (jbyte *)out);
    return (*env)->ExceptionCheck(env) ? -1 : 0;
}

// Rebuild the identity key pair from a 32-byte private key. The caller
// wipes *kp.
static int identity_from_jba(JNIEnv *env, jbyteArray priv, pigeon_keypair *kp)
{
    uint8_t raw[sizeof(kp->private_key)];
    if (copy_exact(env, priv, raw, sizeof(raw), "identity private key must be 32 bytes") != 0) {
        pigeon_secure_zero(raw, sizeof(raw)); // a failed copy may have written part of it
        return -1;
    }
    int rv = pigeon_keypair_from_private(kp, raw);
    pigeon_secure_zero(raw, sizeof(raw));
    if (rv != 0) {
        pigeon_secure_zero(kp, sizeof(*kp));
        throw_argument(env, "invalid identity private key");
        return -1;
    }
    return 0;
}

// Build a String[] -> jobjectArray of byte arrays.
static jobjectArray new_byte_arrays(JNIEnv *env, jsize n)
{
    jclass cls = (*env)->FindClass(env, "[B");
    if (!cls) return NULL;
    return (*env)->NewObjectArray(env, n, cls, NULL);
}

static int set_bytes_at(JNIEnv *env, jobjectArray arr, jsize i, const uint8_t *buf, size_t len)
{
    jbyteArray b = bytes_to_jba(env, buf, len);
    if (!b) return -1;
    (*env)->SetObjectArrayElement(env, arr, i, b);
    (*env)->DeleteLocalRef(env, b);
    return (*env)->ExceptionCheck(env) ? -1 : 0;
}

// ----------------------------------------------------------------------------
// Identity keys and instance IDs.
// ----------------------------------------------------------------------------

// Kotlin: keypair(): ByteArray, 32-byte private || 32-byte public.
JNIEXPORT jbyteArray JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_keypair(JNIEnv *env, jclass cls)
{
    (void)cls;
    pigeon_keypair kp;
    if (pigeon_generate_keypair(&kp) != 0) {
        pigeon_secure_zero(&kp, sizeof(kp)); // the generator wipes on failure; so does this path
        throw_runtime(env, "pigeon_generate_keypair failed");
        return NULL;
    }
    uint8_t out[sizeof(kp.private_key) + sizeof(kp.public_key)];
    memcpy(out, kp.private_key, sizeof(kp.private_key));
    memcpy(out + sizeof(kp.private_key), kp.public_key, sizeof(kp.public_key));
    jbyteArray res = bytes_to_jba(env, out, sizeof(out));
    pigeon_secure_zero(&kp, sizeof(kp));
    pigeon_secure_zero(out, sizeof(out));
    return res;
}

// Kotlin: publicKey(privateKey: ByteArray): ByteArray.
JNIEXPORT jbyteArray JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_publicKey(JNIEnv *env, jclass cls, jbyteArray priv)
{
    (void)cls;
    pigeon_keypair kp;
    if (identity_from_jba(env, priv, &kp) != 0) return NULL;
    jbyteArray res = bytes_to_jba(env, kp.public_key, sizeof(kp.public_key));
    pigeon_secure_zero(&kp, sizeof(kp));
    return res;
}

// Kotlin: instanceId(publicKey: ByteArray): String. The ID is computed
// here (base64url ASCII), so NewStringUTF is safe.
JNIEXPORT jstring JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_instanceId(JNIEnv *env, jclass cls, jbyteArray pub)
{
    (void)cls;
    uint8_t public_key[PIGEON_NOISE_KEY_LEN];
    if (copy_exact(env, pub, public_key, sizeof(public_key), "public key must be 32 bytes") != 0) return NULL;
    char id[PIGEON_INSTANCE_ID_LEN + 1];
    if (pigeon_instance_id_from_public_key(public_key, id, sizeof(id)) != 0) {
        throw_runtime(env, "pigeon_instance_id_from_public_key failed");
        return NULL;
    }
    return (*env)->NewStringUTF(env, id);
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

// ----------------------------------------------------------------------------
// Session holders.
// ----------------------------------------------------------------------------

// The two loopback endpoints are shared by both sessions of a test pair
// (refcounted); the last sessionFree releases them.
typedef struct loopback_pair {
    pigeon_loopback_endpoint *a;
    pigeon_loopback_endpoint *b;
    int ref_count;  // sessions that reference this pair (0..2)
} loopback_pair;

typedef struct jni_transport_udata jni_transport_udata;
static void jni_transport_udata_free(jni_transport_udata *u);

typedef struct native_connection {
    pigeon_ngtcp2_transport transport;
    unsigned int sessions; // connectionClose refuses while a session or ceremony borrows the transport
} native_connection;

typedef struct session_holder {
    pigeon_session *session;           // owned
    loopback_pair  *pair;              // test loopback pair, shared with the peer holder, or NULL
    jni_transport_udata *jni_transport;// JVM-callback bridge, owned, or NULL
    native_connection *connection;     // borrowed; sessionFree does not close the transport
} session_holder;

static jlongArray new_long_array_pair(JNIEnv *env, jlong a, jlong b)
{
    jlongArray arr = (*env)->NewLongArray(env, 2);
    if (!arr) return NULL;
    jlong vals[2] = { a, b };
    (*env)->SetLongArrayRegion(env, arr, 0, 2, vals);
    return arr;
}

// Reads the (names, ids) datagram declaration into chans. Names are
// 1..PIGEON_MAX_NAME_LEN-1 bytes and ids positive. Returns -1 with an
// exception pending on a malformed declaration.
static int jni_datagrams(JNIEnv *env, jobjectArray dgnames, jlongArray dgids,
                         pigeon_dgchannel_def chans[PIGEON_MAX_DATAGRAM_CHANNELS],
                         size_t *out_n)
{
    *out_n = 0;
    if ((dgnames == NULL) != (dgids == NULL)) {
        throw_argument(env, "datagram names and ids must both be null or both supplied");
        return -1;
    }
    if (!dgnames) return 0;
    jsize count = (*env)->GetArrayLength(env, dgnames);
    if (count > PIGEON_MAX_DATAGRAM_CHANNELS || (*env)->GetArrayLength(env, dgids) != count) {
        throw_argument(env, "invalid datagram channel count");
        return -1;
    }
    jlong *ids = (*env)->GetLongArrayElements(env, dgids, NULL);
    if (!ids) return -1; // OutOfMemoryError pending
    int rv = 0;
    for (jsize i = 0; i < count && rv == 0; i++) {
        jstring name = (jstring)(*env)->GetObjectArrayElement(env, dgnames, i);
        if (!name) {
            throw_argument(env, "null datagram name");
            rv = -1;
            break;
        }
        const char *str = (*env)->GetStringUTFChars(env, name, NULL);
        if (!str) {
            rv = -1;
        } else {
            size_t len = strlen(str);
            if (len == 0 || len >= PIGEON_MAX_NAME_LEN || ids[i] <= 0) {
                throw_argument(env, "invalid datagram name or id");
                rv = -1;
            } else {
                memset(&chans[i], 0, sizeof(chans[i]));
                memcpy(chans[i].name, str, len);
                chans[i].channel_id = (uint64_t)ids[i];
            }
            (*env)->ReleaseStringUTFChars(env, name, str);
        }
        (*env)->DeleteLocalRef(env, name);
    }
    (*env)->ReleaseLongArrayElements(env, dgids, ids, JNI_ABORT);
    if (rv == 0) *out_n = (size_t)count;
    return rv;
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
// TEST ONLY. The loopback transport never blocks and is not thread-safe.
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
    jlongArray res = new_long_array_pair(env, (jlong)(intptr_t)ha, (jlong)(intptr_t)hb);
    if (!res) {
        pigeon_session_free(ha->session);
        pigeon_session_free(hb->session);
        pigeon_loopback_free(lp->a); pigeon_loopback_free(lp->b);
        free(ha); free(hb); free(lp);
    }
    return res;
}

// Kotlin: sessionClose(session). Graceful end (section 13): a close
// record on the primary stream, then FIN. A send-side call: safe while
// other calls are in flight. Does not free.
JNIEXPORT void JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_sessionClose(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)cls;
    session_holder *h = (session_holder *)(intptr_t)handle;
    if (!h) { throw_argument(env, "null session"); return; }
    int rv = pigeon_session_close(h->session);
    if (rv != PIGEON_OK) throw_pigeon(env, "session close", rv);
}

// Kotlin: sessionAwaitClose(session). Reads the primary stream until the
// peer's verified close record (returns), the end of the stream or the
// connection without one (PIGEON_ERR_SESSION_LOST), or a record the
// primary stream may not carry (the core aborts the session). Blocks on
// the transport: Kotlin runs it on a watcher thread from the session's
// start, so a stray primary record aborts the session when it arrives,
// not at close (section 11.4); connectionShutdown wakes it. At most one
// runs at a time.
JNIEXPORT void JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_sessionAwaitClose(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)cls;
    session_holder *h = (session_holder *)(intptr_t)handle;
    if (!h) { throw_argument(env, "null session"); return; }
    int rv = pigeon_session_await_close(h->session);
    if (rv != PIGEON_OK) throw_pigeon(env, "session await close", rv);
}

// Kotlin: sessionFree(session). Kotlin calls it only once no call is in
// flight on the session and its streams and datagrams are freed.
JNIEXPORT void JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_sessionFree(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)env; (void)cls;
    session_holder *h = (session_holder *)(intptr_t)handle;
    if (!h) return;
    pigeon_session_free(h->session);
    h->session = NULL;
    if (h->connection && h->connection->sessions) h->connection->sessions--;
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

// Kotlin: sessionPeerInstanceId(session): String. Computed by the core
// from the peer's authenticated static key (base64url ASCII).
JNIEXPORT jstring JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_sessionPeerInstanceId(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)cls;
    session_holder *h = (session_holder *)(intptr_t)handle;
    if (!h) { throw_argument(env, "null session"); return NULL; }
    const char *id = pigeon_session_peer_instance_id(h->session);
    return (*env)->NewStringUTF(env, id ? id : "");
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
    if (!h) { throw_argument(env, "null session"); return 0; }
    if (!jname) { throw_argument(env, "null stream name"); return 0; }
    const char *name = (*env)->GetStringUTFChars(env, jname, NULL);
    if (!name) return 0; // OutOfMemoryError pending
    pigeon_stream *s = NULL;
    int rc = pigeon_session_open_stream(h->session, name, &s);
    (*env)->ReleaseStringUTFChars(env, jname, name);
    if (rc != PIGEON_OK) {
        throw_pigeon(env, "open stream", rc);
        return 0;
    }
    return (jlong)(intptr_t)s;
}

// Kotlin: sessionAcceptStream(session, nameOut: Array<ByteArray?>): Long.
// Accept the next peer-opened stream, whatever its name (the name is in
// its sealed open record). Returns 0 with no exception when the
// transport has no stream to accept; throws if the session aborted.
// nameOut[0] receives the stream name as UTF-8 bytes: the name came
// from the peer, so it does not go through NewStringUTF.
JNIEXPORT jlong JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_sessionAcceptStream(
    JNIEnv *env, jclass cls, jlong sessionHandle, jobjectArray nameOut)
{
    (void)cls;
    session_holder *h = (session_holder *)(intptr_t)sessionHandle;
    if (!h) { throw_argument(env, "null session"); return 0; }
    if (!nameOut || (*env)->GetArrayLength(env, nameOut) < 1) {
        throw_argument(env, "nameOut must have one slot");
        return 0;
    }
    pigeon_stream *ps = NULL;
    int rc = pigeon_session_accept_next_stream(h->session, &ps);
    if (rc == PIGEON_ERR) return 0;
    if (rc != PIGEON_OK) {
        throw_pigeon(env, "accept stream", rc);
        return 0;
    }
    const char *name = pigeon_stream_name(ps);
    if (set_bytes_at(env, nameOut, 0, (const uint8_t *)name, strlen(name)) != 0) {
        pigeon_stream_reset(ps);
        pigeon_stream_free(ps);
        return 0;
    }
    return (jlong)(intptr_t)ps;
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
    if (!s) { throw_argument(env, "null stream"); return; }
    if (!msg) { throw_argument(env, "null message"); return; }
    jsize n = (*env)->GetArrayLength(env, msg);
    jbyte *p = (*env)->GetByteArrayElements(env, msg, NULL);
    if (!p) return; // OutOfMemoryError pending
    int rc = pigeon_stream_send(s, (const uint8_t *)p, (size_t)n);
    (*env)->ReleaseByteArrayElements(env, msg, p, JNI_ABORT);
    if (rc != PIGEON_OK) throw_pigeon(env, "stream send", rc);
}

JNIEXPORT jbyteArray JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_streamRecv(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)cls;
    pigeon_stream *s = (pigeon_stream *)(intptr_t)handle;
    if (!s) { throw_argument(env, "null stream"); return NULL; }
    uint8_t *buf = malloc(PIGEON_MAX_MSG);
    if (!buf) { throw_runtime(env, "alloc failed"); return NULL; }
    int n = pigeon_stream_recv(s, buf, PIGEON_MAX_MSG);
    if (n < 0) {
        pigeon_secure_zero(buf, PIGEON_MAX_MSG);
        free(buf);
        throw_pigeon(env, "stream recv", n);
        return NULL;
    }
    jbyteArray res = bytes_to_jba(env, buf, (size_t)n);
    pigeon_secure_zero(buf, (size_t)n);
    free(buf);
    return res;
}

// Kotlin: streamClose(stream). Graceful: a close record, then FIN.
JNIEXPORT void JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_streamClose(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)cls;
    pigeon_stream *s = (pigeon_stream *)(intptr_t)handle;
    if (!s) { throw_argument(env, "null stream"); return; }
    int rc = pigeon_stream_close(s);
    if (rc != PIGEON_OK) throw_pigeon(env, "stream close", rc);
}

// Kotlin: streamReset(stream). Abort the stream (RESET_STREAM): wakes a
// receiver parked in the transport on this stream, which then returns
// PIGEON_ERR_RESET. Does not take the stream's receive lock, so it is
// safe while a recv is in flight. Does not free.
JNIEXPORT void JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_streamReset(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)env; (void)cls;
    pigeon_stream *s = (pigeon_stream *)(intptr_t)handle;
    if (s) (void)pigeon_stream_reset(s); // best effort: the transport may already be gone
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
    if (!h) { throw_argument(env, "null session"); return 0; }
    if (!jname) { throw_argument(env, "null datagram name"); return 0; }
    const char *name = (*env)->GetStringUTFChars(env, jname, NULL);
    if (!name) return 0; // OutOfMemoryError pending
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
        throw_argument(env, "datagram channel not declared on this session");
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
    if (!d) { throw_argument(env, "null datagram"); return; }
    if (!payload) { throw_argument(env, "null payload"); return; }
    jsize n = (*env)->GetArrayLength(env, payload);
    jbyte *p = (*env)->GetByteArrayElements(env, payload, NULL);
    if (!p) return; // OutOfMemoryError pending
    int rc = pigeon_datagram_send(d, (const uint8_t *)p, (size_t)n);
    (*env)->ReleaseByteArrayElements(env, payload, p, JNI_ABORT);
    if (rc != PIGEON_OK) throw_pigeon(env, "datagram send", rc);
}

JNIEXPORT jbyteArray JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_datagramRecv(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)cls;
    pigeon_datagram *d = (pigeon_datagram *)(intptr_t)handle;
    if (!d) { throw_argument(env, "null datagram"); return NULL; }
    uint8_t *buf = malloc(PIGEON_MAX_MSG);
    if (!buf) { throw_runtime(env, "alloc failed"); return NULL; }
    pigeon_datagram_part part;
    int n = pigeon_datagram_recv(d, buf, PIGEON_MAX_MSG, &part);
    if (n < 0) {
        pigeon_secure_zero(buf, PIGEON_MAX_MSG);
        free(buf);
        throw_pigeon(env, "datagram recv", n);
        return NULL;
    }
    // Part metadata (msg_id/index/total) is not exposed through JNI: each
    // part's payload is returned; multi-part messages surface as multiple
    // recv calls (🎯T59).
    jbyteArray res = bytes_to_jba(env, buf, (size_t)n);
    pigeon_secure_zero(buf, (size_t)n);
    free(buf);
    return res;
}

// ----------------------------------------------------------------------------
// JVM-callback transport.
//
// A pigeon_transport whose vtable entries thunk through JNI back into a
// Kotlin object that implements com.marcelocantos.pigeon.peer.JniQuicTransport.
// The C core does all AEAD and framing; the Kotlin object moves bytes.
//
// One heap-allocated jni_transport_udata per session, holding a global
// ref to the Kotlin transport and the cached jmethodIDs.
// ----------------------------------------------------------------------------

struct jni_transport_udata {
    jobject  obj;                // global ref; NULL after free
    jmethodID m_open_stream;     // ()J
    jmethodID m_accept_stream;   // ()J
    jmethodID m_send_on_stream;  // (J[B)V
    jmethodID m_recv_on_stream;  // (J)[B
    jmethodID m_close_stream;    // (J)V
    jmethodID m_reset_stream;    // (J)V
    jmethodID m_send_datagram;   // ([B)V
    jmethodID m_recv_datagram;   // ()[B
};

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

// A transport callback that threw: clear the exception (the C core must
// not re-enter Java with one pending) and return -1. The C core reports
// the failure at the API boundary as a PigeonException.
static int jni_clear_pending(JNIEnv *env)
{
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        return -1;
    }
    return 0;
}

static int jni_tr_open_stream(void *ud, pigeon_stream_handle **out)
{
    jni_transport_udata *u = (jni_transport_udata *)ud;
    bool attached = false;
    JNIEnv *env = jni_env_for_thread(&attached);
    if (!env || !u || !u->obj) return -1;
    jlong h = (*env)->CallLongMethod(env, u->obj, u->m_open_stream);
    int rc = jni_clear_pending(env);
    jni_env_release(attached);
    if (rc != 0 || h == 0) return -1;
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
    if (rc != 0 || h == 0) return -1;
    *out = (pigeon_stream_handle *)(intptr_t)h;
    return 0;
}

static int jni_tr_send_bytes(jni_transport_udata *u, jmethodID m, bool with_handle,
                             pigeon_stream_handle *h, const uint8_t *data, size_t len)
{
    bool attached = false;
    JNIEnv *env = jni_env_for_thread(&attached);
    if (!env || !u || !u->obj) return -1;
    jbyteArray arr = bytes_to_jba(env, data, len);
    if (!arr) { jni_clear_pending(env); jni_env_release(attached); return -1; }
    if (with_handle) {
        (*env)->CallVoidMethod(env, u->obj, m, (jlong)(intptr_t)h, arr);
    } else {
        (*env)->CallVoidMethod(env, u->obj, m, arr);
    }
    int rc = jni_clear_pending(env);
    (*env)->DeleteLocalRef(env, arr);
    jni_env_release(attached);
    return rc;
}

static int jni_tr_send_on_stream(void *ud, pigeon_stream_handle *h,
                                 const uint8_t *data, size_t len)
{
    jni_transport_udata *u = (jni_transport_udata *)ud;
    return jni_tr_send_bytes(u, u ? u->m_send_on_stream : NULL, true, h, data, len);
}

static int jni_tr_send_datagram(void *ud, const uint8_t *data, size_t len)
{
    jni_transport_udata *u = (jni_transport_udata *)ud;
    return jni_tr_send_bytes(u, u ? u->m_send_datagram : NULL, false, NULL, data, len);
}

// Copy a returned byte array into buf. -1 for a throw, null or an
// oversized result.
static int jni_tr_take_bytes(JNIEnv *env, jobject jres, uint8_t *buf, size_t buf_len, size_t *out_len)
{
    if (jni_clear_pending(env) != 0) {
        if (jres) (*env)->DeleteLocalRef(env, jres);
        return -1;
    }
    if (!jres) return -1;
    jsize n = (*env)->GetArrayLength(env, (jbyteArray)jres);
    int rc = -1;
    if ((size_t)n <= buf_len) {
        if (n > 0) (*env)->GetByteArrayRegion(env, (jbyteArray)jres, 0, n, (jbyte *)buf);
        *out_len = (size_t)n;
        rc = jni_clear_pending(env);
    }
    (*env)->DeleteLocalRef(env, jres);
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
    int rc = jni_tr_take_bytes(env, jres, buf, buf_len, out_len);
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
    int rc = jni_tr_take_bytes(env, jres, buf, buf_len, out_len);
    jni_env_release(attached);
    return rc;
}

static int jni_tr_handle_call(void *ud, pigeon_stream_handle *h, bool reset)
{
    jni_transport_udata *u = (jni_transport_udata *)ud;
    bool attached = false;
    JNIEnv *env = jni_env_for_thread(&attached);
    if (!env || !u || !u->obj) return -1;
    (*env)->CallVoidMethod(env, u->obj, reset ? u->m_reset_stream : u->m_close_stream,
                           (jlong)(intptr_t)h);
    int rc = jni_clear_pending(env);
    jni_env_release(attached);
    return rc;
}

static int jni_tr_close_stream(void *ud, pigeon_stream_handle *h)
{
    return jni_tr_handle_call(ud, h, false);
}

static int jni_tr_reset_stream(void *ud, pigeon_stream_handle *h)
{
    return jni_tr_handle_call(ud, h, true);
}

// Build a jni_transport_udata around a Kotlin JniQuicTransport. Returns
// NULL with an exception pending on failure.
static jni_transport_udata *jni_transport_udata_new(JNIEnv *env, jobject transport)
{
    jclass cls = (*env)->GetObjectClass(env, transport);
    if (!cls) { throw_runtime(env, "GetObjectClass(transport) failed"); return NULL; }

    jni_transport_udata *u = calloc(1, sizeof(*u));
    if (!u) { throw_runtime(env, "alloc failed"); return NULL; }

    u->m_open_stream    = (*env)->GetMethodID(env, cls, "openStream",    "()J");
    if (u->m_open_stream)    u->m_accept_stream  = (*env)->GetMethodID(env, cls, "acceptStream",  "()J");
    if (u->m_accept_stream)  u->m_send_on_stream = (*env)->GetMethodID(env, cls, "sendOnStream",  "(J[B)V");
    if (u->m_send_on_stream) u->m_recv_on_stream = (*env)->GetMethodID(env, cls, "recvOnStream",  "(J)[B");
    if (u->m_recv_on_stream) u->m_close_stream   = (*env)->GetMethodID(env, cls, "closeStream",   "(J)V");
    if (u->m_close_stream)   u->m_reset_stream   = (*env)->GetMethodID(env, cls, "resetStream",   "(J)V");
    if (u->m_reset_stream)   u->m_send_datagram  = (*env)->GetMethodID(env, cls, "sendDatagram",  "([B)V");
    if (u->m_send_datagram)  u->m_recv_datagram  = (*env)->GetMethodID(env, cls, "recvDatagram",  "()[B");
    if (!u->m_recv_datagram) {
        free(u);
        throw_runtime(env, "JniQuicTransport method lookup failed"); // keeps NoSuchMethodError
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
    t->reset_stream    = jni_tr_reset_stream;
    t->send_datagram   = jni_tr_send_datagram;
    t->recv_datagram   = jni_tr_recv_datagram;
}

// Kotlin: jniTransportSessionPair(initiator, responder, dgNames, dgIds):
// LongArray. TEST ONLY: runs the in-memory Noise session handshake over
// two connected JVM-callback transports and returns both sessions. Each
// session owns its JNI transport bridge; sessionFree releases it. The
// transports' own lifetimes stay with the application.
JNIEXPORT jlongArray JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_jniTransportSessionPair(
    JNIEnv *env, jclass cls,
    jobject initiator, jobject responder,
    jobjectArray dgnames, jlongArray dgids)
{
    (void)cls;
    if (!initiator || !responder) { throw_argument(env, "null transport"); return NULL; }
    pigeon_dgchannel_def chans[PIGEON_MAX_DATAGRAM_CHANNELS];
    size_t nchans = 0;
    if (jni_datagrams(env, dgnames, dgids, chans, &nchans) != 0) return NULL;

    jni_transport_udata *ui = jni_transport_udata_new(env, initiator);
    if (!ui) return NULL;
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
        throw_runtime(env, "in-memory session handshake failed");
        return NULL;
    }
    hi->jni_transport = ui;
    hr->jni_transport = ur;
    jlongArray res = new_long_array_pair(env, (jlong)(intptr_t)hi, (jlong)(intptr_t)hr);
    if (!res) {
        pigeon_session_free(hi->session);
        pigeon_session_free(hr->session);
        jni_transport_udata_free(ui);
        jni_transport_udata_free(ur);
        free(hi); free(hr);
    }
    return res;
}

// ----------------------------------------------------------------------------
// Native ngtcp2 connection. A connection owns the QUIC socket and TLS; a
// pairing ceremony or a session borrows it. Kotlin frees streams and
// datagrams, then the session (or ceremony), then the connection.
// ----------------------------------------------------------------------------

// Kotlin: connectionOpen(String host, String port, String instanceId,
//     int role, String? token, boolean insecureSkipVerify,
//     String? caCertFile, String? caCertPem, int timeoutMs,
//     ByteArray? identityPrivateKey, ByteArray? listenCapability): Long.
// The relay's certificate is verified (🎯T72.2) against caCertFile /
// caCertPem when either is given, else the platform's roots;
// insecureSkipVerify=true is the explicit development opt-out.
//
// Ownership proof (🎯T73.10): REGISTER with a non-empty instanceId and
// LISTEN on a key-derived ID need identityPrivateKey, the 32-byte X25519
// private key the ID derives from. LISTEN on a relay-assigned ID passes
// the 32-byte listenCapability from that ID's register ack instead.
// Both must be null for CONNECT.
JNIEXPORT jlong JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_connectionOpen(
    JNIEnv *env, jclass cls, jstring host, jstring port, jstring instanceId,
    jint role, jstring token, jboolean insecureSkipVerify, jstring caCertFile,
    jstring caCertPem, jint timeoutMs, jbyteArray identityPrivateKey,
    jbyteArray listenCapability)
{
    (void)cls;
    if (!host || !port || !instanceId || role < PIGEON_ROLE_CONNECT ||
        role > PIGEON_ROLE_LISTEN || timeoutMs < 0) {
        throw_argument(env, "invalid connection configuration");
        return 0;
    }
    if (role == PIGEON_ROLE_CONNECT && (identityPrivateKey || listenCapability)) {
        throw_argument(env, "CONNECT takes no identity or listen capability");
        return 0;
    }
    pigeon_keypair identity;
    memset(&identity, 0, sizeof(identity));
    bool have_identity = false;
    if (identityPrivateKey) {
        if (identity_from_jba(env, identityPrivateKey, &identity) != 0) {
            pigeon_secure_zero(&identity, sizeof(identity)); // identity_from_jba wipes on failure too
            return 0;
        }
        have_identity = true;
    }
    uint8_t capability[PIGEON_LISTEN_CAPABILITY_LEN];
    memset(capability, 0, sizeof(capability));
    if (listenCapability &&
        copy_exact(env, listenCapability, capability, sizeof(capability),
                   "listenCapability must be 32 bytes") != 0) {
        pigeon_secure_zero(&identity, sizeof(identity));
        pigeon_secure_zero(capability, sizeof(capability));
        return 0;
    }
    const char *h = (*env)->GetStringUTFChars(env, host, NULL);
    const char *p = h ? (*env)->GetStringUTFChars(env, port, NULL) : NULL;
    const char *id = p ? (*env)->GetStringUTFChars(env, instanceId, NULL) : NULL;
    const char *tok = (id && token) ? (*env)->GetStringUTFChars(env, token, NULL) : NULL;
    const char *ca = (id && caCertFile) ? (*env)->GetStringUTFChars(env, caCertFile, NULL) : NULL;
    const char *pem = (id && caCertPem) ? (*env)->GetStringUTFChars(env, caCertPem, NULL) : NULL;
    jlong result = 0;
    if (!h || !p || !id || (token && !tok) || (caCertFile && !ca) || (caCertPem && !pem)) goto done; // OOM pending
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
        .tls = {
            .ca_file = ca, .ca_pem = pem,
            .insecure_skip_verify = insecureSkipVerify == JNI_TRUE,
        },
        .timeout_ms = timeoutMs,
        .identity = have_identity ? &identity : NULL,
        .listen_capability = listenCapability ? capability : NULL,
    };
    if (pigeon_ngtcp2_transport_init(&c->transport, &cfg) != 0) {
        // init cleans up its own partial state on error. last_error is
        // written by the transport from fixed ASCII strings.
        throw_runtime(env, c->transport.last_error[0] ? c->transport.last_error : "ngtcp2 connection failed");
        free(c);
        goto done;
    }
    result = (jlong)(intptr_t)c;
done:
    pigeon_secure_zero(&identity, sizeof(identity));
    pigeon_secure_zero(capability, sizeof(capability));
    if (pem) (*env)->ReleaseStringUTFChars(env, caCertPem, pem);
    if (ca) (*env)->ReleaseStringUTFChars(env, caCertFile, ca);
    if (tok) (*env)->ReleaseStringUTFChars(env, token, tok);
    if (id) (*env)->ReleaseStringUTFChars(env, instanceId, id);
    if (p) (*env)->ReleaseStringUTFChars(env, port, p);
    if (h) (*env)->ReleaseStringUTFChars(env, host, h);
    return result;
}

// Kotlin: connectionShutdown(connection). Close the QUIC connection but
// keep its memory: every transport call parked on it (a stream recv, a
// datagram recv, an accept, a handshake read) wakes within one poll
// interval and fails, and every later call fails at once. Kotlin uses
// it to unblock in-flight calls before it frees anything, and as the
// handshake deadline. Idempotent.
JNIEXPORT void JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_connectionShutdown(
    JNIEnv *env, jclass cls, jlong connHandle)
{
    (void)env; (void)cls;
    native_connection *c = (native_connection *)(intptr_t)connHandle;
    if (c) pigeon_ngtcp2_transport_close(&c->transport);
}

// Kotlin: connectionClose(connection). Shuts the connection down and
// frees it. Refuses while a session or ceremony borrows it, so a close
// order bug cannot dangle it.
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
    pigeon_secure_zero(c, sizeof(*c)); // the transport struct held the relay token and capability
    free(c);
}

static pigeon_stream_handle *connection_primary(JNIEnv *env, native_connection *c)
{
    if (!c || c->transport.role != PIGEON_ROLE_CONNECT) {
        throw_argument(env, "needs a CONNECT connection");
        return NULL;
    }
    if (c->sessions) {
        throw_state(env, "connection already has a session or ceremony");
        return NULL;
    }
    pigeon_stream_handle *primary = pigeon_ngtcp2_transport_primary_handle(&c->transport);
    if (!primary) throw_runtime(env, "ngtcp2 primary stream unavailable");
    return primary;
}

// ----------------------------------------------------------------------------
// Protocol v2 pairing, initiator side (pigeon/pairing.h).
// ----------------------------------------------------------------------------

// Kotlin: tokenDecode(text: ByteArray): Long. The base64url-nopad text a
// QR code carries, as ASCII bytes. Free with tokenFree.
JNIEXPORT jlong JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_tokenDecode(
    JNIEnv *env, jclass cls, jbyteArray text)
{
    (void)cls;
    if (!text) { throw_argument(env, "null token"); return 0; }
    jsize n = (*env)->GetArrayLength(env, text);
    if (n <= 0 || n >= PIGEON_PAIRING_TOKEN_TEXT_CAP) {
        throw_pigeon(env, "decode token", PIGEON_ERR_MALFORMED);
        return 0;
    }
    char buf[PIGEON_PAIRING_TOKEN_TEXT_CAP];
    (*env)->GetByteArrayRegion(env, text, 0, n, (jbyte *)buf);
    buf[n] = '\0';
    pigeon_pairing_token *t = NULL;
    int rv = pigeon_pairing_token_decode_text(buf, (size_t)n, &t);
    pigeon_secure_zero(buf, sizeof(buf)); // the text carries the psk
    if (rv != PIGEON_OK) {
        throw_pigeon(env, "decode token", rv);
        return 0;
    }
    return (jlong)(intptr_t)t;
}

// Kotlin: tokenFree(token). Wipes the psk.
JNIEXPORT void JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_tokenFree(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)env; (void)cls;
    pigeon_pairing_token_free((pigeon_pairing_token *)(intptr_t)handle);
}

// Kotlin: tokenExpiry(token): Long, seconds since the Unix epoch.
JNIEXPORT jlong JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_tokenExpiry(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)cls;
    pigeon_pairing_token *t = (pigeon_pairing_token *)(intptr_t)handle;
    if (!t) { throw_argument(env, "null token"); return 0; }
    uint64_t e = pigeon_pairing_token_expiry(t);
    return e > (uint64_t)INT64_MAX ? (jlong)INT64_MAX : (jlong)e;
}

// Kotlin: tokenRoute(token): Array<ByteArray> = [relay instance ID,
// relay URL]. Bytes from the token: Kotlin decodes them strictly.
JNIEXPORT jobjectArray JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_tokenRoute(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)cls;
    pigeon_pairing_token *t = (pigeon_pairing_token *)(intptr_t)handle;
    if (!t) { throw_argument(env, "null token"); return NULL; }
    const char *id = pigeon_pairing_token_relay_instance_id(t);
    const char *url = pigeon_pairing_token_relay_url(t);
    jobjectArray out = new_byte_arrays(env, 2);
    if (!out) return NULL;
    if (set_bytes_at(env, out, 0, (const uint8_t *)id, strlen(id)) != 0 ||
        set_bytes_at(env, out, 1, (const uint8_t *)url, strlen(url)) != 0) {
        return NULL;
    }
    return out;
}

typedef struct pairing_holder {
    pigeon_pairing *pairing;
    // The identity key pair the static key's DH reads; it must outlive
    // the handshake steps (pigeon_pairing_args). Wiped once they return,
    // and at free.
    pigeon_keypair identity;
    native_connection *connection; // borrowed
} pairing_holder;

static void pairing_holder_free(pairing_holder *ph)
{
    if (!ph) return;
    pigeon_pairing_free(ph->pairing);
    if (ph->connection && ph->connection->sessions) ph->connection->sessions--;
    pigeon_secure_zero(ph, sizeof(*ph));
    free(ph);
}

// Kotlin: pairingInitiatorNew(connection, token, identityPrivateKey):
// Long. Binds a pairing ceremony (initiator) to a CONNECT connection's
// bridged primary stream. Fails with PIGEON_ERR_TOKEN_EXPIRED or _USED
// before any I/O. The token must outlive the ceremony. Free with
// pairingFree before connectionClose.
JNIEXPORT jlong JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_pairingInitiatorNew(
    JNIEnv *env, jclass cls, jlong connHandle, jlong tokenHandle, jbyteArray identityPrivateKey)
{
    (void)cls;
    native_connection *c = (native_connection *)(intptr_t)connHandle;
    pigeon_pairing_token *t = (pigeon_pairing_token *)(intptr_t)tokenHandle;
    if (!t) { throw_argument(env, "null token"); return 0; }
    pigeon_stream_handle *primary = connection_primary(env, c);
    if (!primary) return 0;
    pairing_holder *ph = calloc(1, sizeof(*ph));
    if (!ph) { throw_runtime(env, "alloc failed"); return 0; }
    if (identity_from_jba(env, identityPrivateKey, &ph->identity) != 0) {
        pairing_holder_free(ph);
        return 0;
    }
    pigeon_noise_static_key sk;
    pigeon_noise_static_key_from_keypair(&sk, &ph->identity);
    pigeon_pairing_args args = {
        .token = t,
        .identity = &sk,
        .transport = pigeon_ngtcp2_as_transport(&c->transport),
        .primary = primary,
        // The relay's admission challenge (docs/protocol-v2.md section 5.5).
        .challenge = pigeon_ngtcp2_transport_admit_challenge(&c->transport),
    };
    int rv = pigeon_pairing_initiator_new(&args, &ph->pairing);
    pigeon_secure_zero(&sk, sizeof(sk));
    if (rv != PIGEON_OK) {
        pairing_holder_free(ph);
        throw_pigeon(env, "pairing", rv);
        return 0;
    }
    ph->connection = c;
    c->sessions++;
    return (jlong)(intptr_t)ph;
}

// Kotlin: pairingHandshake(ceremony). Message 1, message 2 and the
// confirm record. The code exists afterwards. Blocks on the transport;
// Kotlin bounds it with connectionShutdown at the deadline.
JNIEXPORT void JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_pairingHandshake(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)cls;
    pairing_holder *ph = (pairing_holder *)(intptr_t)handle;
    if (!ph) { throw_argument(env, "null ceremony"); return; }
    int rv = pigeon_pairing_handshake(ph->pairing);
    // No DH after the handshake steps: drop the private key now.
    pigeon_secure_zero(&ph->identity, sizeof(ph->identity));
    if (rv != PIGEON_OK) throw_pigeon(env, "pairing handshake", rv);
}

// Kotlin: pairingCode(ceremony): String. The 6-digit code; computed
// here, so NewStringUTF is safe.
JNIEXPORT jstring JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_pairingCode(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)cls;
    pairing_holder *ph = (pairing_holder *)(intptr_t)handle;
    if (!ph) { throw_argument(env, "null ceremony"); return NULL; }
    char code[PIGEON_PAIRING_CODE_LEN + 1];
    int rv = pigeon_pairing_code(ph->pairing, code);
    if (rv != PIGEON_OK) {
        throw_pigeon(env, "pairing code", rv);
        return NULL;
    }
    return (*env)->NewStringUTF(env, code);
}

// Kotlin: pairingFinish(ceremony, accept): ByteArray. Sends this side's
// verdict, reads the peer's, exchanges close records and ends the
// primary stream. Returns the encoded "PGR" v2 record when both sides
// accepted; throws PigeonException(PIGEON_ERR_REJECTED) when either
// rejected (nothing to store).
JNIEXPORT jbyteArray JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_pairingFinish(
    JNIEnv *env, jclass cls, jlong handle, jboolean accept)
{
    (void)cls;
    pairing_holder *ph = (pairing_holder *)(intptr_t)handle;
    if (!ph) { throw_argument(env, "null ceremony"); return NULL; }
    pigeon_pairing_record rec;
    memset(&rec, 0, sizeof(rec));
    int rv = pigeon_pairing_finish(ph->pairing, accept == JNI_TRUE, &rec);
    if (rv != PIGEON_OK) {
        pigeon_pairing_record_wipe(&rec);
        throw_pigeon(env, "pairing finish", rv);
        return NULL;
    }
    uint8_t enc[PIGEON_PAIRING_RECORD_MAX_LEN];
    size_t n = 0;
    rv = pigeon_pairing_record_encode(&rec, enc, sizeof(enc), &n);
    pigeon_pairing_record_wipe(&rec);
    jbyteArray res = NULL;
    if (rv != PIGEON_OK) {
        throw_pigeon(env, "pairing record encode", rv);
    } else {
        res = bytes_to_jba(env, enc, n);
    }
    pigeon_secure_zero(enc, sizeof(enc));
    return res;
}

// Kotlin: pairingFree(ceremony). Wipes every key. Does not close the
// connection.
JNIEXPORT void JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_pairingFree(
    JNIEnv *env, jclass cls, jlong handle)
{
    (void)env; (void)cls;
    pairing_holder_free((pairing_holder *)(intptr_t)handle);
}

// ----------------------------------------------------------------------------
// Stored pairing record (section 9).
// ----------------------------------------------------------------------------

// Copy a record's bytes into a native buffer, which the caller wipes.
static int record_from_jba(JNIEnv *env, jbyteArray record, uint8_t buf[PIGEON_PAIRING_RECORD_MAX_LEN],
                           size_t *out_len)
{
    if (!record) { throw_argument(env, "null pairing record"); return -1; }
    jsize n = (*env)->GetArrayLength(env, record);
    if (n < PIGEON_PAIRING_RECORD_MIN_LEN || n > PIGEON_PAIRING_RECORD_MAX_LEN) {
        throw_pigeon(env, "pairing record", PIGEON_ERR_MALFORMED);
        return -1;
    }
    (*env)->GetByteArrayRegion(env, record, 0, n, (jbyte *)buf);
    *out_len = (size_t)n;
    return 0;
}

// Byte offset of the local static public key in a "PGR" v2 record.
#define RECORD_LOCAL_STATIC_OFFSET 5

// Kotlin: recordInspect(record: ByteArray): Array<ByteArray> = [role (1
// byte), local static public, peer static public, peer instance ID,
// relay URL]. Runs the core's decoder (magic, version, role, instance
// ID = InstanceID(peer key), relay URL, no trailing bytes) against the
// record's own local key; sessionConnect checks that key against the
// identity in use.
JNIEXPORT jobjectArray JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_recordInspect(
    JNIEnv *env, jclass cls, jbyteArray record)
{
    (void)cls;
    uint8_t buf[PIGEON_PAIRING_RECORD_MAX_LEN];
    size_t n = 0;
    if (record_from_jba(env, record, buf, &n) != 0) return NULL;
    pigeon_pairing_record rec;
    int rv = pigeon_pairing_record_decode(buf, n, buf + RECORD_LOCAL_STATIC_OFFSET, &rec);
    pigeon_secure_zero(buf, sizeof(buf));
    if (rv != PIGEON_OK) {
        pigeon_pairing_record_wipe(&rec);
        throw_pigeon(env, "pairing record", rv);
        return NULL;
    }
    jobjectArray out = new_byte_arrays(env, 5);
    if (out) {
        uint8_t role = rec.role;
        if (set_bytes_at(env, out, 0, &role, 1) != 0 ||
            set_bytes_at(env, out, 1, rec.local_static_public, sizeof(rec.local_static_public)) != 0 ||
            set_bytes_at(env, out, 2, rec.peer_static_public, sizeof(rec.peer_static_public)) != 0 ||
            set_bytes_at(env, out, 3, (const uint8_t *)rec.peer_instance_id, strlen(rec.peer_instance_id)) != 0 ||
            set_bytes_at(env, out, 4, (const uint8_t *)rec.relay_url, strlen(rec.relay_url)) != 0) {
            out = NULL;
        }
    }
    pigeon_pairing_record_wipe(&rec);
    return out;
}

// ----------------------------------------------------------------------------
// Protocol v2 session handshake, initiator side (pigeon/connect.h).
// ----------------------------------------------------------------------------

// Kotlin: sessionConnect(connection, identityPrivateKey, record,
//     route: ByteArray?, dgNames, dgIds): Long. Runs Noise_IKpsk2
// "session" with the stored record on a CONNECT connection to the
// record's peer instance ID and returns the session once its confirm
// record is sent. The route (UTF-8, at most PIGEON_SESSION_ROUTE_MAX
// bytes, no NUL; null or empty = the default service) travels only
// inside message 1's encrypted payload. Blocks on the transport; Kotlin
// bounds it with connectionShutdown at the deadline. Free with
// sessionFree before connectionClose.
JNIEXPORT jlong JNICALL
Java_com_marcelocantos_pigeon_jni_PigeonNative_sessionConnect(
    JNIEnv *env, jclass cls, jlong connHandle, jbyteArray identityPrivateKey,
    jbyteArray record, jbyteArray route, jobjectArray dgnames, jlongArray dgids)
{
    (void)cls;
    native_connection *c = (native_connection *)(intptr_t)connHandle;
    pigeon_dgchannel_def chans[PIGEON_MAX_DATAGRAM_CHANNELS];
    size_t nchans = 0;
    if (jni_datagrams(env, dgnames, dgids, chans, &nchans) != 0) return 0;

    char route_buf[PIGEON_SESSION_ROUTE_MAX + 1];
    route_buf[0] = '\0';
    if (route) {
        jsize rn = (*env)->GetArrayLength(env, route);
        if (rn > PIGEON_SESSION_ROUTE_MAX) { throw_argument(env, "route too long"); return 0; }
        (*env)->GetByteArrayRegion(env, route, 0, rn, (jbyte *)route_buf);
        route_buf[rn] = '\0';
        if (memchr(route_buf, '\0', (size_t)rn)) { throw_argument(env, "route contains NUL"); return 0; }
    }

    pigeon_stream_handle *primary = connection_primary(env, c);
    if (!primary) return 0;

    session_holder *h = calloc(1, sizeof(*h));
    if (!h) { throw_runtime(env, "alloc failed"); return 0; }

    pigeon_keypair kp;
    pigeon_pairing_record rec;
    uint8_t buf[PIGEON_PAIRING_RECORD_MAX_LEN];
    memset(&kp, 0, sizeof(kp));
    memset(&rec, 0, sizeof(rec));
    memset(buf, 0, sizeof(buf));
    size_t n = 0;
    int rv = PIGEON_OK;
    if (identity_from_jba(env, identityPrivateKey, &kp) != 0 ||
        record_from_jba(env, record, buf, &n) != 0) {
        goto fail;
    }
    rv = pigeon_pairing_record_decode(buf, n, kp.public_key, &rec);
    if (rv != PIGEON_OK) {
        throw_pigeon(env, "pairing record (not this identity's?)", rv);
        goto fail;
    }
    pigeon_noise_static_key sk;
    pigeon_noise_static_key_from_keypair(&sk, &kp);
    pigeon_session_handshake_args args = {
        .identity = &sk,
        .record = &rec,
        .route = route_buf,
        // The relay's admission challenge (docs/protocol-v2.md section 5.5).
        .challenge = pigeon_ngtcp2_transport_admit_challenge(&c->transport),
        .transport = pigeon_ngtcp2_as_transport(&c->transport),
        .primary = primary,
        .datagrams = nchans ? chans : NULL,
        .datagram_count = nchans,
    };
    rv = pigeon_session_connect(&args, &h->session);
    pigeon_secure_zero(&sk, sizeof(sk));
    if (rv != PIGEON_OK) {
        throw_pigeon(env, "session handshake", rv);
        goto fail;
    }
    pigeon_secure_zero(&kp, sizeof(kp));
    pigeon_pairing_record_wipe(&rec);
    pigeon_secure_zero(buf, sizeof(buf));
    h->connection = c;
    c->sessions++;
    return (jlong)(intptr_t)h;

fail:
    pigeon_secure_zero(&kp, sizeof(kp));
    pigeon_pairing_record_wipe(&rec);
    pigeon_secure_zero(buf, sizeof(buf));
    free(h);
    return 0;
}
