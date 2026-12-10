// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Command vendorosv checks every vendored C source pinned in
// c/vendor/pins.txt against the OSV vulnerability database by its exact
// upstream commit, and exits non-zero if any advisory names that commit
// or if OSV cannot be asked.
//
//	go run ./scripts/vendorosv [-pins c/vendor/pins.txt]
//
// OSV matches a commit against advisories whose affected ranges are
// recorded as git commit ranges for the upstream repository (OpenSSL,
// libsodium and ngtcp2 advisories are). osv-scanner's own submodule
// discovery is not used: run over this tree it silently missed ngtcp2.
package main

import (
	"bufio"
	"bytes"
	"encoding/json"
	"flag"
	"fmt"
	"io"
	"net/http"
	"os"
	"regexp"
	"strings"
	"time"
)

const (
	osvQueryURL = "https://api.osv.dev/v1/query"
	// maxOSVResponse bounds one page of OSV's answer.
	maxOSVResponse = 16 << 20
)

// A pin is one row of pins.txt.
type pin struct {
	name, path, version, commit, url string
}

var commitRE = regexp.MustCompile(`^[0-9a-f]{40}$`)

type osvQuery struct {
	Commit    string `json:"commit"`
	PageToken string `json:"page_token,omitempty"`
}

type osvVuln struct {
	ID      string `json:"id"`
	Summary string `json:"summary"`
}

type osvResponse struct {
	Vulns         []osvVuln `json:"vulns"`
	NextPageToken string    `json:"next_page_token"`
}

func main() {
	pinsPath := flag.String("pins", "c/vendor/pins.txt", "pin table to check")
	flag.Parse()

	pins, err := readPins(*pinsPath)
	if err != nil {
		fmt.Fprintln(os.Stderr, "vendorosv:", err)
		os.Exit(2)
	}
	client := &http.Client{Timeout: 30 * time.Second}
	found := 0
	for _, p := range pins {
		vulns, err := queryCommit(client, p.commit)
		if err != nil {
			fmt.Fprintf(os.Stderr, "vendorosv: %s %s: %v\n", p.name, p.commit, err)
			os.Exit(2)
		}
		if len(vulns) == 0 {
			fmt.Printf("ok    %-10s %-16s %s\n", p.name, p.version, p.commit)
			continue
		}
		found += len(vulns)
		fmt.Printf("VULN  %-10s %-16s %s: %d advisories\n", p.name, p.version, p.commit, len(vulns))
		for _, v := range vulns {
			fmt.Printf("        %s %s\n", v.ID, v.Summary)
		}
	}
	if found > 0 {
		fmt.Fprintf(os.Stderr, "vendorosv: %d advisories against pinned vendored sources\n", found)
		os.Exit(1)
	}
}

func readPins(path string) ([]pin, error) {
	f, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	var pins []pin
	sc := bufio.NewScanner(f)
	for line := 1; sc.Scan(); line++ {
		text := strings.TrimSpace(sc.Text())
		if text == "" || strings.HasPrefix(text, "#") {
			continue
		}
		fields := strings.Fields(text)
		if len(fields) != 5 {
			return nil, fmt.Errorf("%s:%d: want 5 fields (name path version commit url), got %d", path, line, len(fields))
		}
		p := pin{name: fields[0], path: fields[1], version: fields[2], commit: fields[3], url: fields[4]}
		if !commitRE.MatchString(p.commit) {
			return nil, fmt.Errorf("%s:%d: %s: not a full commit hash: %q", path, line, p.name, p.commit)
		}
		pins = append(pins, p)
	}
	if err := sc.Err(); err != nil {
		return nil, err
	}
	if len(pins) == 0 {
		return nil, fmt.Errorf("%s: no pins", path)
	}
	return pins, nil
}

// queryCommit returns every advisory OSV records against commit,
// following pagination.
func queryCommit(client *http.Client, commit string) ([]osvVuln, error) {
	var all []osvVuln
	q := osvQuery{Commit: commit}
	for {
		body, err := json.Marshal(q)
		if err != nil {
			return nil, err
		}
		resp, err := client.Post(osvQueryURL, "application/json", bytes.NewReader(body))
		if err != nil {
			return nil, err
		}
		data, err := io.ReadAll(io.LimitReader(resp.Body, maxOSVResponse))
		resp.Body.Close()
		if err != nil {
			return nil, err
		}
		if resp.StatusCode != http.StatusOK {
			return nil, fmt.Errorf("OSV answered %s: %s", resp.Status, bytes.TrimSpace(data))
		}
		var r osvResponse
		if err := json.Unmarshal(data, &r); err != nil {
			return nil, fmt.Errorf("decode OSV response: %w", err)
		}
		all = append(all, r.Vulns...)
		if r.NextPageToken == "" {
			return all, nil
		}
		q.PageToken = r.NextPageToken
	}
}
