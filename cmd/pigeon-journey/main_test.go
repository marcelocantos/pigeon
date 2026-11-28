// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package main

import (
	"slices"
	"strings"
	"testing"
)

// The journey's coverage is every SDK; dropping one from the list would
// let `make journey` pass without it.
func TestJourneyCoversEverySDK(t *testing.T) {
	want := []string{"go", "c", "swift", "kotlin", "typescript"}
	if !slices.Equal(allSDKs, want) {
		t.Fatalf("allSDKs = %v, want %v", allSDKs, want)
	}
}

func TestParseResultRejectsAnythingButTheFullLine(t *testing.T) {
	const peer = "backend-id"
	good := "JOURNEY-RESULT sdk=c code=123456 peer=backend-id stream=ok datagram=ok close=ok"
	if err := parseResult(good, "c", "123456", peer); err != nil {
		t.Fatalf("good line rejected: %v", err)
	}
	for _, bad := range []string{
		"",
		"RESULT sdk=c code=123456 peer=backend-id stream=ok datagram=ok close=ok",
		strings.Replace(good, "sdk=c", "sdk=go", 1),
		strings.Replace(good, "code=123456", "code=654321", 1),
		strings.Replace(good, "peer=backend-id", "peer=other", 1),
		strings.Replace(good, "stream=ok", "stream=skipped", 1),
		strings.Replace(good, " datagram=ok", "", 1),
		strings.Replace(good, "close=ok", "close=lost", 1),
		good + " junk",
	} {
		if err := parseResult(bad, "c", "123456", peer); err == nil {
			t.Errorf("accepted %q", bad)
		}
	}
}

// A skipped SDK is a failure, never a pass.
func TestSkipIsAFailure(t *testing.T) {
	v := &verdicts{}
	v.pass("sdk=go ok")
	v.failf("sdk=c skipped (-only)")
	if !v.fail {
		t.Fatal("a skipped SDK did not fail the run")
	}
}
