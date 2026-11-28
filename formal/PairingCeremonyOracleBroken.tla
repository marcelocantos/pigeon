---- MODULE PairingCeremonyOracleBroken ----
\* CI oracle negative control: the responder derives its code from a mutated handshake hash (oracle_broken), so HonestPairingMatchesCodes is violated.
\* Fork of PairingCeremony.tla for scripts/ci-oracle-negative-test.sh only — not protogen output.

EXTENDS Integers, Sequences, FiniteSets, TLC

\* States for responder
responder_Idle == "responder_Idle"
responder_RegisteringRelay == "responder_RegisteringRelay"
responder_WaitingForMessage1 == "responder_WaitingForMessage1"
responder_AwaitingConfirm == "responder_AwaitingConfirm"
responder_AwaitingUserVerdict == "responder_AwaitingUserVerdict"
responder_AwaitingPeerVerdict == "responder_AwaitingPeerVerdict"
responder_Rejected == "responder_Rejected"
responder_Paired == "responder_Paired"
responder_Aborted == "responder_Aborted"

\* States for initiator
initiator_Idle == "initiator_Idle"
initiator_ConnectingRelay == "initiator_ConnectingRelay"
initiator_Aborted == "initiator_Aborted"
initiator_AwaitingMessage2 == "initiator_AwaitingMessage2"
initiator_AwaitingUserVerdict == "initiator_AwaitingUserVerdict"
initiator_AwaitingPeerVerdict == "initiator_AwaitingPeerVerdict"
initiator_Rejected == "initiator_Rejected"
initiator_Paired == "initiator_Paired"

\* Message types
MSG_message1 == "message1"
MSG_message2 == "message2"
MSG_confirm == "confirm"
MSG_accept_to_initiator == "accept_to_initiator"
MSG_reject_to_initiator == "reject_to_initiator"
MSG_accept_to_responder == "accept_to_responder"
MSG_reject_to_responder == "reject_to_responder"

\* Event types
EVT_abort == "abort"
EVT_pair_begin == "pair_begin"
EVT_recv_accept_to_initiator == "recv_accept_to_initiator"
EVT_recv_accept_to_responder == "recv_accept_to_responder"
EVT_recv_confirm == "recv_confirm"
EVT_recv_message1 == "recv_message1"
EVT_recv_message2 == "recv_message2"
EVT_recv_reject_to_initiator == "recv_reject_to_initiator"
EVT_recv_reject_to_responder == "recv_reject_to_responder"
EVT_relay_connected == "relay_connected"
EVT_relay_registered == "relay_registered"
EVT_token_accepted == "token_accepted"
EVT_user_accept == "user_accept"
EVT_user_reject == "user_reject"

\* Symbolic final handshake hash h: it covers both static keys, both ephemeral keys and the psk (section 8.5), in role order, so both sides of one handshake compute the same value.
HandshakeHash(is, ie, rs, re, psk) == <<"h", is, ie, rs, re, psk>>
\* Confirmation code = KDF(h, "pigeon/v2/pair-code") reduced to 6 digits (section 8.5).
DeriveCode(h) == <<"code", h>>
\* InstanceID(S) = base64url-nopad(HASH(S)[0:16]) (section 3): a function of the static key alone.
InstanceIDOf(k) == <<"instance_id", k>>
\* Interface contract with SessionMachine: a v2 PairingRecord carries an authenticated peer static key, a pairing secret, and a peer instance ID computed from that key (sections 3 and 9).
ValidPairingRecord(r) == r.peer_static_pub /= "none" /\ r.pairing_secret /= "none" /\ r.peer_instance_id = InstanceIDOf(r.peer_static_pub)



CONSTANTS responder_static_pub, initiator_static_pub

VARIABLES
    responder_state,
    initiator_state,
    responder_token_psk,
    responder_psk_consumed,
    responder_peer_static,
    responder_peer_eph,
    responder_secret,
    responder_code,
    responder_verdict,
    responder_peer_verdict,
    initiator_token_static,
    initiator_token_psk,
    initiator_peer_eph,
    initiator_secret,
    initiator_code,
    initiator_verdict,
    initiator_peer_verdict,
    received_accept_to_initiator,
    received_accept_to_responder,
    received_confirm,
    received_message1,
    received_message2,
    received_reject_to_initiator,
    received_reject_to_responder

