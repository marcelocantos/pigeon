---- MODULE InitiatorMachine ----
\* The Initiator session machine as a pure step operator.
\* Generated from machines/initiator.yaml by tools/machgen. Do not edit:
\* change the definition and regenerate. The shipped C++ step function
\* is generated from the same definition.

EXTENDS Integers, Sequences

InitiatorStates == {"Idle", "ConnectingRelay", "Aborted", "AwaitingMessage2", "AwaitingUserVerdict", "AwaitingPeerVerdict", "Rejected", "Paired"}
InitiatorInitialState == "Idle"

InitiatorInitialVars == [initiator_token_static |-> "none", initiator_token_psk |-> "none", initiator_verdict |-> "none", initiator_peer_verdict |-> "none"]

\* Every input field at its zero value. The model fills in the ones an
\* event defines with EXCEPT.
InitiatorNoInput == [none |-> 0]

InitiatorEvents == {"token_accepted", "abort", "relay_connected", "user_accept", "user_reject", "recv_message2", "recv_accept_to_initiator", "recv_reject_to_initiator"}

InitiatorTransitions == {"idle_token_accepted", "idle_abort", "connecting_relay_relay_connected", "awaiting_message2_recv_message2", "awaiting_user_verdict_user_accept", "awaiting_user_verdict_user_reject", "awaiting_peer_verdict_recv_accept_to_initiator", "awaiting_peer_verdict_recv_reject_to_initiator", "connecting_relay_abort", "awaiting_message2_abort", "awaiting_user_verdict_abort", "awaiting_peer_verdict_abort"}


\* One step. `fx` gives each effect's outcome and each extern's value.
\* The result says where the machine goes (next, vars), which commands it
\* emits in order (cmds), which transition was taken, and which effects
\* were consulted (ran).
InitiatorStep(state, v, event, msg, fx) ==
  CASE event = "token_accepted" ->
        IF state \in {"Idle"} THEN
          [next |-> "ConnectingRelay", vars |-> [v EXCEPT !.initiator_token_static = "responder_static", !.initiator_token_psk = "psk"], cmds |-> <<"decode_token">>, transition |-> "idle_token_accepted", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "abort" ->
        IF state \in {"Idle"} THEN
          [next |-> "Aborted", vars |-> v, cmds |-> <<>>, transition |-> "idle_abort", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        IF state \in {"ConnectingRelay"} THEN
          [next |-> "Aborted", vars |-> v, cmds |-> <<>>, transition |-> "connecting_relay_abort", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        IF state \in {"AwaitingMessage2"} THEN
          [next |-> "Aborted", vars |-> v, cmds |-> <<>>, transition |-> "awaiting_message2_abort", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        IF state \in {"AwaitingUserVerdict"} THEN
          [next |-> "Aborted", vars |-> v, cmds |-> <<>>, transition |-> "awaiting_user_verdict_abort", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        IF state \in {"AwaitingPeerVerdict"} THEN
          [next |-> "Aborted", vars |-> v, cmds |-> <<>>, transition |-> "awaiting_peer_verdict_abort", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "relay_connected" ->
        IF state \in {"ConnectingRelay"} THEN
          [next |-> "AwaitingMessage2", vars |-> v, cmds |-> <<"write_message1">>, transition |-> "connecting_relay_relay_connected", ran |-> <<>>, sends |-> <<[type |-> "message1"]>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "user_accept" ->
        IF state \in {"AwaitingUserVerdict"} THEN
          [next |-> "AwaitingPeerVerdict", vars |-> [v EXCEPT !.initiator_verdict = "accept"], cmds |-> <<>>, transition |-> "awaiting_user_verdict_user_accept", ran |-> <<>>, sends |-> <<[type |-> "accept_to_responder"]>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "user_reject" ->
        IF state \in {"AwaitingUserVerdict"} THEN
          [next |-> "Rejected", vars |-> [v EXCEPT !.initiator_verdict = "reject"], cmds |-> <<>>, transition |-> "awaiting_user_verdict_user_reject", ran |-> <<>>, sends |-> <<[type |-> "reject_to_responder"]>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "recv_message2" ->
        IF state \in {"AwaitingMessage2"} THEN
          [next |-> "AwaitingUserVerdict", vars |-> v, cmds |-> <<"read_message2">>, transition |-> "awaiting_message2_recv_message2", ran |-> <<>>, sends |-> <<[type |-> "confirm"]>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "recv_accept_to_initiator" ->
        IF state \in {"AwaitingPeerVerdict"} THEN
          [next |-> "Paired", vars |-> [v EXCEPT !.initiator_peer_verdict = "accept"], cmds |-> <<"store_record">>, transition |-> "awaiting_peer_verdict_recv_accept_to_initiator", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "recv_reject_to_initiator" ->
        IF state \in {"AwaitingPeerVerdict"} THEN
          [next |-> "Rejected", vars |-> [v EXCEPT !.initiator_peer_verdict = "reject"], cmds |-> <<>>, transition |-> "awaiting_peer_verdict_recv_reject_to_initiator", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]

====
