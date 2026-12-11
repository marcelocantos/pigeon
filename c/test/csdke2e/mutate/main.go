// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Command mutate proves the tamper harness (c/test/csdke2e, 🎯T97.4) can
// fail. For each tamper class it plants one defect in the C core, one at
// a time, rebuilds, runs the scenarios that should catch it, and
// requires the harness to go red; it then restores the source. A
// control run of the same scenarios on the unmutated core must be green
// first, or a red proves nothing.
//
//	go run ./c/test/csdke2e/mutate            # every mutant
//	go run ./c/test/csdke2e/mutate -only dg-window-skip,nonce-fixed
//	go run ./c/test/csdke2e/mutate -list
//
// It edits c/src and c/include in the working tree and always restores
// them (git checkout), so run it on a tree whose C sources are committed.
package main

import (
	"bytes"
	"crypto/sha256"
	"encoding/hex"
	"flag"
	"fmt"
	"os"
	"os/exec"
	"os/signal"
	"path/filepath"
	"regexp"
	"strings"
	"time"
)

// A mutant is one planted defect.
type mutant struct {
	name  string
	class string // the tamper class it stands for
	file  string // relative to the repository root
	edits [][2]string
	// all replaces every occurrence of each edit's old text (otherwise
	// the old text must occur exactly once).
	all bool
	// only is the harness's TAMPER_ONLY selection: scenarios that must
	// notice the defect.
	only string
}