vars == <<responder_state, initiator_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, initiator_peer_verdict, received_accept_to_initiator, received_accept_to_responder, received_confirm, received_message1, received_message2, received_reject_to_initiator, received_reject_to_responder>>

Init ==
    /\ responder_state = responder_Idle
    /\ initiator_state = initiator_Idle
    /\ responder_token_psk = "none"
    /\ responder_psk_consumed = "false"
    /\ responder_peer_static = "none"
    /\ responder_peer_eph = "none"
    /\ responder_secret = "none"
    /\ responder_code = <<"none">>
    /\ responder_verdict = "none"
    /\ responder_peer_verdict = "none"
    /\ initiator_token_static = "none"
    /\ initiator_token_psk = "none"
    /\ initiator_peer_eph = "none"
    /\ initiator_secret = "none"
    /\ initiator_code = <<"none">>
    /\ initiator_verdict = "none"
    /\ initiator_peer_verdict = "none"
    /\ received_accept_to_initiator = [type |-> "none"]
    /\ received_accept_to_responder = [type |-> "none"]
    /\ received_confirm = [type |-> "none"]
    /\ received_message1 = [type |-> "none"]
    /\ received_message2 = [type |-> "none"]
    /\ received_reject_to_initiator = [type |-> "none"]
    /\ received_reject_to_responder = [type |-> "none"]

\* responder: Idle -> RegisteringRelay (pair_begin)
responder_Idle_to_RegisteringRelay_pair_begin ==
    /\ responder_state = responder_Idle
    /\ responder_state' = responder_RegisteringRelay
    /\ UNCHANGED <<initiator_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, initiator_peer_verdict, received_accept_to_initiator, received_accept_to_responder, received_confirm, received_message1, received_message2, received_reject_to_initiator, received_reject_to_responder>>

\* responder: RegisteringRelay -> WaitingForMessage1 (relay_registered)
responder_RegisteringRelay_to_WaitingForMessage1_relay_registered ==
    /\ responder_state = responder_RegisteringRelay
    /\ responder_state' = responder_WaitingForMessage1
    /\ responder_token_psk' = "psk"
    /\ UNCHANGED <<initiator_state, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, initiator_peer_verdict, received_accept_to_initiator, received_accept_to_responder, received_confirm, received_message1, received_message2, received_reject_to_initiator, received_reject_to_responder>>

\* responder: WaitingForMessage1 -> AwaitingConfirm on recv message1
responder_WaitingForMessage1_to_AwaitingConfirm_on_message1 ==
    /\ responder_state = responder_WaitingForMessage1
    /\ received_message1.type = MSG_message1
    /\ received_message1' = [type |-> "none"]
    /\ received_message2' = [type |-> MSG_message2, eph |-> "responder_eph", secret |-> "pairing_secret"]
    /\ responder_state' = responder_AwaitingConfirm
    /\ responder_peer_static' = received_message1.static
    /\ responder_peer_eph' = received_message1.eph
    /\ responder_secret' = "pairing_secret"
    /\ UNCHANGED <<initiator_state, responder_token_psk, responder_psk_consumed, responder_code, responder_verdict, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, initiator_peer_verdict, received_accept_to_initiator, received_accept_to_responder, received_confirm, received_reject_to_initiator, received_reject_to_responder>>

\* responder: AwaitingConfirm -> AwaitingUserVerdict on recv confirm
responder_AwaitingConfirm_to_AwaitingUserVerdict_on_confirm ==
    /\ responder_state = responder_AwaitingConfirm
    /\ received_confirm.type = MSG_confirm
    /\ received_confirm' = [type |-> "none"]
    /\ responder_state' = responder_AwaitingUserVerdict
    /\ responder_psk_consumed' = "true"
    /\ responder_code' = DeriveCode(<<"oracle_broken">> \o HandshakeHash(responder_peer_static, responder_peer_eph, responder_static_pub, "responder_eph", responder_token_psk))
    /\ UNCHANGED <<initiator_state, responder_token_psk, responder_peer_static, responder_peer_eph, responder_secret, responder_verdict, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, initiator_peer_verdict, received_accept_to_initiator, received_accept_to_responder, received_message1, received_message2, received_reject_to_initiator, received_reject_to_responder>>

