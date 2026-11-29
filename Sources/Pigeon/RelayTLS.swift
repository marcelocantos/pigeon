// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

/// How the native client checks the relay's TLS certificate (🎯T72.2).
///
/// The default verifies: the relay's chain must reach a trusted root and
/// its certificate must name the relay host (a DNS name, or an IP
/// address SAN for an IP literal), or the connection fails in the QUIC
/// handshake, before the greeting (which carries any bearer token) is
/// sent. The trusted roots are `caCertFile` and/or `caCertPEM` when
/// either is set (a private or self-signed relay; a certificate given
/// here is a trust anchor even if it is not a CA), otherwise the
/// system's, evaluated by the Security framework with the same trust
/// settings as the platform's own TLS.
///
/// `insecureSkipVerify` accepts any certificate for any host, so anyone
/// on the path can impersonate the relay and read the token. Throwaway
/// development relays only.
public struct RelayTLS: Sendable, Equatable {
    /// Path to a PEM bundle of trusted certificates.
    public var caCertFile: String?
    /// A PEM bundle of trusted certificates.
    public var caCertPEM: String?
    public var insecureSkipVerify: Bool

    public init(caCertFile: String? = nil, caCertPEM: String? = nil, insecureSkipVerify: Bool = false) {
        self.caCertFile = caCertFile
        self.caCertPEM = caCertPEM
        self.insecureSkipVerify = insecureSkipVerify
    }
}