var mutants = []mutant{
	{name: "dg-window-skip", class: "datagram duplicate / replay within the window",
		file: "c/src/record.c", only: "dg-dup-all/c2b+go-go,dg-dup-all/b2c+c-c,dg-replay-window/c2b+go-go,dg-replay-window/b2c+c-c",
		edits: [][2]string{
			{"if (!pigeon_record_window_check(w, q)) return PIGEON_RECORD_ERR_REPLAY;", "(void)0; /* mutant: no replay check */"},
			{"if (!pigeon_record_window_commit(w, q)) {", "(void)pigeon_record_window_commit(w, q);\n    if (0) {"},
		}},
	{name: "dg-window-too-old", class: "datagram replay beyond the window",
		file: "c/src/record.c", only: "dg-replay-old/c2b+go-go,dg-replay-old/b2c+c-c",
		edits: [][2]string{
			{"if (d >= w->size) return false; // too old", "/* mutant: too old is accepted */"},
		}},
	{name: "dg-tag-skip", class: "datagram injected or forged",
		file: "c/src/record.c", only: "dg-inject/c2b+go-go,dg-inject/b2c+c-c,dg-flip-all/c2b+go-go",
		edits: [][2]string{
			{"in, PIGEON_RECORD_DATAGRAM_SEQ_LEN, nonce, key) != 0) {", "in, PIGEON_RECORD_DATAGRAM_SEQ_LEN, nonce, key) != 0 && 0) {"},
		}},
	{name: "dg-channel-ignored", class: "datagram on the wrong channel",
		file: "c/src/record.c", only: "baseline/c2b+go-go,baseline/b2c+c-c",
		edits: [][2]string{
			{"h.channel_id = pigeon_record_get_le64(plain + DG_HDR_CHANNEL_OFFSET);", "h.channel_id = 1; /* mutant */"},
		}},
	// A C receiver's shortfall is excused by its transport's count of the
	// datagrams its full queue dropped (🎯T99). This loss is in no count,
	// so a C receiver must still report it.
	{name: "dg-lost-uncounted", class: "datagram lost inside the SDK, uncounted",
		file: "c/src/session.c", only: "dg-dup-all/c2b+c-c,dg-dup-all/b2c+c-c,dg-inject/c2b+go-c",
		edits: [][2]string{
			{"dg_queue_put(s, hdr, chunk, chunk_len);\n            pthread_cond_broadcast(&s->dg_cv);", "(void)0; /* mutant: another channel's datagram is dropped, uncounted */\n            pthread_cond_broadcast(&s->dg_cv);"},
		}},
	{name: "stream-binding-dropped", class: "frame spliced from another stream",
		file: "c/src/record.c", only: "splice-copy/c2b+go-go,splice-copy/b2c+c-c,splice-streams/c2b+go-go",
		edits: [][2]string{
			{"pigeon_record_put_le64(info + RECORD_STREAM_LABEL_LEN + 1, number);", "pigeon_record_put_le64(info + RECORD_STREAM_LABEL_LEN + 1, 0); /* mutant: no stream number */"},
		}},
	{name: "nonce-fixed", class: "frame dropped, duplicated, reordered or replayed within a stream",
		file: "c/src/record.c", all: true, only: "dup-data/c2b+go-go,dup-data/b2c+c-c,reorder-data/c2b+go-go,drop-data/b2c+c-c,replay-in-stream/c2b+go-go",
		edits: [][2]string{
			{"record_nonce(nonce, c->counter);", "record_nonce(nonce, 0); /* mutant: no record counter */"},
		}},
	{name: "record-tag-skip", class: "frame forged or truncated",
		file: "c/src/record.c", only: "flip-data/c2b+go-go,flip-tag/b2c+c-c,truncate-data/c2b+go-go",
		edits: [][2]string{
			{"rec, PIGEON_RECORD_TYPE_LEN, nonce, c->key) != 0) {", "rec, PIGEON_RECORD_TYPE_LEN, nonce, c->key) != 0 && 0) {"},
		}},
	{name: "fin-as-clean-close", class: "stream cut short with a FIN",
		file: "c/src/session.c", only: "drop-close/c2b+go-go,drop-tail/b2c+c-c,fin-early/c2b+c-go",
		edits: [][2]string{
			{"rv = t == PIGEON_TRANSPORT_STREAM_END ? PIGEON_ERR_TRUNCATED : PIGEON_ERR_RESET;", "rv = t == PIGEON_TRANSPORT_STREAM_END ? PIGEON_ERR_EOF : PIGEON_ERR_RESET;"},
		}},
	{name: "reset-as-clean-close", class: "stream reset by the relay",
		file: "c/src/session.c", only: "reset-stream/b2c+go-go,reset-stream/b2c+c-c",
		edits: [][2]string{
			{"rv = t == PIGEON_TRANSPORT_STREAM_END ? PIGEON_ERR_TRUNCATED : PIGEON_ERR_RESET;", "rv = t == PIGEON_TRANSPORT_STREAM_END ? PIGEON_ERR_TRUNCATED : PIGEON_ERR_EOF;"},
		}},
	{name: "stale-stream-number", class: "stream opened twice (stale stream number)",
		file: "c/src/session.c", only: "clone-open/c2b+go-go,clone-open/c2b+c-c",
		edits: [][2]string{
			{"if (pigeon_record_window_check(&s->seen, number)) {", "if (1) { /* mutant: no seen-number check */"},
		}},
	{name: "data-after-close-ignored", class: "bytes after a close record",
		file: "c/src/session.c", only: "data-after-close/c2b+c-c,data-after-close/b2c+go-c",
		edits: [][2]string{
			{"} else if (st->recv_closed || got < PIGEON_RECORD_OVERHEAD) {", "} else if (st->recv_closed) {\n            rv = PIGEON_ERR_EOF; /* mutant */\n        } else if (got < PIGEON_RECORD_OVERHEAD) {"},
		}},
	{name: "confirm-unchecked", class: "confirm record replayed or forged (handshake, replayed session)",
		file: "c/src/session.c", only: "confirm-flip/c2b+go-go,replay-session/go-go,replay-session/c-c",
		edits: [][2]string{
			{"            rv = stream_failure_code(r);\n        } else if (type == want_type && p_len == 0) {", "            rv = want_type == PIGEON_RECORD_TYPE_DATA ? PIGEON_OK : stream_failure_code(r);\n        } else if (type == want_type && p_len == 0) {"},
		}},
	{name: "close-unchecked", class: "primary close record forged",
		file: "c/src/session.c", only: "close-flip/c2b+go-go,close-flip/c2b+c-c",
		edits: [][2]string{
			{"            rv = stream_failure_code(r);\n        } else if (type == want_type && p_len == 0) {", "            rv = want_type == PIGEON_RECORD_TYPE_CLOSE ? PIGEON_OK : stream_failure_code(r);\n        } else if (type == want_type && p_len == 0) {"},
		}},
	{name: "lost-as-clean-close", class: "session cut short (close record dropped)",
		file: "c/src/session.c", only: "close-drop/c2b+go-go,close-drop/c2b+c-c,close-drop/b2c+c-c",
		edits: [][2]string{
			{"rv = t == PIGEON_TRANSPORT_TIMEOUT ? PIGEON_ERR_TIMEOUT : PIGEON_ERR_SESSION_LOST;", "rv = t == PIGEON_TRANSPORT_TIMEOUT ? PIGEON_ERR_TIMEOUT : (want_type == PIGEON_RECORD_TYPE_CLOSE ? PIGEON_OK : PIGEON_ERR_SESSION_LOST);"},
		}},
	{name: "handshake-deadline-short", class: "late data (delay)",
		file: "c/include/pigeon/connect.h", only: "confirm-delay/c2b+go-go,confirm-delay/c2b+c-c",
		edits: [][2]string{
			{"#define PIGEON_SESSION_DEADLINE_MS 10000", "#define PIGEON_SESSION_DEADLINE_MS 300"},
		}},
	{name: "noise-tag-skip", class: "handshake message tampered",
		file: "c/src/noise.c", only: "m1-flip/c2b+go-go,m2-flip/b2c+c-c,m1-inject/c2b+go-go",
		edits: [][2]string{
			{"noise_nonnull(ad, ad_len), ad_len, nonce, cs->k) != 0) {", "noise_nonnull(ad, ad_len), ad_len, nonce, cs->k) != 0 && 0) {"},
		}},
	{name: "pairing-verdict-unchecked", class: "pairing verdict record forged",
		file: "c/src/pairing.c", only: "pair-responder-verdict-flip/go-go,pair-responder-verdict-flip/c-c",
		edits: [][2]string{
			{"if (orv == PIGEON_RECORD_ERR_AUTH) return pairing_abort(p, PIGEON_ERR_AUTH);", "if (orv == PIGEON_RECORD_ERR_AUTH) { /* mutant: a forged verdict is believed: accept */\n        orv = PIGEON_RECORD_OK; type = PIGEON_RECORD_TYPE_DATA; verdict = PAIR_VERDICT_ACCEPT; plain_len = PAIR_VERDICT_LEN;\n    }"},
		}},
}

