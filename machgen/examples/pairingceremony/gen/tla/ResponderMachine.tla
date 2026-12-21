---- MODULE ResponderMachine ----
\* The Responder session machine as a pure step operator.
\* Generated from machines/responder.yaml by tools/machgen. Do not edit:
\* change the definition and regenerate. The shipped C++ step function
\* is generated from the same definition.

EXTENDS Integers, Sequences

ResponderStates == {"Idle", "RegisteringRelay", "WaitingForMessage1", "AwaitingConfirm", "AwaitingUserVerdict", "AwaitingPeerVerdict", "Rejected", "Paired", "Aborted"}
ResponderInitialState == "Idle"

ResponderInitialVars == [responder_token_psk |-> "none", responder_psk_consumed |-> "is_false", responder_secret |-> "none", responder_verdict |-> "none", responder_peer_verdict |-> "none"]

\* Every input field at its zero value. The model fills in the ones an
\* event defines with EXCEPT.
ResponderNoInput == [none |-> 0]

ResponderEvents == {"pair_begin", "relay_registered", "user_accept", "user_reject", "abort", "recv_message1", "recv_confirm", "recv_accept_to_responder", "recv_reject_to_responder"}

ResponderTransitions == {"idle_pair_begin", "registering_relay_relay_registered", "waiting_for_message1_recv_message1", "awaiting_confirm_recv_confirm", "awaiting_user_verdict_user_accept", "awaiting_user_verdict_user_reject", "awaiting_peer_verdict_recv_accept_to_responder", "awaiting_peer_verdict_recv_reject_to_responder", "registering_relay_abort", "waiting_for_message1_abort", "awaiting_confirm_abort", "awaiting_user_verdict_abort", "awaiting_peer_verdict_abort"}


\* One step. `fx` gives each effect's outcome and each extern's value.
\* The result says where the machine goes (next, vars), which commands it
\* emits in order (cmds), which transition was taken, and which effects
\* were consulted (ran).
ResponderStep(state, v, event, msg, fx) ==
  CASE event = "pair_begin" ->
        IF state \in {"Idle"} THEN
          [next |-> "RegisteringRelay", vars |-> v, cmds |-> <<"register_relay">>, transition |-> "idle_pair_begin", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "relay_registered" ->
        IF state \in {"RegisteringRelay"} THEN
          [next |-> "WaitingForMessage1", vars |-> [v EXCEPT !.responder_token_psk = "psk"], cmds |-> <<"mint_token">>, transition |-> "registering_relay_relay_registered", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "user_accept" ->
        IF state \in {"AwaitingUserVerdict"} THEN
          [next |-> "AwaitingPeerVerdict", vars |-> [v EXCEPT !.responder_verdict = "accept"], cmds |-> <<>>, transition |-> "awaiting_user_verdict_user_accept", ran |-> <<>>, sends |-> <<[type |-> "accept_to_initiator"]>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "user_reject" ->
        IF state \in {"AwaitingUserVerdict"} THEN
          [next |-> "Rejected", vars |-> [v EXCEPT !.responder_verdict = "reject"], cmds |-> <<>>, transition |-> "awaiting_user_verdict_user_reject", ran |-> <<>>, sends |-> <<[type |-> "reject_to_initiator"]>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "abort" ->
        IF state \in {"RegisteringRelay"} THEN
          [next |-> "Aborted", vars |-> v, cmds |-> <<>>, transition |-> "registering_relay_abort", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        IF state \in {"WaitingForMessage1"} THEN
          [next |-> "Aborted", vars |-> v, cmds |-> <<>>, transition |-> "waiting_for_message1_abort", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        IF state \in {"AwaitingConfirm"} THEN
          [next |-> "Aborted", vars |-> v, cmds |-> <<>>, transition |-> "awaiting_confirm_abort", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        IF state \in {"AwaitingUserVerdict"} THEN
          [next |-> "Aborted", vars |-> v, cmds |-> <<>>, transition |-> "awaiting_user_verdict_abort", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        IF state \in {"AwaitingPeerVerdict"} THEN
          [next |-> "Aborted", vars |-> v, cmds |-> <<>>, transition |-> "awaiting_peer_verdict_abort", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "recv_message1" ->
        IF state \in {"WaitingForMessage1"} THEN
          [next |-> "AwaitingConfirm", vars |-> [v EXCEPT !.responder_secret = "pairing_secret"], cmds |-> <<"write_message2">>, transition |-> "waiting_for_message1_recv_message1", ran |-> <<>>, sends |-> <<[type |-> "message2"]>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "recv_confirm" ->
        IF state \in {"AwaitingConfirm"} THEN
          [next |-> "AwaitingUserVerdict", vars |-> [v EXCEPT !.responder_psk_consumed = "is_true"], cmds |-> <<"verify_confirm">>, transition |-> "awaiting_confirm_recv_confirm", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "recv_accept_to_responder" ->
        IF state \in {"AwaitingPeerVerdict"} THEN
          [next |-> "Paired", vars |-> [v EXCEPT !.responder_peer_verdict = "accept"], cmds |-> <<"store_record">>, transition |-> "awaiting_peer_verdict_recv_accept_to_responder", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "recv_reject_to_responder" ->
        IF state \in {"AwaitingPeerVerdict"} THEN
          [next |-> "Rejected", vars |-> [v EXCEPT !.responder_peer_verdict = "reject"], cmds |-> <<>>, transition |-> "awaiting_peer_verdict_recv_reject_to_responder", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]

====