\* responder: AwaitingUserVerdict -> AwaitingPeerVerdict (user_accept)
responder_AwaitingUserVerdict_to_AwaitingPeerVerdict_user_accept ==
    /\ responder_state = responder_AwaitingUserVerdict
    /\ received_accept_to_initiator' = [type |-> MSG_accept_to_initiator]
    /\ responder_state' = responder_AwaitingPeerVerdict
    /\ responder_verdict' = "accept"
    /\ UNCHANGED <<initiator_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, initiator_peer_verdict, received_accept_to_responder, received_confirm, received_message1, received_message2, received_reject_to_initiator, received_reject_to_responder>>

\* responder: AwaitingUserVerdict -> Rejected (user_reject)
responder_AwaitingUserVerdict_to_Rejected_user_reject ==
    /\ responder_state = responder_AwaitingUserVerdict
    /\ received_reject_to_initiator' = [type |-> MSG_reject_to_initiator]
    /\ responder_state' = responder_Rejected
    /\ responder_verdict' = "reject"
    /\ UNCHANGED <<initiator_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, initiator_peer_verdict, received_accept_to_initiator, received_accept_to_responder, received_confirm, received_message1, received_message2, received_reject_to_responder>>

\* responder: AwaitingPeerVerdict -> Paired on recv accept_to_responder
responder_AwaitingPeerVerdict_to_Paired_on_accept_to_responder ==
    /\ responder_state = responder_AwaitingPeerVerdict
    /\ received_accept_to_responder.type = MSG_accept_to_responder
    /\ received_accept_to_responder' = [type |-> "none"]
    /\ responder_state' = responder_Paired
    /\ responder_peer_verdict' = "accept"
    /\ UNCHANGED <<initiator_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, initiator_peer_verdict, received_accept_to_initiator, received_confirm, received_message1, received_message2, received_reject_to_initiator, received_reject_to_responder>>

\* responder: AwaitingPeerVerdict -> Rejected on recv reject_to_responder
responder_AwaitingPeerVerdict_to_Rejected_on_reject_to_responder ==
    /\ responder_state = responder_AwaitingPeerVerdict
    /\ received_reject_to_responder.type = MSG_reject_to_responder
    /\ received_reject_to_responder' = [type |-> "none"]
    /\ responder_state' = responder_Rejected
    /\ responder_peer_verdict' = "reject"
    /\ UNCHANGED <<initiator_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, initiator_peer_verdict, received_accept_to_initiator, received_accept_to_responder, received_confirm, received_message1, received_message2, received_reject_to_initiator>>

\* responder: RegisteringRelay -> Aborted (abort)
responder_RegisteringRelay_to_Aborted_abort ==
    /\ responder_state = responder_RegisteringRelay
    /\ responder_state' = responder_Aborted
    /\ UNCHANGED <<initiator_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, initiator_peer_verdict, received_accept_to_initiator, received_accept_to_responder, received_confirm, received_message1, received_message2, received_reject_to_initiator, received_reject_to_responder>>

\* responder: WaitingForMessage1 -> Aborted (abort)
responder_WaitingForMessage1_to_Aborted_abort ==
    /\ responder_state = responder_WaitingForMessage1
    /\ responder_state' = responder_Aborted
    /\ UNCHANGED <<initiator_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, initiator_peer_verdict, received_accept_to_initiator, received_accept_to_responder, received_confirm, received_message1, received_message2, received_reject_to_initiator, received_reject_to_responder>>

\* responder: AwaitingConfirm -> Aborted (abort)
responder_AwaitingConfirm_to_Aborted_abort ==
    /\ responder_state = responder_AwaitingConfirm
    /\ responder_state' = responder_Aborted
    /\ UNCHANGED <<initiator_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, initiator_peer_verdict, received_accept_to_initiator, received_accept_to_responder, received_confirm, received_message1, received_message2, received_reject_to_initiator, received_reject_to_responder>>

