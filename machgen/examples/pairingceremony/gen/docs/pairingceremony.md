# PairingCeremony

> Generated from `pairingceremony.yaml` by machgen. Do not edit.

## Messages

| Message | Tag | From | To | Fields (wire, since) | What it says |
|---|---|---|---|---|---|
| `message1` | 0 | Initiator | Responder |  | Noise message 1 "-> e, es, s, ss" whose payload is the relay's admission challenge R: initiator ephemeral (cleartext), encrypted initiator static key and encrypted R; exactly 128 bytes |
| `message2` | 0 | Responder | Initiator |  | Noise message 2 "<- e, ee, se, psk": responder ephemeral (cleartext) and the encrypted 32-byte pairing secret; exactly 80 bytes |
| `confirm` | 0 | Initiator | Responder |  | confirm record: the first primary-stream record from the initiator, data type, empty plaintext; exactly 17 bytes (section 7) |
| `accept_to_initiator` | 0 | Responder | Initiator |  | verdict record 0x01 (accept): the responder's first primary-stream record (counter 0) |
| `reject_to_initiator` | 0 | Responder | Initiator |  | verdict record 0x00 (reject): the responder's first primary-stream record (counter 0) |
| `accept_to_responder` | 0 | Initiator | Responder |  | verdict record 0x01 (accept): the initiator's second primary-stream record (counter 1) |
| `reject_to_responder` | 0 | Initiator | Responder |  | verdict record 0x00 (reject): the initiator's second primary-stream record (counter 1) |

Transport and encoding are external.

## Responder

States: Idle, RegisteringRelay, WaitingForMessage1, AwaitingConfirm, AwaitingUserVerdict, AwaitingPeerVerdict, Rejected, Paired, Aborted. Starts in Idle.

| Variable | Type | Starts | Meaning |
|---|---|---|---|
| `responder_token_psk` | sym | `none` | one-time psk the responder minted into the token |
| `responder_psk_consumed` | sym | `is_false` | has a confirm record verified (consuming the psk)? |
| `responder_secret` | sym | `none` | pairing secret the responder sent in message 2 |
| `responder_verdict` | sym | `none` | the responder user's verdict |
| `responder_peer_verdict` | sym | `none` | the initiator's verdict as the responder received it |

For each event the transitions are tried in this order and the first that fits is taken.

| Event | Transition | From | When | To | Does |
|---|---|---|---|---|---|
| `pair_begin` | `idle_pair_begin` | Idle |  | RegisteringRelay | register_relay |
| `relay_registered` | `registering_relay_relay_registered` | RegisteringRelay |  | WaitingForMessage1 | `responder_token_psk = psk`; mint_token |
| `user_accept` | `awaiting_user_verdict_user_accept` | AwaitingUserVerdict |  | AwaitingPeerVerdict | `responder_verdict = accept`; send `accept_to_initiator` |
| `user_reject` | `awaiting_user_verdict_user_reject` | AwaitingUserVerdict |  | Rejected | `responder_verdict = reject`; send `reject_to_initiator` |
| `abort` | `registering_relay_abort` | RegisteringRelay |  | Aborted |  |
| `abort` | `waiting_for_message1_abort` | WaitingForMessage1 |  | Aborted |  |
| `abort` | `awaiting_confirm_abort` | AwaitingConfirm |  | Aborted |  |
| `abort` | `awaiting_user_verdict_abort` | AwaitingUserVerdict |  | Aborted |  |
| `abort` | `awaiting_peer_verdict_abort` | AwaitingPeerVerdict |  | Aborted |  |
| `recv_message1` | `waiting_for_message1_recv_message1` | WaitingForMessage1 |  | AwaitingConfirm | `responder_secret = pairing_secret`; send `message2`; write_message2 |
| `recv_confirm` | `awaiting_confirm_recv_confirm` | AwaitingConfirm |  | AwaitingUserVerdict | `responder_psk_consumed = is_true`; verify_confirm |
| `recv_accept_to_responder` | `awaiting_peer_verdict_recv_accept_to_responder` | AwaitingPeerVerdict |  | Paired | `responder_peer_verdict = accept`; store_record |
| `recv_reject_to_responder` | `awaiting_peer_verdict_recv_reject_to_responder` | AwaitingPeerVerdict |  | Rejected | `responder_peer_verdict = reject` |

