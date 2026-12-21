---- MODULE PathSwitchSystem ----
\* Generated from pathswitch.yaml by machgen. Do not edit.
\*
\* The roles' step operators joined by a network that delivers in any
\* order and may lose and repeat messages, with an environment that does
\* what the description's `system:` section says. Every effect outcome
\* is tried. `spent` counts what the network and the environment have
\* used of their budgets.

EXTENDS BackendMachine, ClientMachine, RelayMachine, Bags, TLC

VARIABLES Backend_state, Backend_v, Client_state, Client_v, Relay_state, Relay_v, net, spent

roles == <<Backend_state, Backend_v, Client_state, Client_v, Relay_state, Relay_v>>
vars == <<Backend_state, Backend_v, Client_state, Client_v, Relay_state, Relay_v, net, spent>>

RECURSIVE AddAll(_, _)
AddAll(bag, msgs) ==
    IF msgs = <<>> THEN bag ELSE AddAll(bag (+) SetToBag({Head(msgs)}), Tail(msgs))

\* The first time a run takes a transition, TLC says so. machgen reads that:
\* every transition must be taken by some run of the system, except the
\* ones marked unreachable, which none may take.
ASSUME \A i \in 1..28 : TLCSet(i, FALSE)
Taken(role, name, index) ==
    IF name \notin DOMAIN index \/ TLCGet(index[name]) THEN TRUE
    ELSE TLCSet(index[name], TRUE) /\ PrintT(<<"machgen taken", index[name]>>)

Init ==
    /\ Backend_state = BackendInitialState
    /\ Backend_v = BackendInitialVars
    /\ Client_state = ClientInitialState
    /\ Client_v = ClientInitialVars
    /\ Relay_state = RelayInitialState
    /\ Relay_v = RelayInitialVars
    /\ net = EmptyBag
    /\ spent = [none |-> 0]

Backend_Fx == [none |-> 0]

Backend_Taken == [relay_connected_lan_server_ready |-> 1, lanoffered_recv_lan_verify_challenge_valid |-> 2, lanoffered_recv_lan_verify_challenge_invalid |-> 3, lanoffered_offer_timeout |-> 4, lanactive_ping_tick |-> 5, lanactive_ping_timeout |-> 6, landegraded_ping_tick |-> 7, landegraded_recv_path_pong |-> 8, landegraded_ping_timeout_under_max_failures |-> 9, landegraded_ping_timeout_at_max_failures |-> 10, relay_backoff_backoff_expired |-> 11, relay_backoff_lan_server_changed |-> 12, relay_connected_readvertise_tick_lan_server_available |-> 13]

