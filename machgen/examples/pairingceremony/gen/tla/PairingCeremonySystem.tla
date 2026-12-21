---- MODULE PairingCeremonySystem ----
\* Generated from pairingceremony.yaml by machgen. Do not edit.
\*
\* The roles' step operators joined by a network that delivers in any
\* order and may lose and repeat messages, with an environment that does
\* what the description's `system:` section says. Every effect outcome
\* is tried. `spent` counts what the network and the environment have
\* used of their budgets.

EXTENDS ResponderMachine, InitiatorMachine, Bags, TLC

VARIABLES Responder_state, Responder_v, Initiator_state, Initiator_v, net, spent

roles == <<Responder_state, Responder_v, Initiator_state, Initiator_v>>
vars == <<Responder_state, Responder_v, Initiator_state, Initiator_v, net, spent>>

RECURSIVE AddAll(_, _)
AddAll(bag, msgs) ==
    IF msgs = <<>> THEN bag ELSE AddAll(bag (+) SetToBag({Head(msgs)}), Tail(msgs))

\* The first time a run takes a transition, TLC says so. machgen reads that:
\* every transition must be taken by some run of the system, except the
\* ones marked unreachable, which none may take.
ASSUME \A i \in 1..25 : TLCSet(i, FALSE)
Taken(role, name, index) ==
    IF name \notin DOMAIN index \/ TLCGet(index[name]) THEN TRUE
    ELSE TLCSet(index[name], TRUE) /\ PrintT(<<"machgen taken", index[name]>>)

Init ==
    /\ Responder_state = ResponderInitialState
    /\ Responder_v = ResponderInitialVars
    /\ Initiator_state = InitiatorInitialState
    /\ Initiator_v = InitiatorInitialVars
    /\ net = EmptyBag
    /\ spent = [none |-> 0]

Responder_Fx == [none |-> 0]

Responder_Taken == [idle_pair_begin |-> 1, registering_relay_relay_registered |-> 2, waiting_for_message1_recv_message1 |-> 3, awaiting_confirm_recv_confirm |-> 4, awaiting_user_verdict_user_accept |-> 5, awaiting_user_verdict_user_reject |-> 6, awaiting_peer_verdict_recv_accept_to_responder |-> 7, awaiting_peer_verdict_recv_reject_to_responder |-> 8, registering_relay_abort |-> 9, waiting_for_message1_abort |-> 10, awaiting_confirm_abort |-> 11, awaiting_user_verdict_abort |-> 12, awaiting_peer_verdict_abort |-> 13]

