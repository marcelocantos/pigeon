# Rounds

> Generated from `rounds.yaml` by machgen. Do not edit.

A round bound to the schema version its rows need (sqlpipe T155, section 3),
with a reconnect, a retry timer and the fall back to the protocol version
before versions were named.

Wire versions 9 to 10. Every message says the version it is written at.

## Messages

| Message | Tag | From | To | Fields (wire, since) | What it says |
|---|---|---|---|---|---|
| `round_request` | 1 | Asker | Answerer | `round` u64; `version` u32, since 10 | start a round; at version 10 it names the schema version the rows need |
| `round_answer` | 2 | Answerer | Asker | `round` u64; `version` u32, since 10 | the rows that bring the asker to the answerer's state |
| `version_refusal` (since 10) | 3 | Answerer | Asker | `round` u64; `version` u32 | the answerer has another schema version, and names it |
| `unsupported` | 4 | Answerer | Asker | `refused` u8 | the answerer does not speak the protocol version the request was written at |

One byte of tag, one of version, then the fields in order, little-endian.

### Examples

| Message | Version | Bytes |
|---|---|---|
| `round_request` | 9 | `01090807060504030201` |
| `round_request` | 10 | `010a080706050403020105030201` |
| `round_answer` | 9 | `02090807060504030201` |
| `round_answer` | 10 | `020a080706050403020105030201` |
| `version_refusal` | 10 | `030a080706050403020105030201` |
| `unsupported` | 9 | `0409a0` |
| `unsupported` | 10 | `040aa0` |

## Asker

One schema's channel on the side that receives its rows. It never touches
the database: apply_rows and ask_system_channel are commands the executor
carries out.

States: Idle, Asking, Waiting, Live, Held. Starts in Idle.

| Variable | Type | Starts | Meaning |
|---|---|---|---|
| `have` | u32 | `0` | the schema version this side's tables are at (0: no definition yet) |
| `rows` | u32 | `0` | the schema version the rows held were read under |
| `round` | round | `0` | the round in progress, or the last one |
| `round_open` | bool | `false` | an answer to `round` is still wanted |
| `wire_version` | u8 | `current_version` | the protocol version this side is offering |
| `retry_armed` | bool | `false` | timer retry is running. An answer is wanted and has not come. |

For each event the transitions are tried in this order and the first that fits is taken.

| Event | Transition | From | When | To | Does |
|---|---|---|---|---|---|
| `link_up` | `link_started` | any |  | Asking | `round = fresh_round()`; `round_open = true`; `retry_armed = true`; send `round_request`; arm_retry |
| `definition_arrived` | `definition_old` | any | `msg.version <= have` | same |  |
| `definition_arrived` | `definition_adopted` | any |  | Asking | `have = msg.version`; `round = fresh_round()`; `round_open = true`; `retry_armed = true`; send `round_request`; arm_retry |
| `recv_round_answer` | `answer_stale` | any | `stale()` | same |  |
| `recv_round_answer` | `answer_applied` | Asking |  | Live | `rows = msg.version`; `round_open = false`; `retry_armed = false`; apply_rows; disarm_retry |
| `recv_round_answer` | `answer_unexpected` | any |  | same |  |
| `recv_version_refusal` | `refusal_stale` | any | `stale()` | same |  |
| `recv_version_refusal` | `refusal_wait` | Asking |  | Waiting | `round_open = false`; `retry_armed = false`; ask_system_channel; disarm_retry |
| `recv_version_refusal` | `refusal_unexpected` | any |  | same |  |
| `recv_unsupported` | `unsupported_stale` | any | `msg.refused != wire_version` | same |  |
| `recv_unsupported` | `unsupported_fall_back` | Asking | `wire_version > base_version` | Asking | `wire_version = base_version`; `round = fresh_round()`; `round_open = true`; `retry_armed = true`; send `round_request`; arm_retry |
| `recv_unsupported` | `unsupported_at_base` | Asking |  | Held | `round_open = false`; `retry_armed = false`; disarm_retry |
| `recv_unsupported` | `unsupported_unexpected` | any |  | same |  |
| `retry_fired` | `retry_fired_unarmed` | any | `!retry_armed` | same |  |
| `retry_fired` | `retry_round` | Asking |  | Asking | `round = fresh_round()`; `round_open = true`; `retry_armed = true`; send `round_request`; arm_retry |
| `retry_fired` | `retry_not_asking` | any |  | same | `retry_armed = false` |

