// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"os"
	"strings"
	"testing"
)

// TestT70IntegratePrereqBuildsFullVendorForCsdke2e (🎯T70) guards the wiring
// between test_tags and the prerequisite script: csdke2e links vendored
// ngtcp2/quictls as well as libsodium, so integrator gate -clean must not
// stop at sodium alone.
func TestT70IntegratePrereqBuildsFullVendorForCsdke2e(t *testing.T) {
	raw, err := os.ReadFile(".jevons-integrate-prereq.yaml")
	if err != nil {
		t.Fatalf("read prereq file: %v", err)
	}
	body := string(raw)
	if !strings.Contains(body, "csdke2e") {
		t.Fatalf("expected csdke2e in test_tags, got:\n%s", body)
	}
	if strings.Contains(body, "args: [libsodium]") {
		t.Fatalf("integrate prereq must not build only libsodium when csdke2e is gated:\n%s", body)
	}
	if strings.Contains(body, "args:") && !strings.Contains(body, "all") {
		t.Fatalf("integrate prereq args must request full vendor build (all), got:\n%s", body)
	}
	if !strings.Contains(body, "c/vendor/build.sh") {
		t.Fatalf("expected c/vendor/build.sh prerequisite script, got:\n%s", body)
	}
}
