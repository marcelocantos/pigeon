// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.peer

import java.net.URI

/** Validated ngtcp2 dial arguments. Never silently downgrade TLS verification. */
internal data class RelayEndpoint(val host: String, val port: String) {
    companion object {
        fun parse(relayURL: String): RelayEndpoint {
            val uri = try { URI(relayURL) } catch (e: Exception) {
                throw IllegalArgumentException("invalid relay URL", e)
            }
            require(uri.scheme == "https" || uri.scheme == "quic") {
                "relay URL must use https or quic"
            }
            require(!uri.host.isNullOrBlank() && uri.userInfo == null &&
                (uri.path.isNullOrEmpty() || uri.path == "/") && uri.query == null && uri.fragment == null) {
                "relay URL must contain only a host and optional port"
            }
            require(uri.port == -1 || uri.port in 1..65535) { "invalid relay port" }
            return RelayEndpoint(uri.host.removePrefix("[").removeSuffix("]"),
                (if (uri.port == -1) 443 else uri.port).toString())
        }
    }
}
