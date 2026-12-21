---- MODULE AnswererAny ----
\* Generated from machines/answerer.yaml by tools/machgen. Do not edit.
\*
\* The Answerer machine alone, against an environment that does anything: it
\* picks every event, every fact about the message that the event's
\* transitions read, and every effect outcome and extern value they
\* consult. The machine's own properties must hold whatever it picks, so
\* they hold of the shipped code under every executor and every peer.
\* Values are tried from small sets: a sequence from -1 to 2, a round id
\* from 0 to 2, a version from 0, the named versions and the one after
\* each. An extern that mirrors a variable returns that variable.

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
    /\ state' = step.next
    /\ v' = step.vars

Next ==
    \/ Take("schema_changed", AnswererNoInput, Base)
    \/ \E m_proto \in {0, 9, (9 + 1), 10, (10 + 1)}, m_round \in 0..2, m_version \in 0..2 :
         Take("recv_round_request", [AnswererNoInput EXCEPT !.proto = m_proto, !.round = m_round, !.version = m_version],
              Base)

Spec == Init /\ [][Next]_vars

\* A counter the environment can push up for ever is followed this far.
Bounded == v.version <= 3


====
