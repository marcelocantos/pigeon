// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package protocol_test

import (
	"os"
	"path/filepath"
	"strings"
	"testing"

	"gopkg.in/yaml.v3"
)

func repoRoot(t *testing.T) string {
	t.Helper()
	dir, err := os.Getwd()
	if err != nil {
		t.Fatal(err)
	}
	for {
		if _, err := os.Stat(filepath.Join(dir, "go.mod")); err == nil {
			if _, err := os.Stat(filepath.Join(dir, ".github", "workflows", "ci.yml")); err == nil {
				return dir
			}
		}
		parent := filepath.Dir(dir)
		if parent == dir {
			t.Fatal("repo root not found")
		}
		dir = parent
	}
}

type workflowFile struct {
	Jobs map[string]struct {
		Needs []string `yaml:"needs"`
	} `yaml:"jobs"`
}

func parseCIWorkflow(t *testing.T) workflowFile {
	t.Helper()
	root := repoRoot(t)
	b, err := os.ReadFile(filepath.Join(root, ".github", "workflows", "ci.yml"))
	if err != nil {
		t.Fatal(err)
	}
	var wf workflowFile
	if err := yaml.Unmarshal(b, &wf); err != nil {
		t.Fatalf("ci.yml: %v", err)
	}
	return wf
}

func TestCIWorkflowHasTLCAndKotlinJobs(t *testing.T) {
	wf := parseCIWorkflow(t)
	for _, job := range []string{"tlc", "kotlin"} {
		if _, ok := wf.Jobs[job]; !ok {
			t.Fatalf("ci.yml missing job %q", job)
		}
	}
}

func TestCIDeployNeedsCorrectnessJobs(t *testing.T) {
	wf := parseCIWorkflow(t)
	deploy, ok := wf.Jobs["deploy"]
	if !ok {
		t.Fatal("ci.yml missing deploy job")
	}
	want := []string{"test", "web-e2e", "amalgamate", "swift-test", "fuzz", "tlc", "kotlin", "sdlc"}
	if len(deploy.Needs) != len(want) {
		t.Fatalf("deploy.needs = %v, want %v", deploy.Needs, want)
	}
	for i, w := range want {
		if deploy.Needs[i] != w {
			t.Fatalf("deploy.needs[%d] = %q, want %q (full=%v)", i, deploy.Needs[i], w, deploy.Needs)
		}
	}
}

func TestCIWorkflowFailClosedDeployNeedsGoTestOnly(t *testing.T) {
	got := parseCIWorkflow(t).Jobs["deploy"].Needs
	if len(got) == 1 && got[0] == "test" {
		t.Fatal("production ci.yml still deploys on go test only")
	}
}

func TestCIOOracleNegativeScriptPresent(t *testing.T) {
	root := repoRoot(t)
	script := filepath.Join(root, "scripts", "ci-oracle-negative-test.sh")
	st, err := os.Stat(script)
	if err != nil {
		t.Fatal(err)
	}
	if st.Mode()&0111 == 0 {
		t.Fatal("ci-oracle-negative-test.sh must be executable")
	}
}

func TestMakefileGenerateIncludesSessionAndPathSwitch(t *testing.T) {
	root := repoRoot(t)
	b, err := os.ReadFile(filepath.Join(root, "Makefile"))
	if err != nil {
		t.Fatal(err)
	}
	makefile := string(b)
	for _, needle := range []string{
		"protocol/session.yaml",
		"protocol/pathswitch.yaml",
		"--root-pkg=pigeon",
	} {
		if !strings.Contains(makefile, needle) {
			t.Fatalf("Makefile generate missing %q", needle)
		}
	}
}

func TestCIGeneratedDriftScriptPresent(t *testing.T) {
	root := repoRoot(t)
	script := filepath.Join(root, "scripts", "ci-check-generated-drift.sh")
	st, err := os.Stat(script)
	if err != nil {
		t.Fatal(err)
	}
	if st.Mode()&0111 == 0 {
		t.Fatal("ci-check-generated-drift.sh must be executable")
	}
	body, err := os.ReadFile(script)
	if err != nil {
		t.Fatal(err)
	}
	if !strings.Contains(string(body), "git diff --exit-code") {
		t.Fatal("drift script must fail closed on any dirty path")
	}
}

func TestPathSwitchTLADeclaresSendRecvVar(t *testing.T) {
	root := repoRoot(t)
	b, err := os.ReadFile(filepath.Join(root, "formal", "PathSwitch.tla"))
	if err != nil {
		t.Fatal(err)
	}
	s := string(b)
	if !strings.Contains(s, "received_relay_resumed") {
		t.Fatal("PathSwitch.tla missing received_relay_resumed (send recv struct)")
	}
	if !strings.Contains(s, "Min(a, b)") {
		t.Fatal("PathSwitch.tla missing Min operator")
	}
}