Responder_On_pair_begin(msg, rest) ==
    LET step == ResponderStep(Responder_state, Responder_v, "pair_begin", msg, Responder_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Responder", step.transition, Responder_Taken)
    /\ Responder_state' = step.next
    /\ Responder_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Initiator_state, Initiator_v>>

Responder_On_relay_registered(msg, rest) ==
    LET step == ResponderStep(Responder_state, Responder_v, "relay_registered", msg, Responder_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Responder", step.transition, Responder_Taken)
    /\ Responder_state' = step.next
    /\ Responder_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Initiator_state, Initiator_v>>

Responder_On_user_accept(msg, rest) ==
    LET step == ResponderStep(Responder_state, Responder_v, "user_accept", msg, Responder_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Responder", step.transition, Responder_Taken)
    /\ Responder_state' = step.next
    /\ Responder_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Initiator_state, Initiator_v>>

Responder_On_user_reject(msg, rest) ==
    LET step == ResponderStep(Responder_state, Responder_v, "user_reject", msg, Responder_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Responder", step.transition, Responder_Taken)
    /\ Responder_state' = step.next
    /\ Responder_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Initiator_state, Initiator_v>>

Responder_On_abort(msg, rest) ==
    LET step == ResponderStep(Responder_state, Responder_v, "abort", msg, Responder_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Responder", step.transition, Responder_Taken)
    /\ Responder_state' = step.next
    /\ Responder_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Initiator_state, Initiator_v>>

Responder_On_recv_message1(msg, rest) ==
    LET step == ResponderStep(Responder_state, Responder_v, "recv_message1", msg, Responder_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Responder", step.transition, Responder_Taken)
    /\ Responder_state' = step.next
    /\ Responder_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Initiator_state, Initiator_v>>

Responder_On_recv_confirm(msg, rest) ==
    LET step == ResponderStep(Responder_state, Responder_v, "recv_confirm", msg, Responder_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Responder", step.transition, Responder_Taken)
    /\ Responder_state' = step.next
    /\ Responder_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Initiator_state, Initiator_v>>

Responder_On_recv_accept_to_responder(msg, rest) ==
    LET step == ResponderStep(Responder_state, Responder_v, "recv_accept_to_responder", msg, Responder_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Responder", step.transition, Responder_Taken)
    /\ Responder_state' = step.next
    /\ Responder_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Initiator_state, Initiator_v>>

Responder_On_recv_reject_to_responder(msg, rest) ==
    LET step == ResponderStep(Responder_state, Responder_v, "recv_reject_to_responder", msg, Responder_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Responder", step.transition, Responder_Taken)
    /\ Responder_state' = step.next
    /\ Responder_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Initiator_state, Initiator_v>>

Initiator_Fx == [none |-> 0]

Initiator_Taken == [idle_token_accepted |-> 14, idle_abort |-> 15, connecting_relay_relay_connected |-> 16, awaiting_message2_recv_message2 |-> 17, awaiting_user_verdict_user_accept |-> 18, awaiting_user_verdict_user_reject |-> 19, awaiting_peer_verdict_recv_accept_to_initiator |-> 20, awaiting_peer_verdict_recv_reject_to_initiator |-> 21, connecting_relay_abort |-> 22, awaiting_message2_abort |-> 23, awaiting_user_verdict_abort |-> 24, awaiting_peer_verdict_abort |-> 25]

Initiator_On_token_accepted(msg, rest) ==
    LET step == InitiatorStep(Initiator_state, Initiator_v, "token_accepted", msg, Initiator_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Initiator", step.transition, Initiator_Taken)
    /\ Initiator_state' = step.next
    /\ Initiator_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Responder_state, Responder_v>>

Initiator_On_abort(msg, rest) ==
    LET step == InitiatorStep(Initiator_state, Initiator_v, "abort", msg, Initiator_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Initiator", step.transition, Initiator_Taken)
    /\ Initiator_state' = step.next
    /\ Initiator_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Responder_state, Responder_v>>

Initiator_On_relay_connected(msg, rest) ==
    LET step == InitiatorStep(Initiator_state, Initiator_v, "relay_connected", msg, Initiator_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Initiator", step.transition, Initiator_Taken)
    /\ Initiator_state' = step.next
    /\ Initiator_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Responder_state, Responder_v>>

Initiator_On_user_accept(msg, rest) ==
    LET step == InitiatorStep(Initiator_state, Initiator_v, "user_accept", msg, Initiator_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Initiator", step.transition, Initiator_Taken)
    /\ Initiator_state' = step.next
    /\ Initiator_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Responder_state, Responder_v>>

Initiator_On_user_reject(msg, rest) ==
    LET step == InitiatorStep(Initiator_state, Initiator_v, "user_reject", msg, Initiator_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Initiator", step.transition, Initiator_Taken)
    /\ Initiator_state' = step.next
    /\ Initiator_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Responder_state, Responder_v>>

Initiator_On_recv_message2(msg, rest) ==
    LET step == InitiatorStep(Initiator_state, Initiator_v, "recv_message2", msg, Initiator_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Initiator", step.transition, Initiator_Taken)
    /\ Initiator_state' = step.next
    /\ Initiator_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Responder_state, Responder_v>>

Initiator_On_recv_accept_to_initiator(msg, rest) ==
    LET step == InitiatorStep(Initiator_state, Initiator_v, "recv_accept_to_initiator", msg, Initiator_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Initiator", step.transition, Initiator_Taken)
    /\ Initiator_state' = step.next
    /\ Initiator_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Responder_state, Responder_v>>

Initiator_On_recv_reject_to_initiator(msg, rest) ==
    LET step == InitiatorStep(Initiator_state, Initiator_v, "recv_reject_to_initiator", msg, Initiator_Fx) IN
    /\ step.transition /= "none"
    /\ Taken("Initiator", step.transition, Initiator_Taken)
    /\ Initiator_state' = step.next
    /\ Initiator_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Responder_state, Responder_v>>

\* One step of the system. A patient timer runs out only when nothing is in
\* flight, which is a timeout long enough to mean a loss.
Step(patient) ==
    \* message1: Initiator to Responder
    \/ \E m \in BagToSet(net) :
         /\ m.type = "message1"
         /\ Responder_On_recv_message1(ResponderNoInput, net (-) SetToBag({m}))
         /\ UNCHANGED spent
    \* message2: Responder to Initiator
    \/ \E m \in BagToSet(net) :
         /\ m.type = "message2"
         /\ Initiator_On_recv_message2(InitiatorNoInput, net (-) SetToBag({m}))
         /\ UNCHANGED spent
    \* confirm: Initiator to Responder
    \/ \E m \in BagToSet(net) :
         /\ m.type = "confirm"
         /\ Responder_On_recv_confirm(ResponderNoInput, net (-) SetToBag({m}))
         /\ UNCHANGED spent
    \* accept_to_initiator: Responder to Initiator
    \/ \E m \in BagToSet(net) :
         /\ m.type = "accept_to_initiator"
         /\ Initiator_On_recv_accept_to_initiator(InitiatorNoInput, net (-) SetToBag({m}))
         /\ UNCHANGED spent
    \* reject_to_initiator: Responder to Initiator
    \/ \E m \in BagToSet(net) :
         /\ m.type = "reject_to_initiator"
         /\ Initiator_On_recv_reject_to_initiator(InitiatorNoInput, net (-) SetToBag({m}))
         /\ UNCHANGED spent
    \* accept_to_responder: Initiator to Responder
    \/ \E m \in BagToSet(net) :
         /\ m.type = "accept_to_responder"
         /\ Responder_On_recv_accept_to_responder(ResponderNoInput, net (-) SetToBag({m}))
         /\ UNCHANGED spent
    \* reject_to_responder: Initiator to Responder
    \/ \E m \in BagToSet(net) :
         /\ m.type = "reject_to_responder"
         /\ Responder_On_recv_reject_to_responder(ResponderNoInput, net (-) SetToBag({m}))
         /\ UNCHANGED spent
    \* responder_pair_begin
    \/ /\ Responder_On_pair_begin(ResponderNoInput, net)
       /\ UNCHANGED spent
    \* responder_relay_registered
    \/ /\ Responder_On_relay_registered(ResponderNoInput, net)
       /\ UNCHANGED spent
    \* responder_user_accept
    \/ /\ Responder_On_user_accept(ResponderNoInput, net)
       /\ UNCHANGED spent
    \* responder_user_reject
    \/ /\ Responder_On_user_reject(ResponderNoInput, net)
       /\ UNCHANGED spent
    \* responder_abort
    \/ /\ Responder_On_abort(ResponderNoInput, net)
       /\ UNCHANGED spent
    \* initiator_token_accepted
    \/ /\ Initiator_On_token_accepted(InitiatorNoInput, net)
       /\ UNCHANGED spent
    \* initiator_abort
    \/ /\ Initiator_On_abort(InitiatorNoInput, net)
       /\ UNCHANGED spent
    \* initiator_relay_connected
    \/ /\ Initiator_On_relay_connected(InitiatorNoInput, net)
       /\ UNCHANGED spent
    \* initiator_user_accept
    \/ /\ Initiator_On_user_accept(InitiatorNoInput, net)
       /\ UNCHANGED spent
    \* initiator_user_reject
    \/ /\ Initiator_On_user_reject(InitiatorNoInput, net)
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

\* A side stores a record only if its own user and the peer's user both
\* accepted.
Inv_PairedRequiresBothAccepts ==
    ((~((Responder_state = "Paired")) \/ ((Responder_v.responder_verdict = "accept") /\ (Initiator_v.initiator_verdict = "accept"))) /\ (~((Initiator_state = "Paired")) \/ ((Initiator_v.initiator_verdict = "accept") /\ (Responder_v.responder_verdict = "accept"))))

\* A reject verdict on either side means neither side stores a record.
Inv_RejectStoresNothing ==
    (~(((Responder_v.responder_verdict = "reject") \/ (Initiator_v.initiator_verdict = "reject"))) \/ ((Responder_state /= "Paired") /\ (Initiator_state /= "Paired")))

====
