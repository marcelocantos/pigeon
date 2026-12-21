---- MODULE RoundsSystem ----
\* Generated from rounds.yaml by machgen. Do not edit.
\*
\* The roles' step operators joined by a network that delivers in any
\* order and may lose and repeat messages, with an environment that does
\* what the description's `system:` section says. Every effect outcome
\* is tried. `spent` counts what the network and the environment have
\* used of their budgets.

EXTENDS AskerMachine, AnswererMachine, Bags, TLC

VARIABLES Asker_state, Asker_v, Answerer_state, Answerer_v, net, spent

roles == <<Asker_state, Asker_v, Answerer_state, Answerer_v>>
vars == <<Asker_state, Asker_v, Answerer_state, Answerer_v, net, spent>>

RECURSIVE AddAll(_, _)
AddAll(bag, msgs) ==
    IF msgs = <<>> THEN bag ELSE AddAll(bag (+) SetToBag({Head(msgs)}), Tail(msgs))

\* The first time a run takes a transition, TLC says so. machgen reads that:
\* every transition must be taken by some run of the system, except the
\* ones marked unreachable, which none may take.
ASSUME \A i \in 1..20 : TLCSet(i, FALSE)
Taken(role, name, index) ==
    IF name \notin DOMAIN index \/ TLCGet(index[name]) THEN TRUE
    ELSE TLCSet(index[name], TRUE) /\ PrintT(<<"machgen taken", index[name]>>)

\* The oldest version each message exists at.
MsgSince(type) ==
    CASE type = "version_refusal" -> 10
      [] OTHER -> 9

Init ==
    /\ Asker_state = AskerInitialState
    /\ \E c_wire_version \in {10, 9} :
        Asker_v = [AskerInitialVars EXCEPT !.wire_version = c_wire_version]
    /\ Answerer_state = AnswererInitialState
    /\ \E c_max_proto \in {10, 9} :
        Answerer_v = [AnswererInitialVars EXCEPT !.max_proto = c_max_proto]
    /\ net = EmptyBag
    /\ spent = [lose |-> 0, duplicate |-> 0, link_cut |-> 0, schema_change |-> 0]

Asker_Fx == [fresh_round |-> (LET z == (Asker_v.round + 1) IN IF z < 0 THEN 0 ELSE IF z <= 2147483647 THEN z ELSE IF z > (2^64 - 1) THEN (2^64 - 1) ELSE z)]

Asker_Taken == [retry_fired_unarmed |-> 1, link_started |-> 2, definition_old |-> 3, definition_adopted |-> 4, answer_stale |-> 5, answer_applied |-> 6, answer_unexpected |-> 7, refusal_stale |-> 8, refusal_wait |-> 9, refusal_unexpected |-> 10, unsupported_stale |-> 11, unsupported_fall_back |-> 12, unsupported_at_base |-> 13, unsupported_unexpected |-> 14, retry_round |-> 15, retry_not_asking |-> 16]

Asker_On_link_up(msg, rest) ==
    LET step == AskerStep(Asker_state, Asker_v, "link_up", msg, Asker_Fx) IN
    /\ Assert(\A i \in DOMAIN step.sends :
              /\ step.sends[i].proto >= MsgSince(step.sends[i].type)
              /\ step.sends[i].proto <= 10,
              <<"a message is sent at a version it does not exist at", "link_up", step>>)
    /\ Taken("Asker", step.transition, Asker_Taken)
    /\ Asker_state' = step.next
    /\ Asker_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Answerer_state, Answerer_v>>

Asker_On_definition_arrived(msg, rest) ==
    LET step == AskerStep(Asker_state, Asker_v, "definition_arrived", msg, Asker_Fx) IN
    /\ Assert(\A i \in DOMAIN step.sends :
              /\ step.sends[i].proto >= MsgSince(step.sends[i].type)
              /\ step.sends[i].proto <= 10,
              <<"a message is sent at a version it does not exist at", "definition_arrived", step>>)
    /\ Taken("Asker", step.transition, Asker_Taken)
    /\ Asker_state' = step.next
    /\ Asker_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Answerer_state, Answerer_v>>

Asker_On_recv_round_answer(msg, rest) ==
    LET step == AskerStep(Asker_state, Asker_v, "recv_round_answer", msg, Asker_Fx) IN
    /\ Assert(\A i \in DOMAIN step.sends :
              /\ step.sends[i].proto >= MsgSince(step.sends[i].type)
              /\ step.sends[i].proto <= 10,
              <<"a message is sent at a version it does not exist at", "recv_round_answer", step>>)
    /\ Taken("Asker", step.transition, Asker_Taken)
    /\ Asker_state' = step.next
    /\ Asker_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Answerer_state, Answerer_v>>

