---- MODULE AskerMachine ----
\* The Asker session machine as a pure step operator.
\* Generated from machines/asker.yaml by tools/machgen. Do not edit:
\* change the definition and regenerate. The shipped C++ step function
\* is generated from the same definition.

EXTENDS Integers, Sequences

AskerStates == {"Idle", "Asking", "Waiting", "Live", "Held"}
AskerInitialState == "Idle"

AskerInitialVars == [have |-> 0, rows |-> 0, round |-> 0, round_open |-> FALSE, wire_version |-> 10, retry_armed |-> FALSE]

\* Every input field at its zero value. The model fills in the ones an
\* event defines with EXCEPT.
AskerNoInput == [version |-> 0, proto |-> 0, has_round |-> FALSE, round |-> 0, has_version |-> FALSE, has_refused |-> FALSE, refused |-> 0]

AskerEvents == {"link_up", "definition_arrived", "recv_round_answer", "recv_version_refusal", "recv_unsupported", "retry_fired"}

AskerTransitions == {"retry_fired_unarmed", "link_started", "definition_old", "definition_adopted", "answer_stale", "answer_applied", "answer_unexpected", "refusal_stale", "refusal_wait", "refusal_unexpected", "unsupported_stale", "unsupported_fall_back", "unsupported_at_base", "unsupported_unexpected", "retry_round", "retry_not_asking"}


\* One step. `fx` gives each effect's outcome and each extern's value.
\* The result says where the machine goes (next, vars), which commands it
\* emits in order (cmds), which transition was taken, and which effects
\* were consulted (ran).
AskerStep(state, v, event, msg, fx) ==
  CASE event = "link_up" ->
        [next |-> "Asking", vars |-> [v EXCEPT !.round = fx.fresh_round, !.round_open = TRUE, !.retry_armed = TRUE], cmds |-> <<"arm_retry">>, transition |-> "link_started", ran |-> <<>>, sends |-> <<[type |-> "round_request", proto |-> v.wire_version, round |-> fx.fresh_round, version |-> (IF (v.wire_version >= 10) THEN v.have ELSE 0), refused |-> 0]>>, args |-> <<>>, log |-> <<>>]
    [] event = "definition_arrived" ->
        IF (msg.version <= v.have) THEN
          [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "definition_old", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> "Asking", vars |-> [v EXCEPT !.have = msg.version, !.round = fx.fresh_round, !.round_open = TRUE, !.retry_armed = TRUE], cmds |-> <<"arm_retry">>, transition |-> "definition_adopted", ran |-> <<>>, sends |-> <<[type |-> "round_request", proto |-> v.wire_version, round |-> fx.fresh_round, version |-> (IF (v.wire_version >= 10) THEN msg.version ELSE 0), refused |-> 0]>>, args |-> <<>>, log |-> <<>>]
    [] event = "recv_round_answer" ->
        IF (((msg.round /= v.round) \/ ~(v.round_open))) THEN
          [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "answer_stale", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        IF state \in {"Asking"} THEN
          [next |-> "Live", vars |-> [v EXCEPT !.rows = msg.version, !.round_open = FALSE, !.retry_armed = FALSE], cmds |-> <<"apply_rows", "disarm_retry">>, transition |-> "answer_applied", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "answer_unexpected", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "recv_version_refusal" ->
        IF (((msg.round /= v.round) \/ ~(v.round_open))) THEN
          [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "refusal_stale", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        IF state \in {"Asking"} THEN
          [next |-> "Waiting", vars |-> [v EXCEPT !.round_open = FALSE, !.retry_armed = FALSE], cmds |-> <<"ask_system_channel", "disarm_retry">>, transition |-> "refusal_wait", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "refusal_unexpected", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "recv_unsupported" ->
        IF (msg.refused /= v.wire_version) THEN
          [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "unsupported_stale", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        IF state \in {"Asking"} /\ (v.wire_version > 9) THEN
          [next |-> "Asking", vars |-> [v EXCEPT !.wire_version = 9, !.round = fx.fresh_round, !.round_open = TRUE, !.retry_armed = TRUE], cmds |-> <<"arm_retry">>, transition |-> "unsupported_fall_back", ran |-> <<>>, sends |-> <<[type |-> "round_request", proto |-> 9, round |-> fx.fresh_round, version |-> (IF (9 >= 10) THEN v.have ELSE 0), refused |-> 0]>>, args |-> <<>>, log |-> <<>>]
        ELSE
        IF state \in {"Asking"} THEN
          [next |-> "Held", vars |-> [v EXCEPT !.round_open = FALSE, !.retry_armed = FALSE], cmds |-> <<"disarm_retry">>, transition |-> "unsupported_at_base", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "unsupported_unexpected", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "retry_fired" ->
        IF ~(v.retry_armed) THEN
          [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "retry_fired_unarmed", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
        ELSE
        IF state \in {"Asking"} THEN
          [next |-> "Asking", vars |-> [v EXCEPT !.round = fx.fresh_round, !.round_open = TRUE, !.retry_armed = TRUE], cmds |-> <<"arm_retry">>, transition |-> "retry_round", ran |-> <<>>, sends |-> <<[type |-> "round_request", proto |-> v.wire_version, round |-> fx.fresh_round, version |-> (IF (v.wire_version >= 10) THEN v.have ELSE 0), refused |-> 0]>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> [v EXCEPT !.retry_armed = FALSE], cmds |-> <<>>, transition |-> "retry_not_asking", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]

\* The machine's own properties (machines/asker.yaml, `properties:`).
\* Checked in AskerAny.tla against an environment that does anything.
\* No message, call or timer takes the tables to an older definition.
AskerStepProp_have_never_goes_back(state, v, event, msg, next, nv) ==
    (nv.have >= v.have)

\* A round in progress has an id, so answers to an earlier one can be told
\* from its own.
AskerInv_open_round_has_an_id(state, v) ==
    (~(v.round_open) \/ (v.round /= 0))

\* An answer is wanted while Asking and at no other time.
AskerInv_a_round_is_open_exactly_while_asking(state, v) ==
    (v.round_open = (state = "Asking"))

\* The retry timer runs while an answer is wanted and at no other time: no
\* state waits on the peer without it.
AskerInv_the_timer_runs_exactly_while_asking(state, v) ==
    (v.retry_armed = (state = "Asking"))

\* Only an answer to this side's round changes the rows.
AskerStepProp_rows_change_only_by_an_answer(state, v, event, msg, next, nv) ==
    ((nv.rows = v.rows) \/ (event = "recv_round_answer"))

====
