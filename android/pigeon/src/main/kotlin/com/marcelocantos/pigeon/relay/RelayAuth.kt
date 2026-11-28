// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.relay

import com.marcelocantos.pigeon.crypto.deriveSessionKeyFromRaw
import java.io.ByteArrayOutputStream
import javax.crypto.Mac
import javax.crypto.spec.SecretKeySpec

/**
 * The X25519 keypair an instance ID is derived from
 * (base64url-nopad(SHA-256(publicKey)[:16])). Proves ownership of that ID
 * to the relay on register and listen (🎯T73.10).
 */
class RelayIdentity(privateKey: ByteArray, publicKey: ByteArray) {
    internal val privateKey: ByteArray = privateKey.copyOf()
    internal val publicKey: ByteArray = publicKey.copyOf()

    init {
        require(privateKey.size == RelayAuth.KEY_SIZE) { "private key must be ${RelayAuth.KEY_SIZE} bytes" }
        require(publicKey.size == RelayAuth.KEY_SIZE) { "public key must be ${RelayAuth.KEY_SIZE} bytes" }
    }
}

/**
 * Relay ownership proof (🎯T73.10). Keep in lockstep with relayauth.go.
 *
 * After a register greeting with a non-empty instance ID, or any listen
 * greeting, the relay sends a 32-byte ephemeral X25519 public key R. The
 * peer replies with S || tag, where
 *
 *     key = HKDF-SHA256(X25519(s, R), salt = empty, info = "pigeon/v2/relay-auth")
 *     tag = HMAC-SHA256(key, role || uvarint(len(id)) || id || R || S)
 *
 * A listen on a relay-assigned ID replies with the 32-byte listen
 * capability from the register ack instead.
 */
internal object RelayAuth {
    const val KEY_SIZE = 32
    const val CAPABILITY_SIZE = 32
    const val ROLE_REGISTER: Byte = 0x01
    const val ROLE_LISTEN: Byte = 0x02
    private val INFO = "pigeon/v2/relay-auth".toByteArray(Charsets.UTF_8)

    /** Compute S || tag for [challenge]. */
    fun proof(identity: RelayIdentity, role: Byte, instanceID: String, challenge: ByteArray): ByteArray {
        require(challenge.size == KEY_SIZE) { "relay challenge must be $KEY_SIZE bytes, got ${challenge.size}" }
        // JCA X25519 rejects a low-order challenge (all-zero shared secret).
        val key = deriveSessionKeyFromRaw(identity.privateKey, challenge, INFO)
        val id = instanceID.toByteArray(Charsets.UTF_8)
        val msg = ByteArrayOutputStream()
        msg.write(role.toInt())
        var n = id.size.toLong()
        while (n >= 0x80) {
            msg.write(((n and 0x7f) or 0x80).toInt())
            n = n ushr 7
        }
        msg.write(n.toInt())
        msg.write(id)
        msg.write(challenge)
        msg.write(identity.publicKey)
        val mac = Mac.getInstance("HmacSHA256")
        mac.init(SecretKeySpec(key, "HmacSHA256"))
        val tag = mac.doFinal(msg.toByteArray())
        key.fill(0)
        return identity.publicKey + tag
    }

    /**
     * Read the relay's challenge and reply with [listenCapability] (listen
     * on a relay-assigned ID) or a key proof from [identity].
     */
    fun answer(transport: QuicTransport, role: Byte, instanceID: String,
               identity: RelayIdentity?, listenCapability: ByteArray?) {
        val challenge = readMessage(transport.inputStream)
        require(challenge.size == KEY_SIZE) { "relay challenge must be $KEY_SIZE bytes, got ${challenge.size}" }
        val reply = when {
            role == ROLE_LISTEN && listenCapability != null -> {
                require(listenCapability.size == CAPABILITY_SIZE) { "listen capability must be $CAPABILITY_SIZE bytes" }
                listenCapability
            }
            identity != null -> proof(identity, role, instanceID, challenge)
            else -> throw IllegalArgumentException("relay challenge needs an identity or listen capability")
        }
        writeMessage(transport.outputStream, reply)
    }
}
