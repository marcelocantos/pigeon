---- MODULE AskerAny ----
\* Generated from machines/asker.yaml by tools/machgen. Do not edit.
\*
\* The Asker machine alone, against an environment that does anything: it
\* picks every event, every fact about the message that the event's
\* transitions read, and every effect outcome and extern value they
\* consult. The machine's own properties must hold whatever it picks, so
\* they hold of the shipped code under every executor and every peer.
\* Values are tried from small sets: a sequence from -1 to 2, a round id
\* from 0 to 2, a version from 0, the named versions and the one after
\* each. An extern that mirrors a variable returns that variable.

EXTENDS AskerMachine, TLC

VARIABLES state, v

vars == <<state, v>>

Init ==
    /\ state = AskerInitialState
    /\ \E c_wire_version \in {10, 9} :
        v = [AskerInitialVars EXCEPT !.wire_version = c_wire_version]

Base == [fresh_round |-> 1]

\* One step, and what every step must satisfy.
Take(event, msg, fx) ==
    LET step == AskerStep(state, v, event, msg, fx) IN
    /\ Assert(AskerStepProp_have_never_goes_back(state, v, event, msg, step.next, step.vars),
              <<"step property have_never_goes_back fails", state, v, event, msg, fx, step>>)
    /\ Assert(AskerStepProp_rows_change_only_by_an_answer(state, v, event, msg, step.next, step.vars),
              <<"step property rows_change_only_by_an_answer fails", state, v, event, msg, fx, step>>)
    /\ state' = step.next
    /\ v' = step.vars

Next ==
    \/ \E x_fresh_round \in 1..2 :
         Take("link_up", AskerNoInput,
              [Base EXCEPT !.fresh_round = x_fresh_round])
    \/ \E m_version \in 0..2, x_fresh_round \in 1..2 :
         Take("definition_arrived", [AskerNoInput EXCEPT !.version = m_version],
              [Base EXCEPT !.fresh_round = x_fresh_round])
    \/ \E m_version \in 0..2, m_round \in 0..2 :
         Take("recv_round_answer", [AskerNoInput EXCEPT !.version = m_version, !.round = m_round],
              Base)
    \/ \E m_round \in 0..2 :
         Take("recv_version_refusal", [AskerNoInput EXCEPT !.round = m_round],
              Base)
    \/ \E m_refused \in {0, 9, (9 + 1), 10, (10 + 1)}, x_fresh_round \in 1..2 :
         Take("recv_unsupported", [AskerNoInput EXCEPT !.refused = m_refused],
              [Base EXCEPT !.fresh_round = x_fresh_round])
    \/ \E x_fresh_round \in 1..2 :
         Take("retry_fired", AskerNoInput,
              [Base EXCEPT !.fresh_round = x_fresh_round])

Spec == Init /\ [][Next]_vars

\* A counter the environment can push up for ever is followed this far.
Bounded == v.have <= 3 /\ v.rows <= 3

Inv_open_round_has_an_id == AskerInv_open_round_has_an_id(state, v)
Inv_a_round_is_open_exactly_while_asking == AskerInv_a_round_is_open_exactly_while_asking(state, v)
Inv_the_timer_runs_exactly_while_asking == AskerInv_the_timer_runs_exactly_while_asking(state, v)

====
