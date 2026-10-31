// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package protocol

import (
	"fmt"
	"strings"
)

var sessionEnrollmentAdversaryVars = map[string]bool{
	"adversary_knowledge":  true,
	"adversary_keys":       true,
	"adv_saved_client_pub": true,
	"adv_saved_server_pub": true,
	"cli_entered_code":     true,
	"current_token":        true,
}

func isSessionEnrollmentAdversaryVar(name string, phase *Phase, protocolName string) bool {
	if protocolName != "Session" || phase == nil || phase.Name != "Pairing" || !phase.Adversary {
		return false
	}
	return sessionEnrollmentAdversaryVars[name]
}

func appendSessionEnrollmentAdversary(b *strings.Builder, p *Protocol, allVarNames []string, actionNames *[]string) {
	if p.Name != "Session" || p.AdvGuard == "" {
		return
	}
	pairingGuard := p.AdvGuard
	replayGuard := `backend_state = backend_Paired`
	type adv struct {
		name  string
		guard string
		body  string
	}
	actions := []adv{
		{
			name:  "Adv_QR_shoulder_surf",
			guard: pairingGuard,
			body: `    /\ current_token /= "none"
    /\ adversary_knowledge' = adversary_knowledge \union {[type |-> "qr_token", token |-> current_token]}
`,
		},
		{
			name:  "Adv_MitM_pair_hello",
			guard: pairingGuard,
			body: `    /\ received_pair_hello.type = MSG_pair_hello
    /\ adv_saved_client_pub' = received_pair_hello.pubkey
    /\ received_pair_hello' = [type |-> MSG_pair_hello, token |-> received_pair_hello.token, pubkey |-> adv_ecdh_pub]
`,
		},
		{
			name:  "Adv_MitM_pair_hello_ack",
			guard: pairingGuard,
			body: `    /\ received_pair_hello_ack.type = MSG_pair_hello_ack
    /\ adv_saved_server_pub' = received_pair_hello_ack.pubkey
    /\ adversary_keys' = adversary_keys \union {DeriveKey(adv_ecdh_pub, adv_saved_server_pub), DeriveKey(adv_ecdh_pub, adv_saved_client_pub)}
    /\ received_pair_hello_ack' = [type |-> MSG_pair_hello_ack, pubkey |-> adv_ecdh_pub]
`,
		},
		{
			name:  "Adv_MitM_reencrypt_secret",
			guard: pairingGuard,
			body: `    /\ received_pair_complete.type = MSG_pair_complete
    /\ received_pair_complete.key \in adversary_keys
    /\ adversary_knowledge' = adversary_knowledge \union {[type |-> "plaintext_secret", secret |-> received_pair_complete.secret]}
    /\ received_pair_complete' = [type |-> MSG_pair_complete, key |-> DeriveKey(adv_ecdh_pub, adv_saved_client_pub), secret |-> received_pair_complete.secret]
`,
		},
		{
			name:  "Adv_concurrent_pair",
			guard: pairingGuard,
			body: `    /\ current_token /= "none"
    /\ \E m \in adversary_knowledge : m = [type |-> "qr_token", token |-> current_token]
    /\ received_pair_hello.type = "none"
    /\ received_pair_hello' = [type |-> MSG_pair_hello, token |-> current_token, pubkey |-> adv_ecdh_pub]
`,
		},
		{
			name:  "Adv_token_bruteforce",
			guard: pairingGuard,
			body: `    /\ received_pair_hello.type = "none"
    /\ received_pair_hello' = [type |-> MSG_pair_hello, token |-> "fake_token", pubkey |-> adv_ecdh_pub]
`,
		},
		{
			name:  "Adv_code_guess",
			guard: pairingGuard,
			body: `    /\ backend_state = backend_WaitingForCode
    /\ cli_entered_code' = <<"guess", "000000">>
`,
		},
		{
			name:  "Adv_session_replay",
			guard: replayGuard,
			body: `    /\ \E m \in adversary_knowledge : m.type = MSG_auth_request
    /\ received_auth_request.type = "none"
    /\ \E m \in {mm \in adversary_knowledge : mm.type = MSG_auth_request} :
         received_auth_request' = m
`,
		},
		{
			name:  "Adv_capture_auth_request",
			guard: pairingGuard,
			body: `    /\ received_auth_request.type = MSG_auth_request
    /\ adversary_knowledge' = adversary_knowledge \union {received_auth_request}
`,
		},
	}

	for _, a := range actions {
		modified := adversaryModifiedVars(a.name)
		fmt.Fprintf(b, "\\* Adversary: %s\n", strings.TrimPrefix(a.name, "Adv_"))
		fmt.Fprintf(b, "%s ==\n", a.name)
		fmt.Fprintf(b, "    /\\ %s\n", a.guard)
		b.WriteString(a.body)
		var unchanged []string
		for _, v := range allVarNames {
			if !modified[v] {
				unchanged = append(unchanged, v)
			}
		}
		if len(unchanged) > 0 {
			fmt.Fprintf(b, "    /\\ UNCHANGED <<%s>>\n", strings.Join(unchanged, ", "))
		}
		b.WriteString("\n")
		*actionNames = append(*actionNames, a.name)
	}
}

func adversaryModifiedVars(action string) map[string]bool {
	m := map[string]bool{}
	switch action {
	case "Adv_QR_shoulder_surf":
		m["adversary_knowledge"] = true
	case "Adv_MitM_pair_hello":
		m["adv_saved_client_pub"] = true
		m["received_pair_hello"] = true
	case "Adv_MitM_pair_hello_ack":
		m["adv_saved_server_pub"] = true
		m["adversary_keys"] = true
		m["received_pair_hello_ack"] = true
	case "Adv_MitM_reencrypt_secret":
		m["adversary_knowledge"] = true
		m["received_pair_complete"] = true
	case "Adv_concurrent_pair":
		m["received_pair_hello"] = true
	case "Adv_token_bruteforce":
		m["received_pair_hello"] = true
	case "Adv_code_guess":
		m["cli_entered_code"] = true
	case "Adv_session_replay":
		m["received_auth_request"] = true
	case "Adv_capture_auth_request":
		m["adversary_knowledge"] = true
	}
	return m
}

// appendSessionEnrollmentHonestCodeEntry adds a non-adversary step the YAML
// omits: pairing TLC must be able to enter the correct confirmation code.
func appendSessionEnrollmentHonestCodeEntry(b *strings.Builder, allVarNames []string, actionNames *[]string) {
	modified := map[string]bool{"cli_entered_code": true}
	fmt.Fprintf(b, "\\* Honest user enters the displayed confirmation code\n")
	fmt.Fprintf(b, "Honest_cli_code_enter ==\n")
	fmt.Fprintf(b, `    /\ backend_state = backend_WaitingForCode
    /\ client_code = backend_code
    /\ client_code /= <<"none">>
    /\ cli_entered_code' = client_code
`)
	var unchanged []string
	for _, v := range allVarNames {
		if !modified[v] {
			unchanged = append(unchanged, v)
		}
	}
	if len(unchanged) > 0 {
		fmt.Fprintf(b, "    /\\ UNCHANGED <<%s>>\n", strings.Join(unchanged, ", "))
	}
	b.WriteString("\n")
	*actionNames = append(*actionNames, "Honest_cli_code_enter")
}
