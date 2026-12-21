---- MODULE BackendMachine ----
\* The Backend session machine as a pure step operator.
\* Generated from machines/backend.yaml by tools/machgen. Do not edit:
\* change the definition and regenerate. The shipped C++ step function
\* is generated from the same definition.

EXTENDS Integers, Sequences

BackendStates == {"RelayConnected", "LANOffered", "LANActive", "RelayBackoff", "LANDegraded"}
BackendInitialState == "RelayConnected"

BackendInitialVars == [ping_failures |-> 0, backoff_level |-> 0, b_active_path |-> "relay", b_dispatcher_path |-> "relay", monitor_target |-> "none", b_lan_signal |-> "pending"]

\* Every input field at its zero value. The model fills in the ones an
\* event defines with EXCEPT.
BackendNoInput == [challenge_valid |-> FALSE, challenge_invalid |-> FALSE, lan_server_available |-> FALSE]

BackendEvents == {"lan_server_ready", "offer_timeout", "ping_tick", "ping_timeout", "backoff_expired", "lan_server_changed", "readvertise_tick", "recv_lan_verify", "recv_path_pong"}

BackendTransitions == {"relay_connected_lan_server_ready", "lanoffered_recv_lan_verify_challenge_valid", "lanoffered_recv_lan_verify_challenge_invalid", "lanoffered_offer_timeout", "lanactive_ping_tick", "lanactive_ping_timeout", "landegraded_ping_tick", "landegraded_recv_path_pong", "landegraded_ping_timeout_under_max_failures", "landegraded_ping_timeout_at_max_failures", "relay_backoff_backoff_expired", "relay_backoff_lan_server_changed", "relay_connected_readvertise_tick_lan_server_available"}


