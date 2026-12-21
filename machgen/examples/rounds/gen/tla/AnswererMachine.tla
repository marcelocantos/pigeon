---- MODULE AnswererMachine ----
\* The Answerer session machine as a pure step operator.
\* Generated from machines/answerer.yaml by tools/machgen. Do not edit:
\* change the definition and regenerate. The shipped C++ step function
\* is generated from the same definition.

EXTENDS Integers, Sequences

AnswererStates == {"Serving"}
AnswererInitialState == "Serving"

AnswererInitialVars == [version |-> 1, max_proto |-> 10]

\* Every input field at its zero value. The model fills in the ones an
\* event defines with EXCEPT.
AnswererNoInput == [proto |-> 0, has_round |-> FALSE, round |-> 0, has_version |-> FALSE, version |-> 0]

AnswererEvents == {"schema_changed", "recv_round_request"}

AnswererTransitions == {"schema_moved", "request_too_new", "request_at_another_version", "request_answered"}


\* One step. `fx` gives each effect's outcome and each extern's value.
\* The result says where the machine goes (next, vars), which commands it
\* emits in order (cmds), which transition was taken, and which effects
\* were consulted (ran).
AnswererStep(state, v, event, msg, fx) ==
  CASE event = "schema_changed" ->
        [next |-> state, vars |-> [v EXCEPT !.version = (LET z == (v.version + 1) IN IF z < 0 THEN 0 ELSE IF z <= 2147483647 THEN z ELSE IF z > (2^32 - 1) THEN (2^32 - 1) ELSE z)], cmds |-> <<>>, transition |-> "schema_moved", ran |-> <<>>, sends |-> <<>>, args |-> <<>>, log |-> <<>>]
    [] event = "recv_round_request" ->
        IF (msg.proto > v.max_proto) THEN
          [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "request_too_new", ran |-> <<>>, sends |-> <<[type |-> "unsupported", proto |-> v.max_proto, round |-> 0, version |-> 0, refused |-> msg.proto]>>, args |-> <<>>, log |-> <<>>]
        ELSE
        IF ((msg.proto >= 10) /\ (msg.version /= v.version)) THEN
          [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "request_at_another_version", ran |-> <<>>, sends |-> <<[type |-> "version_refusal", proto |-> msg.proto, round |-> msg.round, version |-> v.version, refused |-> 0]>>, args |-> <<>>, log |-> <<>>]
        ELSE
        [next |-> state, vars |-> v, cmds |-> <<>>, transition |-> "request_answered", ran |-> <<>>, sends |-> <<[type |-> "round_answer", proto |-> msg.proto, round |-> msg.round, version |-> (IF (msg.proto >= 10) THEN v.version ELSE 0), refused |-> 0]>>, args |-> <<>>, log |-> <<>>]

\* The machine's own properties (machines/answerer.yaml, `properties:`).
\* Checked in AnswererAny.tla against an environment that does anything.
\* A schema version is never reused.
AnswererStepProp_version_never_goes_back(state, v, event, msg, next, nv) ==
    (nv.version >= v.version)

\* A schema change takes the version to the next one: a change that leaves it
\* where it was would let a replica's tables and the rows it is sent disagree
\* unnoticed.
AnswererStepProp_a_schema_change_moves_the_version(state, v, event, msg, next, nv) ==
    ((event /= "schema_changed") \/ (nv.version = (LET z == (v.version + 1) IN IF z < 0 THEN 0 ELSE IF z <= 2147483647 THEN z ELSE IF z > (2^32 - 1) THEN (2^32 - 1) ELSE z)))

====