Backend_On_lan_server_ready(msg, rest) ==
    LET step == BackendStep(Backend_state, Backend_v, "lan_server_ready", msg, Backend_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Backend", step.transition, Backend_Taken)
    /\ Backend_state' = step.next
    /\ Backend_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Client_state, Client_v, Relay_state, Relay_v>>

Backend_On_offer_timeout(msg, rest) ==
    LET step == BackendStep(Backend_state, Backend_v, "offer_timeout", msg, Backend_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Backend", step.transition, Backend_Taken)
    /\ Backend_state' = step.next
    /\ Backend_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Client_state, Client_v, Relay_state, Relay_v>>

Backend_On_ping_tick(msg, rest) ==
    LET step == BackendStep(Backend_state, Backend_v, "ping_tick", msg, Backend_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Backend", step.transition, Backend_Taken)
    /\ Backend_state' = step.next
    /\ Backend_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Client_state, Client_v, Relay_state, Relay_v>>

Backend_On_ping_timeout(msg, rest) ==
    LET step == BackendStep(Backend_state, Backend_v, "ping_timeout", msg, Backend_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Backend", step.transition, Backend_Taken)
    /\ Backend_state' = step.next
    /\ Backend_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Client_state, Client_v, Relay_state, Relay_v>>

Backend_On_backoff_expired(msg, rest) ==
    LET step == BackendStep(Backend_state, Backend_v, "backoff_expired", msg, Backend_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Backend", step.transition, Backend_Taken)
    /\ Backend_state' = step.next
    /\ Backend_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Client_state, Client_v, Relay_state, Relay_v>>

Backend_On_lan_server_changed(msg, rest) ==
    LET step == BackendStep(Backend_state, Backend_v, "lan_server_changed", msg, Backend_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Backend", step.transition, Backend_Taken)
    /\ Backend_state' = step.next
    /\ Backend_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Client_state, Client_v, Relay_state, Relay_v>>

Backend_On_readvertise_tick(msg, rest) ==
    \E m_lan_server_available \in BOOLEAN :
      LET step == BackendStep(Backend_state, Backend_v, "readvertise_tick", [msg EXCEPT !.lan_server_available = m_lan_server_available], Backend_Fx) IN
      /\ step.transition /= "none"
      /\ Taken("Backend", step.transition, Backend_Taken)
      /\ Backend_state' = step.next
      /\ Backend_v' = step.vars
      /\ net' = AddAll(rest, step.sends)
      /\ UNCHANGED <<Client_state, Client_v, Relay_state, Relay_v>>

Backend_On_recv_lan_verify(msg, rest) ==
    \E m_challenge_valid \in BOOLEAN, m_challenge_invalid \in BOOLEAN :
      LET step == BackendStep(Backend_state, Backend_v, "recv_lan_verify", [msg EXCEPT !.challenge_valid = m_challenge_valid, !.challenge_invalid = m_challenge_invalid], Backend_Fx) IN
      /\ step.transition /= "none"
      /\ Taken("Backend", step.transition, Backend_Taken)
      /\ Backend_state' = step.next
      /\ Backend_v' = step.vars
      /\ net' = AddAll(rest, step.sends)
      /\ UNCHANGED <<Client_state, Client_v, Relay_state, Relay_v>>

Backend_On_recv_path_pong(msg, rest) ==
    LET step == BackendStep(Backend_state, Backend_v, "recv_path_pong", msg, Backend_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Backend", step.transition, Backend_Taken)
    /\ Backend_state' = step.next
    /\ Backend_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Client_state, Client_v, Relay_state, Relay_v>>

Client_Fx == [none |-> 0]

Client_Taken == [relay_connected_recv_lan_offer_lan_enabled |-> 14, relay_connected_recv_lan_offer_lan_disabled |-> 15, lanconnecting_lan_dial_ok |-> 16, lanconnecting_lan_dial_failed |-> 17, lanverifying_recv_lan_confirm |-> 18, lanverifying_verify_timeout |-> 19, lanactive_recv_path_ping |-> 20, lanactive_lan_error |-> 21, relay_fallback_relay_ok |-> 22, lanactive_recv_lan_offer_lan_enabled |-> 23]

Client_On_lan_dial_ok(msg, rest) ==
    LET step == ClientStep(Client_state, Client_v, "lan_dial_ok", msg, Client_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Client", step.transition, Client_Taken)
    /\ Client_state' = step.next
    /\ Client_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Backend_state, Backend_v, Relay_state, Relay_v>>

Client_On_lan_dial_failed(msg, rest) ==
    LET step == ClientStep(Client_state, Client_v, "lan_dial_failed", msg, Client_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Client", step.transition, Client_Taken)
    /\ Client_state' = step.next
    /\ Client_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Backend_state, Backend_v, Relay_state, Relay_v>>

Client_On_verify_timeout(msg, rest) ==
    LET step == ClientStep(Client_state, Client_v, "verify_timeout", msg, Client_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Client", step.transition, Client_Taken)
    /\ Client_state' = step.next
    /\ Client_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Backend_state, Backend_v, Relay_state, Relay_v>>

Client_On_lan_error(msg, rest) ==
    LET step == ClientStep(Client_state, Client_v, "lan_error", msg, Client_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Client", step.transition, Client_Taken)
    /\ Client_state' = step.next
    /\ Client_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Backend_state, Backend_v, Relay_state, Relay_v>>

Client_On_relay_ok(msg, rest) ==
    LET step == ClientStep(Client_state, Client_v, "relay_ok", msg, Client_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Client", step.transition, Client_Taken)
    /\ Client_state' = step.next
    /\ Client_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Backend_state, Backend_v, Relay_state, Relay_v>>

Client_On_recv_lan_offer(msg, rest) ==
    \E m_lan_enabled \in BOOLEAN, m_lan_disabled \in BOOLEAN :
      LET step == ClientStep(Client_state, Client_v, "recv_lan_offer", [msg EXCEPT !.lan_enabled = m_lan_enabled, !.lan_disabled = m_lan_disabled], Client_Fx) IN
      /\ step.transition /= "none"
      /\ Taken("Client", step.transition, Client_Taken)
      /\ Client_state' = step.next
      /\ Client_v' = step.vars
      /\ net' = AddAll(rest, step.sends)
      /\ UNCHANGED <<Backend_state, Backend_v, Relay_state, Relay_v>>

Client_On_recv_lan_confirm(msg, rest) ==
    LET step == ClientStep(Client_state, Client_v, "recv_lan_confirm", msg, Client_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Client", step.transition, Client_Taken)
    /\ Client_state' = step.next
    /\ Client_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Backend_state, Backend_v, Relay_state, Relay_v>>

Client_On_recv_path_ping(msg, rest) ==
    LET step == ClientStep(Client_state, Client_v, "recv_path_ping", msg, Client_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Client", step.transition, Client_Taken)
    /\ Client_state' = step.next
    /\ Client_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Backend_state, Backend_v, Relay_state, Relay_v>>

Client_On_recv_relay_resumed(msg, rest) ==
    LET step == ClientStep(Client_state, Client_v, "recv_relay_resumed", msg, Client_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Client", step.transition, Client_Taken)
    /\ Client_state' = step.next
    /\ Client_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Backend_state, Backend_v, Relay_state, Relay_v>>

Relay_Fx == [none |-> 0]

Relay_Taken == [idle_backend_register |-> 24, backend_registered_client_connect |-> 25, bridged_client_disconnect |-> 26, bridged_recv_relay_resume |-> 27, backend_registered_backend_disconnect |-> 28]

Relay_On_backend_register(msg, rest) ==
    LET step == RelayStep(Relay_state, Relay_v, "backend_register", msg, Relay_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Relay", step.transition, Relay_Taken)
    /\ Relay_state' = step.next
    /\ Relay_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Backend_state, Backend_v, Client_state, Client_v>>

Relay_On_client_connect(msg, rest) ==
    LET step == RelayStep(Relay_state, Relay_v, "client_connect", msg, Relay_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Relay", step.transition, Relay_Taken)
    /\ Relay_state' = step.next
    /\ Relay_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Backend_state, Backend_v, Client_state, Client_v>>

Relay_On_client_disconnect(msg, rest) ==
    LET step == RelayStep(Relay_state, Relay_v, "client_disconnect", msg, Relay_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Relay", step.transition, Relay_Taken)
    /\ Relay_state' = step.next
    /\ Relay_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Backend_state, Backend_v, Client_state, Client_v>>

Relay_On_backend_disconnect(msg, rest) ==
    LET step == RelayStep(Relay_state, Relay_v, "backend_disconnect", msg, Relay_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Relay", step.transition, Relay_Taken)
    /\ Relay_state' = step.next
    /\ Relay_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Backend_state, Backend_v, Client_state, Client_v>>

Relay_On_recv_relay_resume(msg, rest) ==
    LET step == RelayStep(Relay_state, Relay_v, "recv_relay_resume", msg, Relay_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Relay", step.transition, Relay_Taken)
    /\ Relay_state' = step.next
    /\ Relay_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Backend_state, Backend_v, Client_state, Client_v>>

\* One step of the system. A patient timer runs out only when nothing is in
\* flight, which is a timeout long enough to mean a loss.
Step(patient) ==
    \* lan_offer: Backend to Client
    \/ \E m \in BagToSet(net) :
         /\ m.type = "lan_offer"
         /\ Client_On_recv_lan_offer(ClientNoInput, net (-) SetToBag({m}))
         /\ UNCHANGED spent
    \* lan_verify: Client to Backend
    \/ \E m \in BagToSet(net) :
         /\ m.type = "lan_verify"
         /\ Backend_On_recv_lan_verify(BackendNoInput, net (-) SetToBag({m}))
         /\ UNCHANGED spent
    \* lan_confirm: Backend to Client
    \/ \E m \in BagToSet(net) :
         /\ m.type = "lan_confirm"
         /\ Client_On_recv_lan_confirm(ClientNoInput, net (-) SetToBag({m}))
         /\ UNCHANGED spent
    \* path_ping: Backend to Client
    \/ \E m \in BagToSet(net) :
         /\ m.type = "path_ping"
         /\ Client_On_recv_path_ping(ClientNoInput, net (-) SetToBag({m}))
         /\ UNCHANGED spent
    \* path_pong: Client to Backend
    \/ \E m \in BagToSet(net) :
         /\ m.type = "path_pong"
         /\ Backend_On_recv_path_pong(BackendNoInput, net (-) SetToBag({m}))
         /\ UNCHANGED spent
    \* relay_resume: Client to Relay
    \/ \E m \in BagToSet(net) :
         /\ m.type = "relay_resume"
         /\ Relay_On_recv_relay_resume(RelayNoInput, net (-) SetToBag({m}))
         /\ UNCHANGED spent
    \* relay_resumed: Relay to Client
    \/ \E m \in BagToSet(net) :
         /\ m.type = "relay_resumed"
         /\ Client_On_recv_relay_resumed(ClientNoInput, net (-) SetToBag({m}))
         /\ UNCHANGED spent
    \* backend_lan_server_ready
    \/ /\ Backend_On_lan_server_ready(BackendNoInput, net)
       /\ UNCHANGED spent
    \* backend_offer_timeout
    \/ /\ Backend_On_offer_timeout(BackendNoInput, net)
       /\ UNCHANGED spent
    \* backend_ping_tick
    \/ /\ Backend_On_ping_tick(BackendNoInput, net)
       /\ UNCHANGED spent
    \* backend_ping_timeout
    \/ /\ Backend_On_ping_timeout(BackendNoInput, net)
       /\ UNCHANGED spent
    \* backend_backoff_expired
    \/ /\ Backend_On_backoff_expired(BackendNoInput, net)
       /\ UNCHANGED spent
    \* backend_lan_server_changed
    \/ /\ Backend_On_lan_server_changed(BackendNoInput, net)
       /\ UNCHANGED spent
    \* backend_readvertise_tick
    \/ /\ Backend_On_readvertise_tick(BackendNoInput, net)
       /\ UNCHANGED spent
    \* client_lan_dial_ok
    \/ /\ Client_On_lan_dial_ok(ClientNoInput, net)
       /\ UNCHANGED spent
    \* client_lan_dial_failed
    \/ /\ Client_On_lan_dial_failed(ClientNoInput, net)
       /\ UNCHANGED spent
    \* client_verify_timeout
    \/ /\ Client_On_verify_timeout(ClientNoInput, net)
       /\ UNCHANGED spent
    \* client_lan_error
    \/ /\ Client_On_lan_error(ClientNoInput, net)
       /\ UNCHANGED spent
    \* client_relay_ok
    \/ /\ Client_On_relay_ok(ClientNoInput, net)
       /\ UNCHANGED spent
    \* relay_backend_register
    \/ /\ Relay_On_backend_register(RelayNoInput, net)
       /\ UNCHANGED spent
    \* relay_client_connect
    \/ /\ Relay_On_client_connect(RelayNoInput, net)
       /\ UNCHANGED spent
    \* relay_client_disconnect
    \/ /\ Relay_On_client_disconnect(RelayNoInput, net)
       /\ UNCHANGED spent
    \* relay_backend_disconnect
    \/ /\ Relay_On_backend_disconnect(RelayNoInput, net)
       /\ UNCHANGED spent

Next == Step(FALSE)

Spec == Init /\ [][Next]_vars

\* With patient timers, and never stopping while a step is possible.
PatientSpec == Init /\ [][Step(TRUE)]_vars /\ WF_vars(Step(TRUE))

\* Nothing is in flight, no timer is running and the environment owes
\* nothing: the system stays as it is until the world acts again.
Quiet ==
    /\ net = EmptyBag

\* Messages in flight are followed this far.
Capacity == BagCardinality(net) <= 3

\* Each endpoint's traffic flows through exactly one valid path
Inv_PathConsistency ==
    (((Backend_v.b_active_path = "relay") \/ (Backend_v.b_active_path = "lan")) /\ ((Client_v.c_active_path = "relay") \/ (Client_v.c_active_path = "lan")))

\* Backoff level never exceeds the cap
Inv_BackoffBounded ==
    (Backend_v.backoff_level <= 5)

\* Successful LAN establishment resets the backoff level
Inv_BackoffResetsOnSuccess ==
    (~((Backend_state = "LANActive")) \/ (Backend_v.backoff_level = 0))

\* Each endpoint's datagram dispatcher is always reading from a valid path
Inv_DispatcherAlwaysBound ==
    (((Backend_v.b_dispatcher_path = "relay") \/ (Backend_v.b_dispatcher_path = "lan")) /\ ((Client_v.c_dispatcher_path = "relay") \/ (Client_v.c_dispatcher_path = "lan")))

\* When an endpoint's LAN path is active, its dispatcher reads from LAN
Inv_DispatcherMatchesActivePath ==
    ((~((Backend_state = "LANActive")) \/ (Backend_v.b_dispatcher_path = "lan")) /\ (~((Client_state = "LANActive")) \/ (Client_v.c_dispatcher_path = "lan")))

\* After an endpoint falls back, its dispatcher reads from relay
Inv_DispatcherRelayOnFallback ==
    ((~((Backend_state = "RelayBackoff")) \/ (Backend_v.b_dispatcher_path = "relay")) /\ (~((Client_state = "RelayFallback")) \/ (Client_v.c_dispatcher_path = "relay")))

\* Health monitor only pings when LAN is active or degraded
Inv_MonitorOnlyWhenLANActive ==
    (~((Backend_v.monitor_target = "lan")) \/ ((Backend_state = "LANActive") \/ (Backend_state = "LANDegraded")))

\* Health monitor stops on fallback
Inv_MonitorOffOnFallback ==
    (~((Backend_state = "RelayBackoff")) \/ (Backend_v.monitor_target = "none"))

\* The backend's LANReady signal is only "ready" when LAN is its active path
Inv_LANSignalReady ==
    (~(((Backend_state = "LANActive") /\ (Backend_v.b_lan_signal = "ready"))) \/ (Backend_v.b_active_path = "lan"))

\* An endpoint's LANReady signal resets to pending when it falls back
Inv_LANSignalPendingOnFallback ==
    ((~((Backend_state = "RelayBackoff")) \/ (Backend_v.b_lan_signal = "pending")) /\ (~((Client_state = "RelayFallback")) \/ (Client_v.c_lan_signal = "pending")))

====