\* One step. `fx` gives each effect's outcome and each extern's value.
\* The result says where the machine goes (next, vars), which commands it
\* emits in order (cmds), which transition was taken, and which effects
\* were consulted (ran).
BackendStep(state, v, event, msg, fx) ==
  CASE event = "lan_server_ready" ->
        IF state \in {"RelayConnected"} THEN
          [next |-> "LANOffered", vars |-> v, cmds |-> <<>>, transition |-> "relay_connected_lan_server_ready", ran |-> <<>>, sends |-> <<[type |-> "lan_offer"]>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "offer_timeout" ->
        IF state \in {"LANOffered"} THEN
          [next |-> "RelayBackoff", vars |-> [v EXCEPT !.backoff_level = (IF ((LET z == (v.backoff_level + 1) IN IF z < 0 THEN (IF z >= (0 - 2147483647) THEN z ELSE IF z < (0 - 2^31) THEN (0 - 2^31) ELSE z) ELSE IF z <= 2147483647 THEN z ELSE IF z > (2^31 - 1) THEN (2^31 - 1) ELSE z) < 5) THEN (LET z == (v.backoff_level + 1) IN IF z < 0 THEN (IF z >= (0 - 2147483647) THEN z ELSE IF z < (0 - 2^31) THEN (0 - 2^31) ELSE z) ELSE IF z <= 2147483647 THEN z ELSE IF z > (2^31 - 1) THEN (2^31 - 1) ELSE z) ELSE 5)], cmds |-> <<>>, transition |-> "lanoffered_offer_timeout", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "ping_tick" ->
        IF state \in {"LANActive"} THEN
          [next |-> "LANActive", vars |-> v, cmds |-> <<>>, transition |-> "lanactive_ping_tick", ran |-> <<>>, sends |-> <<[type |-> "path_ping"]>>, args |-> <<>>, log |-> <<>>]
        ELSE
        IF state \in {"LANDegraded"} THEN
          [next |-> "LANDegraded", vars |-> v, cmds |-> <<>>, transition |-> "landegraded_ping_tick", ran |-> <<>>, sends |-> <<[type |-> "path_ping"]>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "ping_timeout" ->
        IF state \in {"LANActive"} THEN
          [next |-> "LANDegraded", vars |-> [v EXCEPT !.ping_failures = 1], cmds |-> <<>>, transition |-> "lanactive_ping_timeout", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        IF state \in {"LANDegraded"} /\ ((LET z == (v.ping_failures + 1) IN IF z < 0 THEN (IF z >= (0 - 2147483647) THEN z ELSE IF z < (0 - 2^31) THEN (0 - 2^31) ELSE z) ELSE IF z <= 2147483647 THEN z ELSE IF z > (2^31 - 1) THEN (2^31 - 1) ELSE z) < 3) THEN
          [next |-> "LANDegraded", vars |-> [v EXCEPT !.ping_failures = (LET z == (v.ping_failures + 1) IN IF z < 0 THEN (IF z >= (0 - 2147483647) THEN z ELSE IF z < (0 - 2^31) THEN (0 - 2^31) ELSE z) ELSE IF z <= 2147483647 THEN z ELSE IF z > (2^31 - 1) THEN (2^31 - 1) ELSE z)], cmds |-> <<>>, transition |-> "landegraded_ping_timeout_under_max_failures", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        IF state \in {"LANDegraded"} /\ ((LET z == (v.ping_failures + 1) IN IF z < 0 THEN (IF z >= (0 - 2147483647) THEN z ELSE IF z < (0 - 2^31) THEN (0 - 2^31) ELSE z) ELSE IF z <= 2147483647 THEN z ELSE IF z > (2^31 - 1) THEN (2^31 - 1) ELSE z) >= 3) THEN
          [next |-> "RelayBackoff", vars |-> [v EXCEPT !.backoff_level = (IF ((LET z == (v.backoff_level + 1) IN IF z < 0 THEN (IF z >= (0 - 2147483647) THEN z ELSE IF z < (0 - 2^31) THEN (0 - 2^31) ELSE z) ELSE IF z <= 2147483647 THEN z ELSE IF z > (2^31 - 1) THEN (2^31 - 1) ELSE z) < 5) THEN (LET z == (v.backoff_level + 1) IN IF z < 0 THEN (IF z >= (0 - 2147483647) THEN z ELSE IF z < (0 - 2^31) THEN (0 - 2^31) ELSE z) ELSE IF z <= 2147483647 THEN z ELSE IF z > (2^31 - 1) THEN (2^31 - 1) ELSE z) ELSE 5), !.b_active_path = "relay", !.monitor_target = "none", !.b_dispatcher_path = "relay", !.b_lan_signal = "pending", !.ping_failures = 0], cmds |-> <<"fallback_to_relay">>, transition |-> "landegraded_ping_timeout_at_max_failures", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "backoff_expired" ->
        IF state \in {"RelayBackoff"} THEN
          [next |-> "LANOffered", vars |-> v, cmds |-> <<>>, transition |-> "relay_backoff_backoff_expired", ran |-> <<>>, sends |-> <<[type |-> "lan_offer"]>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "lan_server_changed" ->
        IF state \in {"RelayBackoff"} THEN
          [next |-> "LANOffered", vars |-> [v EXCEPT !.backoff_level = 0], cmds |-> <<>>, transition |-> "relay_backoff_lan_server_changed", ran |-> <<>>, sends |-> <<[type |-> "lan_offer"]>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "readvertise_tick" ->
        IF state \in {"RelayConnected"} /\ msg.lan_server_available THEN
          [next |-> "LANOffered", vars |-> v, cmds |-> <<>>, transition |-> "relay_connected_readvertise_tick_lan_server_available", ran |-> <<>>, sends |-> <<[type |-> "lan_offer"]>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "recv_lan_verify" ->
        IF state \in {"LANOffered"} /\ msg.challenge_valid THEN
          [next |-> "LANActive", vars |-> [v EXCEPT !.ping_failures = 0, !.backoff_level = 0, !.b_active_path = "lan", !.monitor_target = "lan", !.b_dispatcher_path = "lan", !.b_lan_signal = "ready"], cmds |-> <<"activate_lan">>, transition |-> "lanoffered_recv_lan_verify_challenge_valid", ran |-> <<>>, sends |-> <<[type |-> "lan_confirm"]>>, args |-> <<>>, log |-> <<>>]
        ELSE
        IF state \in {"LANOffered"} /\ msg.challenge_invalid THEN
          [next |-> "RelayConnected", vars |-> v, cmds |-> <<>>, transition |-> "lanoffered_recv_lan_verify_challenge_invalid", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "recv_path_pong" ->
        IF state \in {"LANDegraded"} THEN
          [next |-> "LANActive", vars |-> [v EXCEPT !.ping_failures = 0], cmds |-> <<"reset_failures">>, transition |-> "landegraded_recv_path_pong", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "none", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]

====
