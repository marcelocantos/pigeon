# PathSwitch

> Generated from `pathswitch.yaml` by machgen. Do not edit.

## Messages

| Message | Tag | From | To | Fields (wire, since) | What it says |
|---|---|---|---|---|---|
| `lan_offer` | 0 | Backend | Client |  | LAN address + challenge + cert hash (sent via relay) |
| `lan_verify` | 0 | Client | Backend |  | challenge response + instance ID (sent via LAN) |
| `lan_confirm` | 0 | Backend | Client |  | LAN verified, path is live (sent via LAN) |
| `path_ping` | 0 | Backend | Client |  | health check on active direct path |
| `path_pong` | 0 | Client | Backend |  | health check response |
| `relay_resume` | 0 | Client | Relay |  | client reconnects relay stream after direct path failure |
| `relay_resumed` | 0 | Relay | Client |  | relay confirms stream is re-bridged |

Transport and encoding are external.

## Backend

States: RelayConnected, LANOffered, LANActive, RelayBackoff, LANDegraded. Starts in RelayConnected.

| Variable | Type | Starts | Meaning |
|---|---|---|---|
| `ping_failures` | int | `0` | consecutive failed pings on the direct path |
| `backoff_level` | int | `0` | current exponential backoff level (0 = no backoff) |
| `b_active_path` | sym | `relay` | backend: "relay" or "lan", which path carries application traffic |
| `b_dispatcher_path` | sym | `relay` | backend: which path the datagram dispatcher reads from ("relay", "lan") |
| `monitor_target` | sym | `none` | which path the backend health monitor pings ("lan", "none") |
| `b_lan_signal` | sym | `pending` | backend LANReady notification state ("pending" = not yet, "ready" = closed/signalled) |

For each event the transitions are tried in this order and the first that fits is taken.

| Event | Transition | From | When | To | Does |
|---|---|---|---|---|---|
| `lan_server_ready` | `relay_connected_lan_server_ready` | RelayConnected |  | LANOffered | send `lan_offer` |
| `offer_timeout` | `lanoffered_offer_timeout` | LANOffered |  | RelayBackoff | `backoff_level = (((backoff_level + 1) < max_backoff_level) ? (backoff_level + 1) : max_backoff_level)` |
| `ping_tick` | `lanactive_ping_tick` | LANActive |  | LANActive | send `path_ping` |
| `ping_tick` | `landegraded_ping_tick` | LANDegraded |  | LANDegraded | send `path_ping` |
| `ping_timeout` | `lanactive_ping_timeout` | LANActive |  | LANDegraded | `ping_failures = 1` |
| `ping_timeout` | `landegraded_ping_timeout_under_max_failures` | LANDegraded | `((ping_failures + 1) < max_ping_failures)` | LANDegraded | `ping_failures = (ping_failures + 1)` |
| `ping_timeout` | `landegraded_ping_timeout_at_max_failures` | LANDegraded | `((ping_failures + 1) >= max_ping_failures)` | RelayBackoff | `backoff_level = (((backoff_level + 1) < max_backoff_level) ? (backoff_level + 1) : max_backoff_level)`; `b_active_path = relay`; `monitor_target = none`; `b_dispatcher_path = relay`; `b_lan_signal = pending`; `ping_failures = 0`; fallback_to_relay |
| `backoff_expired` | `relay_backoff_backoff_expired` | RelayBackoff |  | LANOffered | send `lan_offer` |
| `lan_server_changed` | `relay_backoff_lan_server_changed` | RelayBackoff |  | LANOffered | `backoff_level = 0`; send `lan_offer` |
| `readvertise_tick` | `relay_connected_readvertise_tick_lan_server_available` | RelayConnected | `msg.lan_server_available` | LANOffered | send `lan_offer` |
| `recv_lan_verify` | `lanoffered_recv_lan_verify_challenge_valid` | LANOffered | `msg.challenge_valid` | LANActive | `ping_failures = 0`; `backoff_level = 0`; `b_active_path = lan`; `monitor_target = lan`; `b_dispatcher_path = lan`; `b_lan_signal = ready`; send `lan_confirm`; activate_lan |
| `recv_lan_verify` | `lanoffered_recv_lan_verify_challenge_invalid` | LANOffered | `msg.challenge_invalid` | RelayConnected |  |
| `recv_path_pong` | `landegraded_recv_path_pong` | LANDegraded |  | LANActive | `ping_failures = 0`; reset_failures |

## Client

States: RelayConnected, LANConnecting, LANVerifying, LANActive, RelayFallback. Starts in RelayConnected.

| Variable | Type | Starts | Meaning |
|---|---|---|---|
| `c_active_path` | sym | `relay` | client: "relay" or "lan", which path carries application traffic |
| `c_dispatcher_path` | sym | `relay` | client: which path the datagram dispatcher reads from ("relay", "lan") |
| `c_lan_signal` | sym | `pending` | client LANReady notification state ("pending" = not yet, "ready" = closed/signalled) |

For each event the transitions are tried in this order and the first that fits is taken.