\* responder: AwaitingUserVerdict -> Aborted (abort)
responder_AwaitingUserVerdict_to_Aborted_abort ==
    /\ responder_state = responder_AwaitingUserVerdict
    /\ responder_state' = responder_Aborted
    /\ UNCHANGED <<initiator_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, initiator_peer_verdict, received_accept_to_initiator, received_accept_to_responder, received_confirm, received_message1, received_message2, received_reject_to_initiator, received_reject_to_responder>>

\* responder: AwaitingPeerVerdict -> Aborted (abort)
responder_AwaitingPeerVerdict_to_Aborted_abort ==
    /\ responder_state = responder_AwaitingPeerVerdict
    /\ responder_state' = responder_Aborted
    /\ UNCHANGED <<initiator_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, initiator_peer_verdict, received_accept_to_initiator, received_accept_to_responder, received_confirm, received_message1, received_message2, received_reject_to_initiator, received_reject_to_responder>>


\* initiator: Idle -> ConnectingRelay (token_accepted)
initiator_Idle_to_ConnectingRelay_token_accepted ==
    /\ initiator_state = initiator_Idle
    /\ initiator_state' = initiator_ConnectingRelay
    /\ initiator_token_static' = "responder_static"
    /\ initiator_token_psk' = "psk"
    /\ UNCHANGED <<responder_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, responder_peer_verdict, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, initiator_peer_verdict, received_accept_to_initiator, received_accept_to_responder, received_confirm, received_message1, received_message2, received_reject_to_initiator, received_reject_to_responder>>

\* initiator: Idle -> Aborted (abort)
initiator_Idle_to_Aborted_abort ==
    /\ initiator_state = initiator_Idle
    /\ initiator_state' = initiator_Aborted
    /\ UNCHANGED <<responder_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, initiator_peer_verdict, received_accept_to_initiator, received_accept_to_responder, received_confirm, received_message1, received_message2, received_reject_to_initiator, received_reject_to_responder>>

\* initiator: ConnectingRelay -> AwaitingMessage2 (relay_connected)
initiator_ConnectingRelay_to_AwaitingMessage2_relay_connected ==
    /\ initiator_state = initiator_ConnectingRelay
    /\ received_message1' = [type |-> MSG_message1, eph |-> "initiator_eph", static |-> initiator_static_pub]
    /\ initiator_state' = initiator_AwaitingMessage2
    /\ UNCHANGED <<responder_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, initiator_peer_verdict, received_accept_to_initiator, received_accept_to_responder, received_confirm, received_message2, received_reject_to_initiator, received_reject_to_responder>>

\* initiator: AwaitingMessage2 -> AwaitingUserVerdict on recv message2
initiator_AwaitingMessage2_to_AwaitingUserVerdict_on_message2 ==
    /\ initiator_state = initiator_AwaitingMessage2
    /\ received_message2.type = MSG_message2
    /\ received_message2' = [type |-> "none"]
    /\ received_confirm' = [type |-> MSG_confirm]
    /\ initiator_state' = initiator_AwaitingUserVerdict
    /\ initiator_peer_eph' = received_message2.eph
    /\ initiator_secret' = received_message2.secret
    /\ initiator_code' = DeriveCode(HandshakeHash(initiator_static_pub, "initiator_eph", initiator_token_static, received_message2.eph, initiator_token_psk))
    /\ UNCHANGED <<responder_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_verdict, initiator_peer_verdict, received_accept_to_initiator, received_accept_to_responder, received_message1, received_reject_to_initiator, received_reject_to_responder>>

\* initiator: AwaitingUserVerdict -> AwaitingPeerVerdict (user_accept)
initiator_AwaitingUserVerdict_to_AwaitingPeerVerdict_user_accept ==
    /\ initiator_state = initiator_AwaitingUserVerdict
    /\ received_accept_to_responder' = [type |-> MSG_accept_to_responder]
    /\ initiator_state' = initiator_AwaitingPeerVerdict
    /\ initiator_verdict' = "accept"
    /\ UNCHANGED <<responder_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_peer_verdict, received_accept_to_initiator, received_confirm, received_message1, received_message2, received_reject_to_initiator, received_reject_to_responder>>