func main() {
	list := flag.Bool("list", false, "list the mutants and exit")
	only := flag.String("only", "", "comma-separated mutant names to run")
	timeout := flag.Duration("timeout", 12*time.Minute, "go test timeout per run")
	parallel := flag.Int("parallel", 8, "go test -parallel")
	skipControl := flag.Bool("skip-control", false, "skip the control run (another run of the tool, on the same sources, already had one green)")
	flag.Parse()

	if *list {
		for _, m := range mutants {
			fmt.Printf("%-26s %-12s %s\n", m.name, filepath.Base(m.file), m.class)
		}
		return
	}
	top, err := output(".", "git", "rev-parse", "--show-toplevel")
	if err != nil {
		fatal("not in a git work tree: %v", err)
	}
	top = strings.TrimSpace(top)
	want := map[string]bool{}
	for _, n := range strings.Split(*only, ",") {
		if n != "" {
			want[n] = true
		}
	}
	var run []mutant
	for _, m := range mutants {
		if len(want) == 0 || want[m.name] {
			run = append(run, m)
		}
	}
	if len(run) == 0 {
		fatal("no mutant selected")
	}

	// The C sources must be committed: a mutant is undone with git checkout.
	touched := map[string]bool{"dist": true}
	for _, m := range run {
		touched[m.file] = true
	}
	for f := range touched {
		if out, _ := output(top, "git", "status", "--porcelain", "--", f); strings.TrimSpace(out) != "" {
			fatal("%s has uncommitted changes; commit them first (the mutation runner restores files with git checkout)", f)
		}
	}
	restore := func() {
		for f := range touched {
			_ = exec.Command("git", "-C", top, "checkout", "--", f).Run()
		}
		_ = exec.Command("make", "-C", top, "-s", "amalgamate").Run()
	}
	defer restore()
	sig := make(chan os.Signal, 1)
	signal.Notify(sig, os.Interrupt)
	go func() { <-sig; restore(); os.Exit(130) }()

	env := append(os.Environ(), "GOWORK=off")
	scratch, err := os.MkdirTemp("", "pigeon-mutate-*")
	if err != nil {
		fatal("%v", err)
	}
	defer os.RemoveAll(scratch)

	// The relay is built once, from the unmutated tree: it does not use the
	// record layer.
	relayBin := filepath.Join(scratch, "pigeon-tamper")
	fmt.Println("building the tamper relay ...")
	if out, err := exec.Command("go", "build", "-tags", "pigeon_tamper", "-o", relayBin, "./cmd/pigeon").CombinedOutput(); err != nil {
		fatal("relay build: %v\n%s", err, out)
	}
	env = append(env, "TAMPER_RELAY_BIN="+relayBin)

	// Go's build cache does not see a change to a C file that a package
	// includes from outside its directory (dist/pigeon.c under cwire): only
	// the cgo flags are in the cache key. Every run therefore carries a
	// define named for the content of the file it mutated, so no two
	// different mutants (or a mutant and the control, across any number of
	// runs of this tool) can share a cached build.
	goTest := func(key string, only string) (red bool, failing []string, out string, err error) {
		cmd := exec.Command("go", "test", "-tags", "csdke2e,pigeon_tamper", "-count=1", "-timeout", timeout.String(),
			"-parallel", fmt.Sprint(*parallel), "-run", "TestTamper", "./c/test/csdke2e/")
		cmd.Dir = top
		cmd.Env = append(append([]string{}, env...), "TAMPER_ONLY="+only, "CGO_CFLAGS=-DPIGEON_MUTANT_KEY="+key)
		var buf bytes.Buffer
		cmd.Stdout, cmd.Stderr = &buf, &buf
		runErr := cmd.Run()
		out = buf.String()
		failing = failRE.FindAllString(out, -1)
		for i := range failing {
			failing[i] = strings.TrimPrefix(strings.TrimSpace(failing[i]), "--- FAIL: ")
		}
		if strings.Contains(out, "[build failed]") || strings.Contains(out, "[setup failed]") {
			return false, nil, out, fmt.Errorf("the test build failed")
		}
		return runErr != nil && len(failing) > 0, failing, out, nil
	}

	// The control: the union of the selections, unmutated, must be green.
	var onlys []string
	for _, m := range run {
		onlys = append(onlys, m.only)
	}
	if err := exec.Command("make", "-C", top, "-s", "amalgamate").Run(); err != nil {
		fatal("make amalgamate: %v", err)
	}
	if *skipControl {
		fmt.Println("control run skipped (-skip-control)")
	} else {
		fmt.Println("control run (unmutated core) ...")
		red, failing, out, err := goTest("control_"+treeKey(top), strings.Join(onlys, ","))
		if err != nil || red {
			fatal("the control run is not green (%v): a mutant's red would prove nothing\n%v\n%s", err, failing, tailLines(out, 40))
		}
		fmt.Println("control: green")
	}

	type result struct {
		m       mutant
		caught  bool
		failing []string
		note    string
		took    time.Duration
		// evidence is the first violations the harness printed: what it
		// saw, so a red can be told from a timeout.
		evidence []string
	}
	var results []result
	for _, m := range run {
		start := time.Now()
		fmt.Printf("\nmutant %s (%s) ...\n", m.name, m.class)
		path := filepath.Join(top, m.file)
		src, err := os.ReadFile(path)
		if err != nil {
			fatal("%v", err)
		}
		mutated := string(src)
		for _, e := range m.edits {
			n := strings.Count(mutated, e[0])
			if n == 0 || (n > 1 && !m.all) {
				fatal("mutant %s: %q occurs %d times in %s", m.name, firstLine(e[0]), n, m.file)
			}
			mutated = strings.ReplaceAll(mutated, e[0], e[1])
		}
		if err := os.WriteFile(path, []byte(mutated), 0o644); err != nil {
			fatal("%v", err)
		}
		if out, err := exec.Command("make", "-C", top, "-s", "amalgamate").CombinedOutput(); err != nil {
			restore()
			fatal("make amalgamate on mutant %s: %v\n%s", m.name, err, out)
		}
		sum := sha256.Sum256([]byte(mutated))
		red, failing, out, terr := goTest(m.name+"_"+hex.EncodeToString(sum[:8]), m.only)
		restore()
		r := result{m: m, caught: red, failing: failing, took: time.Since(start), evidence: violationLines(out, 2)}
		if terr != nil {
			r.note = terr.Error() + "\n" + tailLines(out, 20)
		}
		results = append(results, r)
		fmt.Printf("  %s in %v: %d scenario run(s) red\n", map[bool]string{true: "CAUGHT", false: "NOT CAUGHT"}[red], r.took.Round(time.Second), len(failing))
	}

	fmt.Println("\nMutation table (each defect planted alone in the C core; the control run of the same scenarios was green):")
	uncaught := 0
	for _, r := range results {
		status := "red"
		if !r.caught {
			status = "NOT CAUGHT"
			uncaught++
		}
		first := ""
		if len(r.failing) > 0 {
			first = " e.g. " + strings.Join(r.failing[:min(2, len(r.failing))], ", ")
		}
		fmt.Printf("| %-26s | %-58s | %-10s |%s\n", r.m.name, r.m.class, status, first)
		for _, e := range r.evidence {
			fmt.Printf("|   saw: %s\n", e)
		}
		if r.note != "" {
			fmt.Println(r.note)
		}
	}
	if uncaught > 0 {
		fmt.Printf("\n%d mutant(s) NOT CAUGHT\n", uncaught)
		restore()
		os.Exit(1)
	}
	fmt.Println("\nevery mutant caught")
}