| Event | Transition | From | When | To | Does |
|---|---|---|---|---|---|
| `lan_dial_ok` | `lanconnecting_lan_dial_ok` | LANConnecting |  | LANVerifying | send `lan_verify` |
| `lan_dial_failed` | `lanconnecting_lan_dial_failed` | LANConnecting |  | RelayConnected |  |
| `verify_timeout` | `lanverifying_verify_timeout` | LANVerifying |  | RelayConnected | `c_dispatcher_path = relay` |
| `lan_error` | `lanactive_lan_error` | LANActive |  | RelayFallback | `c_active_path = relay`; `c_dispatcher_path = relay`; `c_lan_signal = pending`; fallback_to_relay |
| `relay_ok` | `relay_fallback_relay_ok` | RelayFallback |  | RelayConnected |  |
| `recv_lan_offer` | `relay_connected_recv_lan_offer_lan_enabled` | RelayConnected | `msg.lan_enabled` | LANConnecting | dial_lan |
| `recv_lan_offer` | `relay_connected_recv_lan_offer_lan_disabled` | RelayConnected | `msg.lan_disabled` | RelayConnected |  |
| `recv_lan_offer` | `lanactive_recv_lan_offer_lan_enabled` | LANActive | `msg.lan_enabled` | LANConnecting | dial_lan |
| `recv_lan_confirm` | `lanverifying_recv_lan_confirm` | LANVerifying |  | LANActive | `c_active_path = lan`; `c_dispatcher_path = lan`; `c_lan_signal = ready`; activate_lan |
| `recv_path_ping` | `lanactive_recv_path_ping` | LANActive |  | LANActive | send `path_pong` |

## Relay

States: Idle, BackendRegistered, Bridged. Starts in Idle.

| Variable | Type | Starts | Meaning |
|---|---|---|---|
| `relay_bridge` | sym | `idle` | relay bridge state ("active" = bridging, "idle" = backend registered but no client) |

For each event the transitions are tried in this order and the first that fits is taken.

| Event | Transition | From | When | To | Does |
|---|---|---|---|---|---|
| `backend_register` | `idle_backend_register` | Idle |  | BackendRegistered |  |
| `client_connect` | `backend_registered_client_connect` | BackendRegistered |  | Bridged | `relay_bridge = active`; bridge_streams |
| `client_disconnect` | `bridged_client_disconnect` | Bridged |  | BackendRegistered | `relay_bridge = idle`; unbridge |
| `backend_disconnect` | `backend_registered_backend_disconnect` | BackendRegistered |  | Idle |  |
| `recv_relay_resume` | `bridged_recv_relay_resume` | Bridged |  | Bridged | send `relay_resumed`; rebridge_streams |

## The system

Messages arrive in any order. Up to 0 may be lost and up to 0 repeated. The model follows up to 3 in flight at once.

| The world | Does | When | How often |
|---|---|---|---|
| backend_lan_server_ready | `lan_server_ready` on Backend |  | unlimited |
| backend_offer_timeout | `offer_timeout` on Backend |  | unlimited |
| backend_ping_tick | `ping_tick` on Backend |  | unlimited |
| backend_ping_timeout | `ping_timeout` on Backend |  | unlimited |
| backend_backoff_expired | `backoff_expired` on Backend |  | unlimited |
| backend_lan_server_changed | `lan_server_changed` on Backend |  | unlimited |
| backend_readvertise_tick | `readvertise_tick` on Backend |  | unlimited |
| client_lan_dial_ok | `lan_dial_ok` on Client |  | unlimited |
| client_lan_dial_failed | `lan_dial_failed` on Client |  | unlimited |
| client_verify_timeout | `verify_timeout` on Client |  | unlimited |
| client_lan_error | `lan_error` on Client |  | unlimited |
| client_relay_ok | `relay_ok` on Client |  | unlimited |
| relay_backend_register | `backend_register` on Relay |  | unlimited |
| relay_client_connect | `client_connect` on Relay |  | unlimited |
| relay_client_disconnect | `client_disconnect` on Relay |  | unlimited |
| relay_backend_disconnect | `backend_disconnect` on Relay |  | unlimited |

Checked of the whole system:

- **PathConsistency**: Each endpoint's traffic flows through exactly one valid path
- **BackoffBounded**: Backoff level never exceeds the cap
- **BackoffResetsOnSuccess**: Successful LAN establishment resets the backoff level
- **DispatcherAlwaysBound**: Each endpoint's datagram dispatcher is always reading from a valid path
- **DispatcherMatchesActivePath**: When an endpoint's LAN path is active, its dispatcher reads from LAN
- **DispatcherRelayOnFallback**: After an endpoint falls back, its dispatcher reads from relay
- **MonitorOnlyWhenLANActive**: Health monitor only pings when LAN is active or degraded
- **MonitorOffOnFallback**: Health monitor stops on fallback
- **LANSignalReady**: The backend's LANReady signal is only "ready" when LAN is its active path
- **LANSignalPendingOnFallback**: An endpoint's LANReady signal resets to pending when it falls back

## Exploration limits


**Backend**

- int inputs use {0, 1, 2, 3, 4, 5, 6}. Numeric state is bounded to ±6 in the individual model.

- seq inputs use {(0 - 1), 0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- round inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- u8 inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- u16 inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- u32 inputs use {0, 1, 2, 3, 4, 5, 6}. Numeric state is bounded to ±6 in the individual model.

**Client**

- int inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- seq inputs use {(0 - 1), 0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- round inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- u8 inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- u16 inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- u32 inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

**Relay**

- int inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- seq inputs use {(0 - 1), 0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- round inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- u8 inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- u16 inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

- u32 inputs use {0, 1, 2}. Numeric state is bounded to ±3 in the individual model.

The system follows at most 3 messages in flight. Larger histories are excluded. Patient timers require an empty network. Weak fairness applies to the aggregate step only. An owed event prevents quiet but can starve. The system uses the individual limits unless overridden below.