Asker_On_recv_version_refusal(msg, rest) ==
    LET step == AskerStep(Asker_state, Asker_v, "recv_version_refusal", msg, Asker_Fx) IN
    /\ Assert(\A i \in DOMAIN step.sends :
              /\ step.sends[i].proto >= MsgSince(step.sends[i].type)
              /\ step.sends[i].proto <= 10,
              <<"a message is sent at a version it does not exist at", "recv_version_refusal", step>>)
    /\ Taken("Asker", step.transition, Asker_Taken)
    /\ Asker_state' = step.next
    /\ Asker_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Answerer_state, Answerer_v>>

Asker_On_recv_unsupported(msg, rest) ==
    LET step == AskerStep(Asker_state, Asker_v, "recv_unsupported", msg, Asker_Fx) IN
    /\ Assert(\A i \in DOMAIN step.sends :
              /\ step.sends[i].proto >= MsgSince(step.sends[i].type)
              /\ step.sends[i].proto <= 10,
              <<"a message is sent at a version it does not exist at", "recv_unsupported", step>>)
    /\ Taken("Asker", step.transition, Asker_Taken)
    /\ Asker_state' = step.next
    /\ Asker_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Answerer_state, Answerer_v>>

Asker_On_retry_fired(msg, rest) ==
    LET step == AskerStep(Asker_state, Asker_v, "retry_fired", msg, Asker_Fx) IN
    /\ Assert(\A i \in DOMAIN step.sends :
              /\ step.sends[i].proto >= MsgSince(step.sends[i].type)
              /\ step.sends[i].proto <= 10,
              <<"a message is sent at a version it does not exist at", "retry_fired", step>>)
    /\ Taken("Asker", step.transition, Asker_Taken)
    /\ Asker_state' = step.next
    /\ Asker_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Answerer_state, Answerer_v>>

Answerer_Fx == [none |-> 0]

Answerer_Taken == [schema_moved |-> 17, request_too_new |-> 18, request_at_another_version |-> 19, request_answered |-> 20]

Answerer_On_schema_changed(msg, rest) ==
    LET step == AnswererStep(Answerer_state, Answerer_v, "schema_changed", msg, Answerer_Fx) IN
    /\ Assert(\A i \in DOMAIN step.sends :
              /\ step.sends[i].proto >= MsgSince(step.sends[i].type)
              /\ step.sends[i].proto <= 10,
              <<"a message is sent at a version it does not exist at", "schema_changed", step>>)
    /\ Taken("Answerer", step.transition, Answerer_Taken)
    /\ Answerer_state' = step.next
    /\ Answerer_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Asker_state, Asker_v>>

Answerer_On_recv_round_request(msg, rest) ==
    LET step == AnswererStep(Answerer_state, Answerer_v, "recv_round_request", msg, Answerer_Fx) IN
    /\ Assert(\A i \in DOMAIN step.sends :
              /\ step.sends[i].proto >= MsgSince(step.sends[i].type)
              /\ step.sends[i].proto <= 10,
              <<"a message is sent at a version it does not exist at", "recv_round_request", step>>)
    /\ Taken("Answerer", step.transition, Answerer_Taken)
    /\ Answerer_state' = step.next
    /\ Answerer_v' = step.vars
    /\ net' = AddAll(rest, step.sends)
    /\ UNCHANGED <<Asker_state, Asker_v>>