Checked against any peer and any executor:

- **have_never_goes_back** (step): No message, call or timer takes the tables to an older definition.
- **open_round_has_an_id** (invariant): A round in progress has an id, so answers to an earlier one can be told from its own.
- **a_round_is_open_exactly_while_asking** (invariant): An answer is wanted while Asking and at no other time.
- **the_timer_runs_exactly_while_asking** (invariant): The retry timer runs while an answer is wanted and at no other time: no state waits on the peer without it.
- **rows_change_only_by_an_answer** (step): Only an answer to this side's round changes the rows.

## Answerer

The side that has the rows. max_proto set to 9 is a peer from before version
10 (v0.42.0): it refuses a request written at 10, and at 9 it answers
without looking at versions, as that release does.

States: Serving. Starts in Serving.

| Variable | Type | Starts | Meaning |
|---|---|---|---|
| `version` | u32 | `1` | the schema version of its tables |
| `max_proto` | u8 | `current_version` | the newest protocol version this peer speaks |

For each event the transitions are tried in this order and the first that fits is taken.

| Event | Transition | From | When | To | Does |
|---|---|---|---|---|---|
| `schema_changed` | `schema_moved` | any |  | same | `version = version + 1` |
| `recv_round_request` | `request_too_new` | any | `msg.proto > max_proto` | same | send `unsupported` |
| `recv_round_request` | `request_at_another_version` | any | `msg.proto >= current_version && msg.version != version` | same | send `version_refusal` |
| `recv_round_request` | `request_answered` | any |  | same | send `round_answer` |

Checked against any peer and any executor:

- **version_never_goes_back** (step): A schema version is never reused.
- **a_schema_change_moves_the_version** (step): A schema change takes the version to the next one: a change that leaves it where it was would let a replica's tables and the rows it is sent disagree unnoticed.

## The system

Messages arrive in any order. Up to 1 may be lost and up to 1 repeated. The model follows up to 3 in flight at once.

| The world | Does | When | How often |
|---|---|---|---|
| connect | `link_up` on Asker | `Asker.state == Idle` | owed while enabled |
| link_cut | `link_up` on Asker, and every message in flight is lost | `Asker.state != Idle` | up to 1 times |
| schema_change | `schema_changed` on Answerer |  | up to 2 times |
| definition | `definition_arrived` on Asker | `Asker.have != Answerer.version` | owed while enabled |

Checked of the whole system:

- **live_rows_fit_the_tables**: Between two version-10 sides, a Live asker holds rows read under the version its tables are at.
- **quiet_means_converged**: When nothing is in flight, no timer runs and no definition is owed, the asker is Live at the answerer's version: no loss, repetition, reordering, cut or schema change leaves it stopped.
- **converges**: Once the losses, repeats, cuts and schema changes stop, the asker comes to Live at the answerer's version and stays there, having started no more than seven rounds.

## Exploration limits


**Asker**

- int inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- seq inputs use {(0 - 1), 0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- round inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- u8 inputs use {9, 10}. Numeric state is bounded to ±10 in the individual model.

- u16 inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- u32 inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

**Answerer**

- int inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- seq inputs use {(0 - 1), 0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- round inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- u8 inputs use {9, 10}. Numeric state is bounded to ±10 in the individual model.

- u16 inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- u32 inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

The system follows at most 3 messages in flight. Larger histories are excluded. Patient timers require an empty network. Weak fairness applies to the aggregate step only. An owed event prevents quiet but can starve. The system uses the individual limits unless overridden below.

- Asker.round safety limit 5.
- Asker.round must settle within 7. Exploration allows one extra step to detect a breach.
