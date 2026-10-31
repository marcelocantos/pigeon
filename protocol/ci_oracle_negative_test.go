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
	for _, mod := range []string{"PairingCeremony", "SessionMachine", "PathSwitch"} {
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
	if !strings.Contains(string(b), "CIOacleNegativeNever") {
		t.Fatal("PairingCeremonyBroken.cfg missing synthetic failing invariant")
	}
}