\* initiator: AwaitingUserVerdict -> Rejected (user_reject)
initiator_AwaitingUserVerdict_to_Rejected_user_reject ==
    /\ initiator_state = initiator_AwaitingUserVerdict
    /\ received_reject_to_responder' = [type |-> MSG_reject_to_responder]
    /\ initiator_state' = initiator_Rejected
    /\ initiator_verdict' = "reject"
    /\ UNCHANGED <<responder_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_peer_verdict, received_accept_to_initiator, received_accept_to_responder, received_confirm, received_message1, received_message2, received_reject_to_initiator>>

\* initiator: AwaitingPeerVerdict -> Paired on recv accept_to_initiator
initiator_AwaitingPeerVerdict_to_Paired_on_accept_to_initiator ==
    /\ initiator_state = initiator_AwaitingPeerVerdict
    /\ received_accept_to_initiator.type = MSG_accept_to_initiator
    /\ received_accept_to_initiator' = [type |-> "none"]
    /\ initiator_state' = initiator_Paired
    /\ initiator_peer_verdict' = "accept"
    /\ UNCHANGED <<responder_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, received_accept_to_responder, received_confirm, received_message1, received_message2, received_reject_to_initiator, received_reject_to_responder>>

\* initiator: AwaitingPeerVerdict -> Rejected on recv reject_to_initiator
initiator_AwaitingPeerVerdict_to_Rejected_on_reject_to_initiator ==
    /\ initiator_state = initiator_AwaitingPeerVerdict
    /\ received_reject_to_initiator.type = MSG_reject_to_initiator
    /\ received_reject_to_initiator' = [type |-> "none"]
    /\ initiator_state' = initiator_Rejected
    /\ initiator_peer_verdict' = "reject"
    /\ UNCHANGED <<responder_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, received_accept_to_initiator, received_accept_to_responder, received_confirm, received_message1, received_message2, received_reject_to_responder>>

\* initiator: ConnectingRelay -> Aborted (abort)
initiator_ConnectingRelay_to_Aborted_abort ==
    /\ initiator_state = initiator_ConnectingRelay
    /\ initiator_state' = initiator_Aborted
    /\ UNCHANGED <<responder_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, initiator_peer_verdict, received_accept_to_initiator, received_accept_to_responder, received_confirm, received_message1, received_message2, received_reject_to_initiator, received_reject_to_responder>>

\* initiator: AwaitingMessage2 -> Aborted (abort)
initiator_AwaitingMessage2_to_Aborted_abort ==
    /\ initiator_state = initiator_AwaitingMessage2
    /\ initiator_state' = initiator_Aborted
    /\ UNCHANGED <<responder_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, initiator_peer_verdict, received_accept_to_initiator, received_accept_to_responder, received_confirm, received_message1, received_message2, received_reject_to_initiator, received_reject_to_responder>>

\* initiator: AwaitingUserVerdict -> Aborted (abort)
initiator_AwaitingUserVerdict_to_Aborted_abort ==
    /\ initiator_state = initiator_AwaitingUserVerdict
    /\ initiator_state' = initiator_Aborted
    /\ UNCHANGED <<responder_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, initiator_peer_verdict, received_accept_to_initiator, received_accept_to_responder, received_confirm, received_message1, received_message2, received_reject_to_initiator, received_reject_to_responder>>

\* initiator: AwaitingPeerVerdict -> Aborted (abort)
initiator_AwaitingPeerVerdict_to_Aborted_abort ==
    /\ initiator_state = initiator_AwaitingPeerVerdict
    /\ initiator_state' = initiator_Aborted
    /\ UNCHANGED <<responder_state, responder_token_psk, responder_psk_consumed, responder_peer_static, responder_peer_eph, responder_secret, responder_code, responder_verdict, responder_peer_verdict, initiator_token_static, initiator_token_psk, initiator_peer_eph, initiator_secret, initiator_code, initiator_verdict, initiator_peer_verdict, received_accept_to_initiator, received_accept_to_responder, received_confirm, received_message1, received_message2, received_reject_to_initiator, received_reject_to_responder>>


