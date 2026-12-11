// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package protocol_test

import (
	"os"
	"path/filepath"
	"slices"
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

type workflowStep struct {
	Name             string `yaml:"name"`
	Uses             string `yaml:"uses"`
	Run              string `yaml:"run"`
	If               string `yaml:"if"`
	ContinueOnError  any    `yaml:"continue-on-error"`
	WorkingDirectory string `yaml:"working-directory"`
}

type workflowFile struct {
	Jobs map[string]struct {
		Needs           []string       `yaml:"needs"`
		If              string         `yaml:"if"`
		ContinueOnError any            `yaml:"continue-on-error"`
		Steps           []workflowStep `yaml:"steps"`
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

// 🎯T97.1: every TLC model runs through the vacuity gate, the gate is
// shown red on the March 2026 model, and the CI tlc job can build it.
func TestTLCRunsThroughTheVacuityGate(t *testing.T) {
	root := repoRoot(t)
	b, err := os.ReadFile(filepath.Join(root, "scripts", "ci-run-tlc.sh"))
	if err != nil {
		t.Fatal(err)
	}
	script := string(b)
	for _, needle := range []string{
		"go build -o \"$gate/tlcgate\" ./cmd/tlcgate",
		"\"$gate/tlcgate\" -jar formal/tla2tools.jar \"${model_files[@]}\"",
		"-expect-vacuous formal/testdata/march2026/PairingCeremony.tla",
	} {
		if !strings.Contains(script, needle) {
			t.Fatalf("scripts/ci-run-tlc.sh missing %q", needle)
		}
	}
	if strings.Contains(script, "./tlc \"$mod\"") {
		t.Fatal("scripts/ci-run-tlc.sh runs a model outside the vacuity gate")
	}
	wf := parseCIWorkflow(t)
	findStep(t, wf, "tlc", "bash scripts/ci-run-tlc.sh")
	hasGo := false
	for _, st := range wf.Jobs["tlc"].Steps {
		if strings.HasPrefix(st.Uses, "actions/setup-go@") {
			hasGo = true
		}
	}
	if !hasGo {
		t.Fatal("ci.yml tlc job does not set up Go, which scripts/ci-run-tlc.sh needs to build cmd/tlcgate")
	}
	for _, f := range []string{"formal/CutoverProtocol.tla", "formal/CutoverProtocol.cfg"} {
		if _, err := os.Stat(filepath.Join(root, f)); err == nil {
			t.Fatalf("%s is back; it modelled a v1 cutover design and nothing ran it", f)
		}
	}
}

// Every TLA+ model in formal/ runs through the vacuity gate, or is named
// here with the reason it does not. The *OracleBroken forks belong to
// scripts/ci-oracle-negative-test.sh. *Mutant modules are the copies
// scripts/ci-run-tlc.sh writes while it runs and removes when it ends;
// `make bullseye` runs that script beside this test.
var tlcModelsNotInTheGate = map[string]string{}

func TestEveryTLAModelRunsInTheGate(t *testing.T) {
	root := repoRoot(t)
	b, err := os.ReadFile(filepath.Join(root, "scripts", "ci-run-tlc.sh"))
	if err != nil {
		t.Fatal(err)
	}
	var listed []string
	for _, line := range strings.Split(string(b), "\n") {
		if rest, ok := strings.CutPrefix(line, "models=("); ok {
			listed = strings.Fields(strings.TrimSuffix(rest, ")"))
		}
	}
	if len(listed) == 0 {
		t.Fatal("scripts/ci-run-tlc.sh has no models=(...) line")
	}
	files, err := filepath.Glob(filepath.Join(root, "formal", "*.tla"))
	if err != nil {
		t.Fatal(err)
	}
	for _, f := range files {
		mod := strings.TrimSuffix(filepath.Base(f), ".tla")
		if strings.HasSuffix(mod, "OracleBroken") || strings.HasSuffix(mod, "Mutant") || slices.Contains(listed, mod) {
			continue
		}
		if _, ok := tlcModelsNotInTheGate[mod]; !ok {
			t.Errorf("formal/%s.tla is not run by scripts/ci-run-tlc.sh and has no recorded reason", mod)
		}
	}
	for mod := range tlcModelsNotInTheGate {
		if slices.Contains(listed, mod) {
			t.Errorf("%s runs in the gate now; drop it from tlcModelsNotInTheGate", mod)
		}
	}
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
	want := []string{"test", "web-e2e", "amalgamate", "swift-test", "fuzz", "hardening", "tlc", "kotlin", "journey", "tamper", "sdlc", "image-scan"}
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

// findStep returns the job's step whose run command contains needle.
func findStep(t *testing.T, wf workflowFile, job, needle string) workflowStep {
	t.Helper()
	j, ok := wf.Jobs[job]
	if !ok {
		t.Fatalf("ci.yml missing job %q", job)
	}
	if j.If != "" || j.ContinueOnError != nil {
		t.Fatalf("job %q is conditional or may fail silently (if=%q continue-on-error=%v)", job, j.If, j.ContinueOnError)
	}
	for _, st := range j.Steps {
		if strings.Contains(st.Run, needle) {
			if st.If != "" || st.ContinueOnError != nil {
				t.Fatalf("job %q step %q is conditional or may fail silently", job, st.Name)
			}
			return st
		}
	}
	t.Fatalf("job %q has no step running %q", job, needle)
	return workflowStep{}
}

// 🎯T73.13: the journey is a CI job that deploy waits on, it runs the
// journey without a way to pass while skipping it, and its script runs
// `make journey`.
func TestCIRunsTheJourney(t *testing.T) {
	wf := parseCIWorkflow(t)
	findStep(t, wf, "journey", "scripts/ci-journey.sh")
	body, err := os.ReadFile(filepath.Join(repoRoot(t), "scripts", "ci-journey.sh"))
	if err != nil {
		t.Fatal(err)
	}
	script := string(body)
	if !strings.Contains(script, "make journey") || !strings.Contains(script, "set -euo pipefail") {
		t.Fatal("scripts/ci-journey.sh must run `make journey` under set -euo pipefail")
	}
	for _, hollow := range []string{"|| true", "|| :", "-only"} {
		if strings.Contains(script, hollow) {
			t.Fatalf("scripts/ci-journey.sh contains %q", hollow)
		}
	}
}

// The web job runs the node suite as well as the browser E2E.
func TestCIWebJobRunsNodeTests(t *testing.T) {
	st := findStep(t, parseCIWorkflow(t), "web-e2e", "npm test")
	if st.WorkingDirectory != "web" {
		t.Fatalf("npm test runs in %q, want web", st.WorkingDirectory)
	}
}

// makeTarget returns the recipe of a Makefile target: the lines after
// "<name>:" up to the next blank line.
func makeTarget(t *testing.T, makefile, name string) string {
	t.Helper()
	_, rest, ok := strings.Cut(makefile, "\n"+name+":")
	if !ok {
		t.Fatalf("Makefile has no %q target", name)
	}
	recipe, _, _ := strings.Cut(rest, "\n\n")
	return recipe
}

// 🎯T73.13: `make bullseye` runs the journey as its own step, with no
// skip path, and journey-only passes every SDK's client to the journey.
func TestBullseyeRunsTheJourney(t *testing.T) {
	b, err := os.ReadFile(filepath.Join(repoRoot(t), "Makefile"))
	if err != nil {
		t.Fatal(err)
	}
	makefile := string(b)
	bullseye := makeTarget(t, makefile, "bullseye")
	if !strings.Contains(bullseye, "journey-only > $(BULLSEYE_OUT)/journey.log") {
		t.Fatal("bullseye does not run journey-only into its journey step")
	}
	var steps string
	for _, line := range strings.Split(bullseye, "\n") {
		if _, after, ok := strings.Cut(line, "for step in "); ok {
			steps, _, _ = strings.Cut(after, ";")
		}
	}
	if !slicesContains(strings.Fields(steps), "journey") {
		t.Fatalf("bullseye's summary does not check the journey step (steps: %q)", steps)
	}
	start := strings.Index(bullseye, "journey-only > $(BULLSEYE_OUT)/journey.log")
	end := strings.Index(bullseye[start:], "journey.status )")
	if end < 0 || strings.Contains(bullseye[start:start+end], "skipped") {
		t.Fatal("bullseye's journey step has a skip path")
	}
	journey := makeTarget(t, makefile, "journey-only")
	for _, flag := range []string{"pigeon-journey", "-relay-bin", "-c-client", "-swift-client", "-web-fixture", "-jdk"} {
		if !strings.Contains(journey, flag) {
			t.Fatalf("journey-only does not pass %s", flag)
		}
	}
	if strings.Contains(journey, "-only") {
		t.Fatal("journey-only restricts the SDKs")
	}
}

// 🎯T97.16: `make bullseye` runs the admission flood against the relay
// binary as its own step with no skip path; `make flood` runs it without
// -short; and the CI test job runs `make flood` as a step of its own.
func TestBullseyeAndCIRunTheFlood(t *testing.T) {
	b, err := os.ReadFile(filepath.Join(repoRoot(t), "Makefile"))
	if err != nil {
		t.Fatal(err)
	}
	makefile := string(b)
	bullseye := makeTarget(t, makefile, "bullseye")
	const run = "$(MAKE) --no-print-directory flood > $(BULLSEYE_OUT)/flood.log"
	if !strings.Contains(bullseye, run) {
		t.Fatal("bullseye does not run flood into its flood step")
	}
	var steps string
	for _, line := range strings.Split(bullseye, "\n") {
		if _, after, ok := strings.Cut(line, "for step in "); ok {
			steps, _, _ = strings.Cut(after, ";")
		}
	}
	if !slicesContains(strings.Fields(steps), "flood") {
		t.Fatalf("bullseye's summary does not check the flood step (steps: %q)", steps)
	}
	start := strings.Index(bullseye, run)
	end := strings.Index(bullseye[start:], "flood.status )")
	if end < 0 || strings.Contains(bullseye[start:start+end], "skipped") {
		t.Fatal("bullseye's flood step has a skip path")
	}
	flood := makeTarget(t, makefile, "flood")
	if !strings.Contains(flood, "TestAdmissionFlood") || strings.Contains(flood, "-short") {
		t.Fatalf("make flood must run TestAdmissionFlood (which includes the relay binary variant) without -short:\n%s", flood)
	}
	findStep(t, parseCIWorkflow(t), "test", "make flood")
}

// 🎯T99: the C transport's seam tests (c/test/test_ngtcp2_fin.c under
// ASan and UBSan) ran in no gate for a while, and the C core's tests ran
// on macOS only, where LeakSanitizer does not exist. They run in `make
// bullseye`'s test-c step, and in the CI job that builds the vendored
// ngtcp2 and OpenSSL on Linux, where the runs also check for leaks.
func TestCTestsRunInTheGateAndInCI(t *testing.T) {
	b, err := os.ReadFile(filepath.Join(repoRoot(t), "Makefile"))
	if err != nil {
		t.Fatal(err)
	}
	bullseye := makeTarget(t, string(b), "bullseye")
	wf := parseCIWorkflow(t)
	for _, target := range []string{"test-c-only", "test-c-asan-only", "test-c-ngtcp2-unit", "test-c-ngtcp2-seam"} {
		if !strings.Contains(bullseye, "$(MAKE) "+target) {
			t.Errorf("make bullseye does not run %s", target)
		}
		// The step is a bare `make <target>`: a `make a b` line would
		// pass the substring check for b while hiding a failure of a.
		st := findStep(t, wf, "fuzz", "make "+target)
		if strings.TrimSpace(st.Run) != "make "+target {
			t.Errorf("fuzz job step %q runs %q, want exactly make %s", st.Name, st.Run, target)
		}
	}
}

// 🎯T99: no test target is called by no gate. The check and its own tests
// are one step of `make bullseye` and of CI's sdlc job.
func TestTestTargetCheckIsAGateStepAndInCI(t *testing.T) {
	b, err := os.ReadFile(filepath.Join(repoRoot(t), "Makefile"))
	if err != nil {
		t.Fatal(err)
	}
	makefile := string(b)
	bullseye := makeTarget(t, makefile, "bullseye")
	if !strings.Contains(bullseye, "$(MAKE) -s test-wiring > $(BULLSEYE_OUT)/test-wiring.log") {
		t.Fatal("make bullseye does not run test-wiring into its own step")
	}
	var steps string
	for _, line := range strings.Split(bullseye, "\n") {
		if _, after, ok := strings.Cut(line, "for step in "); ok {
			steps, _, _ = strings.Cut(after, ";")
		}
	}
	if !slicesContains(strings.Fields(steps), "test-wiring") {
		t.Fatalf("bullseye's summary does not check the test-wiring step (steps: %q)", steps)
	}
	wiring := makeTarget(t, makefile, "test-wiring")
	if !strings.Contains(wiring, "check-test-targets") || !strings.Contains(wiring, "check-test-targets-tests") {
		t.Fatalf("test-wiring does not run the check and its tests: %q", wiring)
	}
	if !strings.Contains(makeTarget(t, makefile, "check-test-targets"), "python3 -I scripts/check-test-targets.py") ||
		!strings.Contains(makeTarget(t, makefile, "check-test-targets-tests"), "python3 -I scripts/tests/test_check_test_targets.py") {
		t.Fatal("the check-test-targets targets do not run the script and its tests")
	}
	st := findStep(t, parseCIWorkflow(t), "sdlc", "make test-wiring")
	if strings.TrimSpace(st.Run) != "make test-wiring" {
		t.Fatalf("sdlc step %q runs %q, want make test-wiring", st.Name, st.Run)
	}
}

// 🎯T99: the TypeScript, Swift and Kotlin clients against the hostile relay
// are a step of `make bullseye` (alone, after the rest) and, through `make
// tamper`, of CI's tamper job.
func TestBullseyeRunsTheTamperClients(t *testing.T) {
	b, err := os.ReadFile(filepath.Join(repoRoot(t), "Makefile"))
	if err != nil {
		t.Fatal(err)
	}
	bullseye := makeTarget(t, string(b), "bullseye")
	if !strings.Contains(bullseye, "tamper-clients > $(BULLSEYE_OUT)/tamper-clients.log") {
		t.Fatal("bullseye does not run tamper-clients into its own step")
	}
	var steps string
	for _, line := range strings.Split(bullseye, "\n") {
		if _, after, ok := strings.Cut(line, "for step in "); ok {
			steps, _, _ = strings.Cut(after, ";")
		}
	}
	if !slicesContains(strings.Fields(steps), "tamper-clients") {
		t.Fatalf("bullseye's summary does not check the tamper-clients step (steps: %q)", steps)
	}
	if !strings.Contains(makeTarget(t, string(b), "tamper"), "tamper-only tamper-clients") {
		t.Fatal("make tamper (CI's tamper job) does not run tamper-clients")
	}
	findStep(t, parseCIWorkflow(t), "tamper", "scripts/ci-tamper.sh")
}

func slicesContains(xs []string, x string) bool {
	for _, v := range xs {
		if v == x {
			return true
		}
	}
	return false
}

// 🎯T97.9: the security-claims gate is the last step of make bullseye (it
// reads the other steps' logs, so it runs after all of them, with no skip
// path), the steps whose results it reads print per-test results (go test
// -v; Gradle's test logging), and CI runs it: statically in the sdlc job and
// against the logs of the jobs that produce them.
func TestBullseyeAndCIRunTheSecurityClaimsGate(t *testing.T) {
	b, err := os.ReadFile(filepath.Join(repoRoot(t), "Makefile"))
	if err != nil {
		t.Fatal(err)
	}
	makefile := string(b)
	bullseye := makeTarget(t, makefile, "bullseye")
	const run = "$(MAKE) --no-print-directory security-claims BULLSEYE_OUT=$(BULLSEYE_OUT) > $(BULLSEYE_OUT)/security-claims.log"
	start := strings.Index(bullseye, run)
	if start < 0 {
		t.Fatal("bullseye does not run the security-claims gate into its own step")
	}
	if prev := strings.Index(bullseye, "tamper-clients > $(BULLSEYE_OUT)/tamper-clients.log"); prev < 0 || prev > start {
		t.Fatal("bullseye's security-claims step does not come after the tamper-clients step: it reads every other step's log")
	}
	end := strings.Index(bullseye[start:], "security-claims.status )")
	if end < 0 || strings.Contains(bullseye[start:start+end], "skipped") {
		t.Fatal("bullseye's security-claims step has a skip path")
	}
	var steps string
	for _, line := range strings.Split(bullseye, "\n") {
		if _, after, ok := strings.Cut(line, "for step in "); ok {
			steps, _, _ = strings.Cut(after, ";")
		}
	}
	fields := strings.Fields(steps)
	if len(fields) == 0 || fields[len(fields)-1] != "security-claims" {
		t.Fatalf("bullseye's summary does not end with the security-claims step (steps: %q)", steps)
	}
	// The gate decides whether a test ran from these steps' logs: they must
	// say which tests ran.
	for _, needle := range []string{
		"go test -v -count=1 -short -timeout=300s ./... > $(BULLSEYE_OUT)/gotest.log",
		"go test -v -tags csdke2e -count=1 -timeout=180s ./c/test/csdke2e/",
		":pigeon:cleanTest :pigeon:test",
	} {
		if !strings.Contains(bullseye, needle) {
			t.Fatalf("bullseye no longer has %q: the security-claims gate reads its log", needle)
		}
	}
	for target, needle := range map[string]string{
		"flood":          "go test -v ",
		"tamper-only":    "go test -v ",
		"tamper-clients": "go test -v ",
	} {
		if !strings.Contains(makeTarget(t, makefile, target), needle) {
			t.Fatalf("make %s does not run go test -v: the security-claims gate reads its log", target)
		}
	}
	gradle, err := os.ReadFile(filepath.Join(repoRoot(t), "android", "pigeon", "build.gradle.kts"))
	if err != nil {
		t.Fatal(err)
	}
	if !strings.Contains(string(gradle), "testLogging") {
		t.Fatal("the Kotlin tests log nothing per test: the security-claims gate reads kotlin.log")
	}
	if !strings.Contains(makeTarget(t, makefile, "security-claims"), "check-security-claims.py") ||
		!strings.Contains(makeTarget(t, makefile, "security-claims-static"), "--steps none") {
		t.Fatal("the security-claims make targets do not run the script")
	}

	wf := parseCIWorkflow(t)
	findStep(t, wf, "sdlc", "make security-claims-static")
	findStep(t, wf, "test", "check-security-claims.py --no-git --steps gotest,flood")
	findStep(t, wf, "tlc", "check-security-claims.py --no-git --steps tlc,proverif")
	tamper, err := os.ReadFile(filepath.Join(repoRoot(t), "scripts", "ci-tamper.sh"))
	if err != nil {
		t.Fatal(err)
	}
	if !strings.Contains(string(tamper), "check-security-claims.py --no-git --steps tamper,tamper-clients") {
		t.Fatal("scripts/ci-tamper.sh does not run the security-claims gate on its logs")
	}
}
