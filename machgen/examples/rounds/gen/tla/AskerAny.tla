---- MODULE AskerAny ----
\* Generated from machines/asker.yaml by tools/machgen. Do not edit.
\* Bounded exploration. See the protocol page for domains and limits.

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
    \/ \E x_fresh_round \in {1, 2} :
         Take("link_up", AskerNoInput,
              [Base EXCEPT !.fresh_round = x_fresh_round])
    \/ \E m_version \in {0, 1, 2}, x_fresh_round \in {1, 2} :
         Take("definition_arrived", [AskerNoInput EXCEPT !.version = m_version],
              [Base EXCEPT !.fresh_round = x_fresh_round])
    \/ \E m_version \in {0, 1, 2}, m_round \in {0, 1, 2} :
         Take("recv_round_answer", [AskerNoInput EXCEPT !.version = m_version, !.round = m_round],
              Base)
    \/ \E m_round \in {0, 1, 2} :
         Take("recv_version_refusal", [AskerNoInput EXCEPT !.round = m_round],
              Base)
    \/ \E m_refused \in {9, 10}, x_fresh_round \in {1, 2} :
         Take("recv_unsupported", [AskerNoInput EXCEPT !.refused = m_refused],
              [Base EXCEPT !.fresh_round = x_fresh_round])
    \/ \E x_fresh_round \in {1, 2} :
         Take("retry_fired", AskerNoInput,
              [Base EXCEPT !.fresh_round = x_fresh_round])

Spec == Init /\ [][Next]_vars

\* A counter the environment can push up for ever is followed this far.
Bounded == v.have \in (0 - 3)..3 /\ v.rows \in (0 - 3)..3 /\ v.round \in (0 - 3)..3 /\ v.wire_version \in (0 - 10)..10

Inv_open_round_has_an_id == AskerInv_open_round_has_an_id(state, v)
Inv_a_round_is_open_exactly_while_asking == AskerInv_a_round_is_open_exactly_while_asking(state, v)
Inv_the_timer_runs_exactly_while_asking == AskerInv_the_timer_runs_exactly_while_asking(state, v)

====
