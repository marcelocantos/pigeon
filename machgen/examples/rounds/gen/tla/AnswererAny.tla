---- MODULE AnswererAny ----
\* Generated from machines/answerer.yaml by tools/machgen. Do not edit.
\* Bounded exploration. See the protocol page for domains and limits.

EXTENDS AnswererMachine, TLC

VARIABLES state, v

vars == <<state, v>>

Init ==
    /\ state = AnswererInitialState
    /\ \E c_max_proto \in {10, 9} :
        v = [AnswererInitialVars EXCEPT !.max_proto = c_max_proto]

Base == [none |-> 0]

\* One step, and what every step must satisfy.
Take(event, msg, fx) ==
    LET step == AnswererStep(state, v, event, msg, fx) IN
    /\ Assert(AnswererStepProp_version_never_goes_back(state, v, event, msg, step.next, step.vars),
              <<"step property version_never_goes_back fails", state, v, event, msg, fx, step>>)
    /\ Assert(AnswererStepProp_a_schema_change_moves_the_version(state, v, event, msg, step.next, step.vars),
              <<"step property a_schema_change_moves_the_version fails", state, v, event, msg, fx, step>>)
    /\ state' = step.next
    /\ v' = step.vars

Next ==
    \/ Take("schema_changed", AnswererNoInput, Base)
    \/ \E m_proto \in {9, 10}, m_round \in {0, 1, 2}, m_version \in {0, 1, 2} :
         Take("recv_round_request", [AnswererNoInput EXCEPT !.proto = m_proto, !.round = m_round, !.version = m_version],
              Base)

Spec == Init /\ [][Next]_vars

\* A counter the environment can push up for ever is followed this far.
Bounded == v.version \in (0 - 3)..3 /\ v.max_proto \in (0 - 10)..10


====