\* One step of the system. A patient timer runs out only when nothing is in
\* flight, which is a timeout long enough to mean a loss.
Step(patient) ==
    \* round_request: Asker to Answerer
    \/ \E m \in BagToSet(net) :
         /\ m.type = "round_request"
         /\ Answerer_On_recv_round_request([AnswererNoInput EXCEPT !.proto = m.proto, !.round = m.round, !.has_round = TRUE, !.version = m.version, !.has_version = m.proto >= 10], net (-) SetToBag({m}))
         /\ UNCHANGED spent
    \/ \E m \in BagToSet(net) :
         /\ m.type = "round_request"
         /\ spent.duplicate < 1
         /\ Answerer_On_recv_round_request([AnswererNoInput EXCEPT !.proto = m.proto, !.round = m.round, !.has_round = TRUE, !.version = m.version, !.has_version = m.proto >= 10], net)
         /\ spent' = [spent EXCEPT !.duplicate = @ + 1]
    \* round_answer: Answerer to Asker
    \/ \E m \in BagToSet(net) :
         /\ m.type = "round_answer"
         /\ Asker_On_recv_round_answer([AskerNoInput EXCEPT !.proto = m.proto, !.round = m.round, !.has_round = TRUE, !.version = m.version, !.has_version = m.proto >= 10], net (-) SetToBag({m}))
         /\ UNCHANGED spent
    \/ \E m \in BagToSet(net) :
         /\ m.type = "round_answer"
         /\ spent.duplicate < 1
         /\ Asker_On_recv_round_answer([AskerNoInput EXCEPT !.proto = m.proto, !.round = m.round, !.has_round = TRUE, !.version = m.version, !.has_version = m.proto >= 10], net)
         /\ spent' = [spent EXCEPT !.duplicate = @ + 1]
    \* version_refusal: Answerer to Asker
    \/ \E m \in BagToSet(net) :
         /\ m.type = "version_refusal"
         /\ Asker_On_recv_version_refusal([AskerNoInput EXCEPT !.proto = m.proto, !.round = m.round, !.has_round = TRUE, !.version = m.version, !.has_version = TRUE], net (-) SetToBag({m}))
         /\ UNCHANGED spent
    \/ \E m \in BagToSet(net) :
         /\ m.type = "version_refusal"
         /\ spent.duplicate < 1
         /\ Asker_On_recv_version_refusal([AskerNoInput EXCEPT !.proto = m.proto, !.round = m.round, !.has_round = TRUE, !.version = m.version, !.has_version = TRUE], net)
         /\ spent' = [spent EXCEPT !.duplicate = @ + 1]
    \* unsupported: Answerer to Asker
    \/ \E m \in BagToSet(net) :
         /\ m.type = "unsupported"
         /\ Asker_On_recv_unsupported([AskerNoInput EXCEPT !.proto = m.proto, !.refused = m.refused, !.has_refused = TRUE], net (-) SetToBag({m}))
         /\ UNCHANGED spent
    \/ \E m \in BagToSet(net) :
         /\ m.type = "unsupported"
         /\ spent.duplicate < 1
         /\ Asker_On_recv_unsupported([AskerNoInput EXCEPT !.proto = m.proto, !.refused = m.refused, !.has_refused = TRUE], net)
         /\ spent' = [spent EXCEPT !.duplicate = @ + 1]
    \* a message is lost
    \/ \E m \in BagToSet(net) :
         /\ spent.lose < 1
         /\ net' = net (-) SetToBag({m})
         /\ spent' = [spent EXCEPT !.lose = @ + 1]
         /\ UNCHANGED roles
    \* Asker's timer retry runs out
    \/ /\ Asker_v.retry_armed
       /\ (patient => net = EmptyBag)
       /\ Asker_On_retry_fired(AskerNoInput, net)
       /\ UNCHANGED spent
    \* connect: first contact
    \/ /\ (Asker_state = "Idle")
       /\ Asker_On_link_up(AskerNoInput, net)
       /\ UNCHANGED spent
    \* link_cut: the link is cut and comes back
    \/ /\ (Asker_state /= "Idle")
       /\ spent.link_cut < 1
       /\ Asker_On_link_up(AskerNoInput, EmptyBag)
       /\ spent' = [spent EXCEPT !.link_cut = @ + 1]
    \* schema_change
    \/ /\ spent.schema_change < 2
       /\ Answerer_On_schema_changed(AnswererNoInput, net)
       /\ spent' = [spent EXCEPT !.schema_change = @ + 1]
    \* definition: the system channel brings the answerer's definition
    \/ /\ (Asker_v.have /= Answerer_v.version)
       /\ Asker_On_definition_arrived([AskerNoInput EXCEPT !.version = Answerer_v.version], net)
       /\ UNCHANGED spent

Next == Step(FALSE)

Spec == Init /\ [][Next]_vars

\* With patient timers, and never stopping while a step is possible.
PatientSpec == Init /\ [][Step(TRUE)]_vars /\ WF_vars(Step(TRUE))

\* Nothing is in flight, no timer is running and the environment owes
\* nothing: the system stays as it is until the world acts again.
Quiet ==
    /\ net = EmptyBag
    /\ ~Asker_v.retry_armed
    /\ ~(Asker_state = "Idle")
    /\ ~(Asker_v.have /= Answerer_v.version)

\* Messages in flight are followed this far.
Capacity == BagCardinality(net) <= 3

Finite == Asker_v.have \in (0 - 3)..3 /\ Asker_v.rows \in (0 - 3)..3 /\ Asker_v.round \in (0 - 8)..8 /\ Asker_v.wire_version \in (0 - 10)..10 /\ Answerer_v.version \in (0 - 3)..3 /\ Answerer_v.max_proto \in (0 - 10)..10

\* Counters are followed this far.
Counted == Asker_v.round <= 5

\* Between two version-10 sides, a Live asker holds rows read under the
\* version its tables are at.
Inv_live_rows_fit_the_tables ==
    (((Asker_state /= "Live") \/ (Asker_v.wire_version < 10)) \/ (Asker_v.rows = Asker_v.have))

\* When nothing is in flight, no timer runs and no definition is owed, the
\* asker is Live at the answerer's version: no loss, repetition, reordering,
\* cut or schema change leaves it stopped.
Inv_quiet_means_converged ==
    (~(Quiet) \/ ((Asker_state = "Live") /\ (Asker_v.have = Answerer_v.version)))

\* Once the losses, repeats, cuts and schema changes stop, the asker comes to
\* Live at the answerer's version and stays there, having started no more
\* than seven rounds.
Settles_converges ==
    <>[](((Asker_state = "Live") /\ (Asker_v.have = Answerer_v.version)))

\* With patient timers it has come to rest before any of these is passed.
Within_converges == Asker_v.round <= 7

====
