// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.peer

import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith

class RelayClientParametersTest {
    @Test fun relayURLHostPortAndSecurity() {
        assertEquals(RelayEndpoint("relay.example", "443"), RelayEndpoint.parse("https://relay.example"))
        assertEquals(RelayEndpoint("::1", "7443"), RelayEndpoint.parse("quic://[::1]:7443"))
        for (url in listOf("http://relay.example", "https://user@relay.example", "https://relay.example/path",
            "https://relay.example:0", "https://relay.example:65536", "https://relay.example?token=secret", "oops")) {
            assertFailsWith<IllegalArgumentException>(url) { RelayEndpoint.parse(url) }
        }
    }

    @Test fun localTLSOptOutMustBeExplicit() {
        assertEquals(false, RelayTLS().insecureSkipVerify)
        assertEquals(null, RelayTLS().caCertFile)
        assertEquals(null, RelayTLS().caCertPem)
        assertFailsWith<IllegalArgumentException> { RelayTLS(timeoutMs = -1) }
    }
}