Next ==
    \/ responder_Idle_to_RegisteringRelay_pair_begin
    \/ responder_RegisteringRelay_to_WaitingForMessage1_relay_registered
    \/ responder_WaitingForMessage1_to_AwaitingConfirm_on_message1
    \/ responder_AwaitingConfirm_to_AwaitingUserVerdict_on_confirm
    \/ responder_AwaitingUserVerdict_to_AwaitingPeerVerdict_user_accept
    \/ responder_AwaitingUserVerdict_to_Rejected_user_reject
    \/ responder_AwaitingPeerVerdict_to_Paired_on_accept_to_responder
    \/ responder_AwaitingPeerVerdict_to_Rejected_on_reject_to_responder
    \/ responder_RegisteringRelay_to_Aborted_abort
    \/ responder_WaitingForMessage1_to_Aborted_abort
    \/ responder_AwaitingConfirm_to_Aborted_abort
    \/ responder_AwaitingUserVerdict_to_Aborted_abort
    \/ responder_AwaitingPeerVerdict_to_Aborted_abort
    \/ initiator_Idle_to_ConnectingRelay_token_accepted
    \/ initiator_Idle_to_Aborted_abort
    \/ initiator_ConnectingRelay_to_AwaitingMessage2_relay_connected
    \/ initiator_AwaitingMessage2_to_AwaitingUserVerdict_on_message2
    \/ initiator_AwaitingUserVerdict_to_AwaitingPeerVerdict_user_accept
    \/ initiator_AwaitingUserVerdict_to_Rejected_user_reject
    \/ initiator_AwaitingPeerVerdict_to_Paired_on_accept_to_initiator
    \/ initiator_AwaitingPeerVerdict_to_Rejected_on_reject_to_initiator
    \/ initiator_ConnectingRelay_to_Aborted_abort
    \/ initiator_AwaitingMessage2_to_Aborted_abort
    \/ initiator_AwaitingUserVerdict_to_Aborted_abort
    \/ initiator_AwaitingPeerVerdict_to_Aborted_abort

Spec == Init /\ [][Next]_vars /\ WF_vars(Next)

\* ================================================================
\* Invariants and properties
\* ================================================================

\* In an honest run both sides derive the same confirmation code.
HonestPairingMatchesCodes == (responder_code /= <<"none">> /\ initiator_code /= <<"none">>) => responder_code = initiator_code
\* With both users accepting and nothing aborting, both sides eventually reach Paired.
HonestPairingCompletes == <>(responder_state = responder_Paired /\ initiator_state = initiator_Paired)
\* Postcondition: whenever a side reaches Paired, the record it stores satisfies the ValidPairingRecord contract; the peer instance ID is computed from the authenticated static key, never read from the wire.
PairingProducesValidRecord == (responder_state = responder_Paired => ValidPairingRecord([peer_static_pub |-> responder_peer_static, peer_instance_id |-> InstanceIDOf(responder_peer_static), pairing_secret |-> responder_secret])) /\ (initiator_state = initiator_Paired => ValidPairingRecord([peer_static_pub |-> initiator_token_static, peer_instance_id |-> InstanceIDOf(initiator_token_static), pairing_secret |-> initiator_secret]))
\* When both sides pair, they hold the same pairing secret and each holds the other's static key.
PairedRecordsAgree == (responder_state = responder_Paired /\ initiator_state = initiator_Paired) => (responder_secret = initiator_secret /\ responder_peer_static = initiator_static_pub /\ initiator_token_static = responder_static_pub)
\* A side stores a record only if its own user and the peer's user both accepted.
PairedRequiresBothAccepts == (responder_state = responder_Paired => (responder_verdict = "accept" /\ initiator_verdict = "accept")) /\ (initiator_state = initiator_Paired => (initiator_verdict = "accept" /\ responder_verdict = "accept"))
\* A reject verdict on either side means neither side stores a record.
RejectStoresNothing == (responder_verdict = "reject" \/ initiator_verdict = "reject") => (responder_state /= responder_Paired /\ initiator_state /= initiator_Paired)
\* The responder derives (and shows) a code only after the confirm record verified, which consumes the psk.
CodeRequiresConfirm == responder_code /= <<"none">> => responder_psk_consumed = "true"

====
