# Notes of the conversion from pigeon's protocol/pairing.yaml

- Responder: variable responder_peer_static is the executor's, as before: its update `recv_msg.static` cannot be generated (it uses ".")
- Responder: variable responder_peer_eph is the executor's, as before: its update `recv_msg.eph` cannot be generated (it uses ".")
- the symbol "true" is spelt is_true (true and false are the expression language's booleans)
- Responder: variable responder_code is the executor's, as before: its update `DeriveCode(HandshakeHash(responder_peer_static, responder_peer_eph, responder_static_pub, "responder_eph", responder_token_psk))` cannot be generated (it reads responder_peer_static, which Responder does not hold)
- Initiator: variable initiator_peer_eph is the executor's, as before: its update `recv_msg.eph` cannot be generated (it uses ".")
- Initiator: variable initiator_secret is the executor's, as before: its update `recv_msg.secret` cannot be generated (it uses ".")
- Initiator: variable initiator_code is the executor's, as before: its update `DeriveCode(HandshakeHash(initiator_static_pub, "initiator_eph", initiator_token_static, recv_msg.eph, initiator_token_psk))` cannot be generated (it uses ".")
- the symbol "false" is spelt is_false (true and false are the expression language's booleans)
- property HonestPairingMatchesCodes was not converted (it reads responder_code, which no machine holds now)
- property HonestPairingCompletes is a liveness property: machgen's system model checks invariants only, so it was not converted
- property PairingProducesValidRecord was not converted (it uses "[")
- property PairedRecordsAgree was not converted (it reads initiator_secret, which no machine holds now)
- property CodeRequiresConfirm was not converted (it reads responder_code, which no machine holds now)