## Initiator

States: Idle, ConnectingRelay, Aborted, AwaitingMessage2, AwaitingUserVerdict, AwaitingPeerVerdict, Rejected, Paired. Starts in Idle.

| Variable | Type | Starts | Meaning |
|---|---|---|---|
| `initiator_token_static` | sym | `none` | responder static key from the token |
| `initiator_token_psk` | sym | `none` | psk from the token |
| `initiator_verdict` | sym | `none` | the initiator user's verdict |
| `initiator_peer_verdict` | sym | `none` | the responder's verdict as the initiator received it |

For each event the transitions are tried in this order and the first that fits is taken.

| Event | Transition | From | When | To | Does |
|---|---|---|---|---|---|
| `token_accepted` | `idle_token_accepted` | Idle |  | ConnectingRelay | `initiator_token_static = responder_static`; `initiator_token_psk = psk`; decode_token |
| `abort` | `idle_abort` | Idle |  | Aborted |  |
| `abort` | `connecting_relay_abort` | ConnectingRelay |  | Aborted |  |
| `abort` | `awaiting_message2_abort` | AwaitingMessage2 |  | Aborted |  |
| `abort` | `awaiting_user_verdict_abort` | AwaitingUserVerdict |  | Aborted |  |
| `abort` | `awaiting_peer_verdict_abort` | AwaitingPeerVerdict |  | Aborted |  |
| `relay_connected` | `connecting_relay_relay_connected` | ConnectingRelay |  | AwaitingMessage2 | send `message1`; write_message1 |
| `user_accept` | `awaiting_user_verdict_user_accept` | AwaitingUserVerdict |  | AwaitingPeerVerdict | `initiator_verdict = accept`; send `accept_to_responder` |
| `user_reject` | `awaiting_user_verdict_user_reject` | AwaitingUserVerdict |  | Rejected | `initiator_verdict = reject`; send `reject_to_responder` |
| `recv_message2` | `awaiting_message2_recv_message2` | AwaitingMessage2 |  | AwaitingUserVerdict | send `confirm`; read_message2 |
| `recv_accept_to_initiator` | `awaiting_peer_verdict_recv_accept_to_initiator` | AwaitingPeerVerdict |  | Paired | `initiator_peer_verdict = accept`; store_record |
| `recv_reject_to_initiator` | `awaiting_peer_verdict_recv_reject_to_initiator` | AwaitingPeerVerdict |  | Rejected | `initiator_peer_verdict = reject` |

## The system

Messages arrive in any order. Up to 0 may be lost and up to 0 repeated. The model follows up to 3 in flight at once.

| The world | Does | When | How often |
|---|---|---|---|
| responder_pair_begin | `pair_begin` on Responder |  | unlimited |
| responder_relay_registered | `relay_registered` on Responder |  | unlimited |
| responder_user_accept | `user_accept` on Responder |  | unlimited |
| responder_user_reject | `user_reject` on Responder |  | unlimited |
| responder_abort | `abort` on Responder |  | unlimited |
| initiator_token_accepted | `token_accepted` on Initiator |  | unlimited |
| initiator_abort | `abort` on Initiator |  | unlimited |
| initiator_relay_connected | `relay_connected` on Initiator |  | unlimited |
| initiator_user_accept | `user_accept` on Initiator |  | unlimited |
| initiator_user_reject | `user_reject` on Initiator |  | unlimited |

Checked of the whole system:

- **PairedRequiresBothAccepts**: A side stores a record only if its own user and the peer's user both accepted.
- **RejectStoresNothing**: A reject verdict on either side means neither side stores a record.

## Exploration limits

**Responder**\n
- int inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- seq inputs use {(0 - 1), 0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- round inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- u8 inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- u16 inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- u32 inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.
**Initiator**\n
- int inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- seq inputs use {(0 - 1), 0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- round inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- u8 inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- u16 inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- u32 inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

The system follows at most 3 messages in flight. Larger histories are excluded. Patient timers require an empty network. Weak fairness applies to the aggregate step only. An owed event prevents quiet but can starve. The system uses the individual limits unless overridden below.
