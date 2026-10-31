// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package protocol_test

import (
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
)

func TestJitpackPrepareAndroidParsesOnBash32(t *testing.T) {
	root := repoRoot(t)
	script := filepath.Join(root, "scripts", "jitpack-prepare-android.sh")
	if out, err := exec.Command("/bin/bash", "-n", script).CombinedOutput(); err != nil {
		t.Fatalf("/bin/bash -n: %v\n%s", err, out)
	}
}

func androidSDKRoot() string {
	if androidHome := os.Getenv("ANDROID_HOME"); androidHome != "" {
		return androidHome
	}
	if androidHome := os.Getenv("ANDROID_SDK_ROOT"); androidHome != "" {
		return androidHome
	}
	home, _ := os.UserHomeDir()
	return filepath.Join(home, "Library", "Android", "sdk")
}

func TestCIOOracleNegativeSelfTestScript(t *testing.T) {
	sdk := androidSDKRoot()
	if st, err := os.Stat(sdk); err != nil || !st.IsDir() {
		t.Skipf("Android SDK not at %s; Kotlin oracle negative self-test needs ANDROID_HOME", sdk)
	}
	root := repoRoot(t)
	script := filepath.Join(root, "scripts", "ci-oracle-negative-test.sh")
	out, err := exec.Command("bash", script).CombinedOutput()
	if err != nil {
		t.Fatalf("ci-oracle-negative-test.sh: %v\n%s", err, out)
	}
}

func TestCIRunTLCScriptListsBullseyeModules(t *testing.T) {
	root := repoRoot(t)
	b, err := os.ReadFile(filepath.Join(root, "scripts", "ci-run-tlc.sh"))
	if err != nil {
		t.Fatal(err)
	}
	s := string(b)
	for _, mod := range []string{"PairingCeremony", "SessionEnrollment", "SessionMachine", "PathSwitch"} {
		if !strings.Contains(s, mod) {
			t.Fatalf("ci-run-tlc.sh missing module %q", mod)
		}
	}
}

func TestCIKotlinNegativeControlEnvGated(t *testing.T) {
	root := repoRoot(t)
	b, err := os.ReadFile(filepath.Join(root, "android", "pigeon", "src", "test", "kotlin", "com", "marcelocantos", "pigeon", "ci", "CiOracleNegativeControlTest.kt"))
	if err != nil {
		t.Fatal(err)
	}
	s := string(b)
	if !strings.Contains(s, "PIGEON_CI_ORACLE_NEGATIVE") {
		t.Fatal("CiOracleNegativeControlTest must be gated on PIGEON_CI_ORACLE_NEGATIVE")
	}
}

func TestPairingCeremonyBrokenOracleFixturePresent(t *testing.T) {
	root := repoRoot(t)
	p := filepath.Join(root, "formal", "testdata", "PairingCeremonyBroken.cfg")
	b, err := os.ReadFile(p)
	if err != nil {
		t.Fatal(err)
	}
	s := string(b)
	if !strings.Contains(s, "HonestPairingMatchesCodes") {
		t.Fatal("PairingCeremonyBroken.cfg must check a real PairingCeremony invariant")
	}
	if strings.Contains(s, "CIOacleNegativeNever") {
		t.Fatal("PairingCeremonyBroken.cfg must not use undefined invariant names")
	}
	modPath := filepath.Join(root, "formal", "PairingCeremonyOracleBroken.tla")
	mb, err := os.ReadFile(modPath)
	if err != nil {
		t.Fatal(err)
	}
	if !strings.Contains(string(mb), "oracle_broken") {
		t.Fatal("PairingCeremonyOracleBroken.tla missing DeriveCode mutation marker")
	}
}

func TestSessionEnrollmentBrokenOracleFixturePresent(t *testing.T) {
	root := repoRoot(t)
	p := filepath.Join(root, "formal", "testdata", "SessionEnrollmentBroken.cfg")
	b, err := os.ReadFile(p)
	if err != nil {
		t.Fatal(err)
	}
	s := string(b)
	if !strings.Contains(s, "NoNonceReuse") {
		t.Fatal("SessionEnrollmentBroken.cfg must check NoNonceReuse")
	}
	modPath := filepath.Join(root, "formal", "SessionEnrollmentOracleBroken.tla")
	mb, err := os.ReadFile(modPath)
	if err != nil {
		t.Fatal(err)
	}
	if !strings.Contains(string(mb), "auth_nonces_used' = auth_nonces_used") {
		t.Fatal("SessionEnrollmentOracleBroken.tla must omit nonce bookkeeping on verify")
	}
}

func TestSessionEnrollmentBrokenGuardOracleFixturePresent(t *testing.T) {
	root := repoRoot(t)
	p := filepath.Join(root, "formal", "testdata", "SessionEnrollmentBrokenGuard.cfg")
	b, err := os.ReadFile(p)
	if err != nil {
		t.Fatal(err)
	}
	if !strings.Contains(string(b), "AuthCheckImpliesFreshNonce") {
		t.Fatal("SessionEnrollmentBrokenGuard.cfg must check AuthCheckImpliesFreshNonce")
	}
	modPath := filepath.Join(root, "formal", "SessionEnrollmentOracleBrokenGuard.tla")
	mb, err := os.ReadFile(modPath)
	if err != nil {
		t.Fatal(err)
	}
	s := string(mb)
	idx := strings.Index(s, "backend_AuthCheck_to_SessionActive")
	if idx < 0 {
		t.Fatal("guard oracle missing verify transition")
	}
	if strings.Contains(s[idx:idx+500], "received_auth_nonce \\notin auth_nonces_used") {
		t.Fatal("guard oracle must drop verify freshness guard")
	}
}

func TestCIOOracleNegativeScriptRejectsParserOnlyFailures(t *testing.T) {
	root := repoRoot(t)
	script := filepath.Join(root, "scripts", "ci-oracle-negative-test.sh")
	b, err := os.ReadFile(script)
	if err != nil {
		t.Fatal(err)
	}
	s := string(b)
	for _, needle := range []string{
		"tlc_log_parser_or_cli_failure",
		"tlc_log_semantic_invariant_violation",
		"PairingCeremonyOracleBroken",
		"SessionEnrollmentOracleBroken",
		"SessionEnrollmentOracleBrokenGuard",
		"CLI typo must not count",
		"undefined invariant cfg must not count",
	} {
		if !strings.Contains(s, needle) {
			t.Fatalf("ci-oracle-negative-test.sh missing %q guard", needle)
		}
	}
}
