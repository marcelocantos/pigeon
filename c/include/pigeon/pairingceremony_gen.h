// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Code generated from protocol/*.yaml. DO NOT EDIT.

#ifndef PIGEON_PAIRINGCEREMONY_GEN_H
#define PIGEON_PAIRINGCEREMONY_GEN_H

#include <stdbool.h>
#include <stdint.h>

// PairingCeremony responder states.
typedef enum {
	PIGEON_RESPONDER_IDLE = 0,
	PIGEON_RESPONDER_REGISTERING_RELAY,
	PIGEON_RESPONDER_WAITING_FOR_MESSAGE1,
	PIGEON_RESPONDER_AWAITING_CONFIRM,
	PIGEON_RESPONDER_AWAITING_USER_VERDICT,
	PIGEON_RESPONDER_AWAITING_PEER_VERDICT,
	PIGEON_RESPONDER_REJECTED,
	PIGEON_RESPONDER_PAIRED,
	PIGEON_RESPONDER_ABORTED,
	PIGEON_RESPONDER_STATE_COUNT
} pigeon_responder_state;

// PairingCeremony initiator states.
typedef enum {
	PIGEON_INITIATOR_IDLE = 0,
	PIGEON_INITIATOR_CONNECTING_RELAY,
	PIGEON_INITIATOR_ABORTED,
	PIGEON_INITIATOR_AWAITING_MESSAGE2,
	PIGEON_INITIATOR_AWAITING_USER_VERDICT,
	PIGEON_INITIATOR_AWAITING_PEER_VERDICT,
	PIGEON_INITIATOR_REJECTED,
	PIGEON_INITIATOR_PAIRED,
	PIGEON_INITIATOR_STATE_COUNT
} pigeon_initiator_state;

// PairingCeremony message types.
typedef enum {
	PIGEON_PAIRINGCEREMONY_MSG_MESSAGE1 = 0,
	PIGEON_PAIRINGCEREMONY_MSG_MESSAGE2,
	PIGEON_PAIRINGCEREMONY_MSG_CONFIRM,
	PIGEON_PAIRINGCEREMONY_MSG_ACCEPT_TO_INITIATOR,
	PIGEON_PAIRINGCEREMONY_MSG_REJECT_TO_INITIATOR,
	PIGEON_PAIRINGCEREMONY_MSG_ACCEPT_TO_RESPONDER,
	PIGEON_PAIRINGCEREMONY_MSG_REJECT_TO_RESPONDER,
	PIGEON_PAIRINGCEREMONY_MSG_COUNT
} pairing_ceremony_msg_type;

// PairingCeremony actions.
typedef enum {
	PIGEON_PAIRINGCEREMONY_ACTION_REGISTER_RELAY = 0,
	PIGEON_PAIRINGCEREMONY_ACTION_MINT_TOKEN,
	PIGEON_PAIRINGCEREMONY_ACTION_WRITE_MESSAGE2,
	PIGEON_PAIRINGCEREMONY_ACTION_VERIFY_CONFIRM,
	PIGEON_PAIRINGCEREMONY_ACTION_STORE_RECORD,
	PIGEON_PAIRINGCEREMONY_ACTION_DECODE_TOKEN,
	PIGEON_PAIRINGCEREMONY_ACTION_WRITE_MESSAGE1,
	PIGEON_PAIRINGCEREMONY_ACTION_READ_MESSAGE2,
	PIGEON_PAIRINGCEREMONY_ACTION_COUNT
} pairing_ceremony_action_id;

// PairingCeremony events.
typedef enum {
	PIGEON_PAIRINGCEREMONY_EVENT_PAIR_BEGIN = 0,
	PIGEON_PAIRINGCEREMONY_EVENT_RELAY_REGISTERED,
	PIGEON_PAIRINGCEREMONY_EVENT_USER_ACCEPT,
	PIGEON_PAIRINGCEREMONY_EVENT_USER_REJECT,
	PIGEON_PAIRINGCEREMONY_EVENT_ABORT,
	PIGEON_PAIRINGCEREMONY_EVENT_TOKEN_ACCEPTED,
	PIGEON_PAIRINGCEREMONY_EVENT_RELAY_CONNECTED,
	PIGEON_PAIRINGCEREMONY_EVENT_RECV_MESSAGE1,
	PIGEON_PAIRINGCEREMONY_EVENT_RECV_CONFIRM,
	PIGEON_PAIRINGCEREMONY_EVENT_RECV_ACCEPT_TO_RESPONDER,
	PIGEON_PAIRINGCEREMONY_EVENT_RECV_REJECT_TO_RESPONDER,
	PIGEON_PAIRINGCEREMONY_EVENT_RECV_MESSAGE2,
	PIGEON_PAIRINGCEREMONY_EVENT_RECV_ACCEPT_TO_INITIATOR,
	PIGEON_PAIRINGCEREMONY_EVENT_RECV_REJECT_TO_INITIATOR,
	PIGEON_PAIRINGCEREMONY_EVENT_COUNT
} pairing_ceremony_event_id;

// Guard and action callback types.
typedef bool (*pigeon_guard_fn)(void *ctx);
typedef int  (*pigeon_action_fn)(void *ctx);
typedef void (*pigeon_change_fn)(const char *var_name, void *ctx);

// PairingCeremony responder state machine.
typedef struct {
	pigeon_responder_state state;
	const char * responder_token_psk; // one-time psk the responder minted into the token
	const char * responder_psk_consumed; // has a confirm record verified (consuming the psk)?
	const char * responder_peer_static; // initiator static key the responder authenticated from message 1
	const char * responder_peer_eph; // initiator ephemeral key from message 1
	const char * responder_secret; // pairing secret the responder sent in message 2
	const char * responder_code; // confirmation code from the responder's final handshake hash
	const char * responder_verdict; // the responder user's verdict
	const char * responder_peer_verdict; // the initiator's verdict as the responder received it
	pigeon_action_fn actions[PIGEON_PAIRINGCEREMONY_ACTION_COUNT];
	pigeon_change_fn on_change;
	void *userdata;
} pigeon_responder_machine;

void pigeon_responder_machine_init(pigeon_responder_machine *m);
int  pigeon_responder_handle_message(pigeon_responder_machine *m, pairing_ceremony_msg_type msg);
int  pigeon_responder_step(pigeon_responder_machine *m, pairing_ceremony_event_id event);

// PairingCeremony initiator state machine.
typedef struct {
	pigeon_initiator_state state;
	const char * initiator_token_static; // responder static key from the token
	const char * initiator_token_psk; // psk from the token
	const char * initiator_peer_eph; // responder ephemeral key from message 2
	const char * initiator_secret; // pairing secret decrypted from message 2
	const char * initiator_code; // confirmation code from the initiator's final handshake hash
	const char * initiator_verdict; // the initiator user's verdict
	const char * initiator_peer_verdict; // the responder's verdict as the initiator received it
	pigeon_action_fn actions[PIGEON_PAIRINGCEREMONY_ACTION_COUNT];
	pigeon_change_fn on_change;
	void *userdata;
} pigeon_initiator_machine;

void pigeon_initiator_machine_init(pigeon_initiator_machine *m);
int  pigeon_initiator_handle_message(pigeon_initiator_machine *m, pairing_ceremony_msg_type msg);
int  pigeon_initiator_step(pigeon_initiator_machine *m, pairing_ceremony_event_id event);

#endif // PIGEON_PAIRINGCEREMONY_GEN_H
