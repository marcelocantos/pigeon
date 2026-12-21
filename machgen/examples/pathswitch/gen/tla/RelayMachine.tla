---- MODULE RelayMachine ----
\* The Relay session machine as a pure step operator.
\* Generated from machines/relay.yaml by tools/machgen. Do not edit:
\* change the definition and regenerate. The shipped C++ step function
\* is generated from the same definition.

EXTENDS Integers, Sequences

RelayStates == {"Idle", "BackendRegistered", "Bridged"}
RelayInitialState == "Idle"

RelayInitialVars == [relay_bridge |-> "idle"]

\* Every input field at its zero value. The model fills in the ones an
\* event defines with EXCEPT.
RelayNoInput == [none |-> 0]

RelayEvents == {"backend_register", "client_connect", "client_disconnect", "backend_disconnect", "recv_relay_resume"}

RelayTransitions == {"idle_backend_register", "backend_registered_client_connect", "bridged_client_disconnect", "bridged_recv_relay_resume", "backend_registered_backend_disconnect"}


\* One step. `fx` gives each effect's outcome and each extern's value.
\* The result says where the machine goes (next, vars), which commands it
\* emits in order (cmds), which transition was taken, and which effects
\* were consulted (ran).
RelayStep(state, v, event, msg, fx) ==
  CASE event = "backend_register" ->
        IF state \in {"Idle"} THEN
          [next |-> "BackendRegistered", vars |-> v, cmds |-> <<>>, transition |-> "idle_backend_register", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "client_connect" ->
        IF state \in {"BackendRegistered"} THEN
          [next |-> "Bridged", vars |-> [v EXCEPT !.relay_bridge = "active"], cmds |-> <<"bridge_streams">>, transition |-> "backend_registered_client_connect", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "client_disconnect" ->
        IF state \in {"Bridged"} THEN
          [next |-> "BackendRegistered", vars |-> [v EXCEPT !.relay_bridge = "idle"], cmds |-> <<"unbridge">>, transition |-> "bridged_client_disconnect", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "backend_disconnect" ->
        IF state \in {"BackendRegistered"} THEN
          [next |-> "Idle", vars |-> v, cmds |-> <<>>, transition |-> "backend_registered_backend_disconnect", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "recv_relay_resume" ->
        IF state \in {"Bridged"} THEN
          [next |-> "Bridged", vars |-> v, cmds |-> <<"rebridge_streams">>, transition |-> "bridged_recv_relay_resume", ran |-> <<>>, sends |-> <<[type |-> "relay_resumed"]>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]

====