var failRE = regexp.MustCompile(`(?m)^\s+--- FAIL: TestTamper\S+`)

// violationLines returns the first n violation lines of the harness's
// failure reports in out.
func violationLines(out string, n int) []string {
	var lines []string
	in := false
	for _, l := range strings.Split(out, "\n") {
		t := strings.TrimSpace(l)
		switch {
		case t == "violations:":
			in = true
		case in && strings.HasPrefix(t, "- "):
			lines = append(lines, strings.TrimSpace(strings.TrimPrefix(t, "- ")))
			if len(lines) == n {
				return lines
			}
		case in:
			in = false
		}
	}
	return lines
}

func output(dir string, name string, args ...string) (string, error) {
	cmd := exec.Command(name, args...)
	cmd.Dir = dir
	b, err := cmd.Output()
	return string(b), err
}

// treeKey names the committed C sources, so the control run's cached build
// is the one for these sources.
func treeKey(top string) string {
	out, _ := output(top, "git", "rev-parse", "HEAD:c/src", "HEAD:c/include", "HEAD:dist")
	sum := sha256.Sum256([]byte(out))
	return hex.EncodeToString(sum[:8])
}

func firstLine(s string) string {
	if i := strings.IndexByte(s, '\n'); i >= 0 {
		return s[:i]
	}
	return s
}

func tailLines(s string, n int) string {
	lines := strings.Split(strings.TrimRight(s, "\n"), "\n")
	if len(lines) > n {
		lines = lines[len(lines)-n:]
	}
	return strings.Join(lines, "\n")
}

func fatal(format string, args ...any) {
	fmt.Fprintf(os.Stderr, "mutate: "+format+"\n", args...)
	os.Exit(1)
}
