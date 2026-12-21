---- MODULE ClientMachine ----
\* The Client session machine as a pure step operator.
\* Generated from machines/client.yaml by tools/machgen. Do not edit:
\* change the definition and regenerate. The shipped C++ step function
\* is generated from the same definition.

EXTENDS Integers, Sequences

ClientStates == {"RelayConnected", "LANConnecting", "LANVerifying", "LANActive", "RelayFallback"}
ClientInitialState == "RelayConnected"

ClientInitialVars == [c_active_path |-> "relay", c_dispatcher_path |-> "relay", c_lan_signal |-> "pending"]

\* Every input field at its zero value. The model fills in the ones an
\* event defines with EXCEPT.
ClientNoInput == [lan_enabled |-> FALSE, lan_disabled |-> FALSE]

ClientEvents == {"lan_dial_ok", "lan_dial_failed", "verify_timeout", "lan_error", "relay_ok", "recv_lan_offer", "recv_lan_confirm", "recv_path_ping", "recv_relay_resumed"}

ClientTransitions == {"relay_connected_recv_lan_offer_lan_enabled", "relay_connected_recv_lan_offer_lan_disabled", "lanconnecting_lan_dial_ok", "lanconnecting_lan_dial_failed", "lanverifying_recv_lan_confirm", "lanverifying_verify_timeout", "lanactive_recv_path_ping", "lanactive_lan_error", "relay_fallback_relay_ok", "lanactive_recv_lan_offer_lan_enabled"}


\* One step. `fx` gives each effect's outcome and each extern's value.
\* The result says where the machine goes (next, vars), which commands it
\* emits in order (cmds), which transition was taken, and which effects
\* were consulted (ran).
ClientStep(state, v, event, msg, fx) ==
  CASE event = "lan_dial_ok" ->
        IF state \in {"LANConnecting"} THEN
          [next |-> "LANVerifying", vars |-> v, cmds |-> <<>>, transition |-> "lanconnecting_lan_dial_ok", ran |-> <<>>, sends |-> <<[type |-> "lan_verify"]>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "lan_dial_failed" ->
        IF state \in {"LANConnecting"} THEN
          [next |-> "RelayConnected", vars |-> v, cmds |-> <<>>, transition |-> "lanconnecting_lan_dial_failed", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "verify_timeout" ->
        IF state \in {"LANVerifying"} THEN
          [next |-> "RelayConnected", vars |-> [v EXCEPT !.c_dispatcher_path = "relay"], cmds |-> <<>>, transition |-> "lanverifying_verify_timeout", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "lan_error" ->
        IF state \in {"LANActive"} THEN
          [next |-> "RelayFallback", vars |-> [v EXCEPT !.c_active_path = "relay", !.c_dispatcher_path = "relay", !.c_lan_signal = "pending"], cmds |-> <<"fallback_to_relay">>, transition |-> "lanactive_lan_error", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "relay_ok" ->
        IF state \in {"RelayFallback"} THEN
          [next |-> "RelayConnected", vars |-> v, cmds |-> <<>>, transition |-> "relay_fallback_relay_ok", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "recv_lan_offer" ->
        IF state \in {"RelayConnected"} /\ msg.lan_enabled THEN
          [next |-> "LANConnecting", vars |-> v, cmds |-> <<"dial_lan">>, transition |-> "relay_connected_recv_lan_offer_lan_enabled", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        IF state \in {"RelayConnected"} /\ msg.lan_disabled THEN
          [next |-> "RelayConnected", vars |-> v, cmds |-> <<>>, transition |-> "relay_connected_recv_lan_offer_lan_disabled", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        IF state \in {"LANActive"} /\ msg.lan_enabled THEN
          [next |-> "LANConnecting", vars |-> v, cmds |-> <<"dial_lan">>, transition |-> "lanactive_recv_lan_offer_lan_enabled", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "recv_lan_confirm" ->
        IF state \in {"LANVerifying"} THEN
          [next |-> "LANActive", vars |-> [v EXCEPT !.c_active_path = "lan", !.c_dispatcher_path = "lan", !.c_lan_signal = "ready"], cmds |-> <<"activate_lan">>, transition |-> "lanverifying_recv_lan_confirm", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "recv_path_ping" ->
        IF state \in {"LANActive"} THEN
          [next |-> "LANActive", vars |-> v, cmds |-> <<>>, transition |-> "lanactive_recv_path_ping", ran |-> <<>>, sends |-> <<[type |-> "path_pong"]>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "recv_relay_resumed" ->
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]

====
