// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package cwire

// #include "pigeon.h"
import "C"

// BackendAuthNonceStore tracks consumed auth nonces for a backend listener
// instance. The set is bounded (see PIGEON_AUTH_USED_NONCE_MAX in activation.h);
// when full, further activations fail closed until the store is replaced
// (e.g. new Register after Close). No automatic eviction.
type BackendAuthNonceStore struct {
	c C.pigeon_auth_nonce_store
}

// NewBackendAuthNonceStore initialises a mutex-protected used-nonce set.
func NewBackendAuthNonceStore() *BackendAuthNonceStore {
	s := &BackendAuthNonceStore{}
	C.pigeon_auth_nonce_store_init(&s.c)
	return s
}

// Close releases store resources (idempotent).
func (s *BackendAuthNonceStore) Close() {
	if s == nil {
		return
	}
	C.pigeon_auth_nonce_store_destroy(&s.c)
}

func (s *BackendAuthNonceStore) cPtr() *C.pigeon_auth_nonce_store {
	if s == nil {
		return nil
	}
	return &s.c
}
