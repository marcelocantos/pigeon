// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package cwire_test

import (
	"bytes"
	"crypto/ecdh"
	"crypto/rand"
	"errors"
	"io"
	"path/filepath"
	"sync"
	"testing"
	"time"

	"github.com/marcelocantos/pigeon/crypto"
	"github.com/marcelocantos/pigeon/cwire"
	"github.com/marcelocantos/pigeon/pairing"
)

// step pairs a C-driver step with the Go reference machine's step.
type step struct {
	name string
	c    func() error
	gofn func() error
}

func goStep(ok bool, err error) error {
	if err != nil {
		return err
	}
	if !ok {
		return errors.New("Go machine rejected the step")
	}
	return nil
}

// TestResponderFSMMatchesGo drives the Go reference FSM and the C-side
// production driver steps (pairing_driver_fsm.c) in lockstep (🎯T60.4).
func TestResponderFSMMatchesGo(t *testing.T) {
	cm := cwire.NewResponderMachine()
	defer cm.Free()
	gm := pairing.NewPairingCeremonyProtocolResponderMachine()
	steps := []step{
		{"setup", cm.DriverSetup, func() error {
			if err := goStep(gm.Step(pairing.PairingCeremonyProtocolEventPairBegin)); err != nil {
				return err
			}
			return goStep(gm.Step(pairing.PairingCeremonyProtocolEventRelayRegistered))
		}},
		{"message1", cm.DriverOnMessage1, func() error {
			return goStep(gm.HandleMessage(pairing.PairingCeremonyProtocolMsgMessage1))
		}},
		{"confirm", cm.DriverOnConfirm, func() error {
			return goStep(gm.HandleMessage(pairing.PairingCeremonyProtocolMsgConfirm))
		}},
		{"user accept", func() error { return cm.DriverUserVerdict(true) }, func() error {
			return goStep(gm.Step(pairing.PairingCeremonyProtocolEventUserAccept))
		}},
		{"peer accept", func() error { return cm.DriverPeerVerdict(true) }, func() error {
			return goStep(gm.HandleMessage(pairing.PairingCeremonyProtocolMsgAcceptToResponder))
		}},
	}
	for _, s := range steps {
		if err := s.c(); err != nil {
			t.Fatalf("%s: C: %v", s.name, err)
		}
		if err := s.gofn(); err != nil {
			t.Fatalf("%s: Go: %v", s.name, err)
		}
		if cm.State().String() != string(gm.State) {
			t.Fatalf("%s: C state %q != Go state %q", s.name, cm.State(), gm.State)
		}
	}
	if cm.State() != cwire.ResponderPaired {
		t.Fatalf("expected ResponderPaired, got %v", cm.State())
	}
}

// TestInitiatorFSMMatchesGo is the symmetric drive for the initiator FSM.
func TestInitiatorFSMMatchesGo(t *testing.T) {
	cm := cwire.NewInitiatorMachine()
	defer cm.Free()
	gm := pairing.NewPairingCeremonyProtocolInitiatorMachine()
	steps := []step{
		{"setup", cm.DriverSetup, func() error {
			return goStep(gm.Step(pairing.PairingCeremonyProtocolEventTokenAccepted))
		}},
		{"message1", cm.DriverBeforeMessage1, func() error {
			return goStep(gm.Step(pairing.PairingCeremonyProtocolEventRelayConnected))
		}},
		{"message2", cm.DriverOnMessage2, func() error {
			return goStep(gm.HandleMessage(pairing.PairingCeremonyProtocolMsgMessage2))
		}},
		{"user reject", func() error { return cm.DriverUserVerdict(false) }, func() error {
			return goStep(gm.Step(pairing.PairingCeremonyProtocolEventUserReject))
		}},
	}
	for _, s := range steps {
		if err := s.c(); err != nil {
			t.Fatalf("%s: C: %v", s.name, err)
		}
		if err := s.gofn(); err != nil {
			t.Fatalf("%s: Go: %v", s.name, err)
		}
		if cm.State().String() != string(gm.State) {
			t.Fatalf("%s: C state %q != Go state %q", s.name, cm.State(), gm.State)
		}
	}
	if cm.State() != cwire.InitiatorRejected {
		t.Fatalf("expected InitiatorRejected, got %v", cm.State())
	}
	if err := cm.DriverAbort(); err == nil {
		t.Fatal("Rejected must be terminal")
	}
}

func TestPairingDriverReplayHappyPath(t *testing.T) {
	if err := cwire.PairingDriverReplayHappyPath(); err != nil {
		t.Fatal(err)
	}
}

// TestConfirmationCodeMatchesGo proves the PROTOCOL v1 code still shared
// by the Kotlin SDK and the cross-language fixtures (removed by 🎯T73.8)
// matches between C and Go and is order-independent.
func TestConfirmationCodeMatchesGo(t *testing.T) {
	a, _ := ecdh.X25519().GenerateKey(rand.Reader)
	b, _ := ecdh.X25519().GenerateKey(rand.Reader)
	want, err := crypto.DeriveConfirmationCode(a.PublicKey(), b.PublicKey())
	if err != nil {
		t.Fatal(err)
	}
	for _, pair := range [][2][]byte{
		{a.PublicKey().Bytes(), b.PublicKey().Bytes()},
		{b.PublicKey().Bytes(), a.PublicKey().Bytes()},
	} {
		got, err := cwire.DeriveConfirmationCode(pair[0], pair[1])
		if err != nil {
			t.Fatal(err)
		}
		if got != want {
			t.Fatalf("C code %q != Go code %q", got, want)
		}
	}
}

// --- In-memory frame pipes ---

// memPipe is one end of an in-memory framed pipe. A non-nil tamper
// function rewrites the frames this end sends, as a hostile relay could.
type memPipe struct {
	in     <-chan []byte
	out    chan<- []byte
	closed chan struct{} // closed by Close: unblocks reads and writes
	once   sync.Once
	wonce  sync.Once
	sent   int
	tamper func(index int, frame []byte) []byte
}

func newMemPipePair() (*memPipe, *memPipe) {
	ab := make(chan []byte, 16)
	ba := make(chan []byte, 16)
	closed := make(chan struct{})
	a := &memPipe{in: ba, out: ab, closed: closed}
	b := &memPipe{in: ab, out: ba, closed: closed}
	return a, b
}

func (p *memPipe) ReadFrame() ([]byte, error) {
	select {
	case f, ok := <-p.in:
		if !ok {
			return nil, io.EOF
		}
		return f, nil
	case <-p.closed:
		return nil, io.ErrClosedPipe
	}
}

func (p *memPipe) WriteFrame(f []byte) error {
	c := append([]byte(nil), f...)
	if p.tamper != nil {
		c = p.tamper(p.sent, c)
	}
	p.sent++
	select {
	case p.out <- c:
		return nil
	case <-p.closed:
		return io.ErrClosedPipe
	}
}

func (p *memPipe) CloseWrite() error {
	p.wonce.Do(func() { close(p.out) })
	return nil
}

func (p *memPipe) Close() { p.once.Do(func() { close(p.closed) }) }

func newIdentity(t *testing.T, name string) crypto.Identity {
	t.Helper()
	id, err := crypto.NewFileIdentity(filepath.Join(t.TempDir(), name+".json"))
	if err != nil {
		t.Fatal(err)
	}
	return id
}

const testRelayID = "0123456789abcdef0123456789abcdef"

func newToken(t *testing.T, responder crypto.Identity, ttl time.Duration) *cwire.PairingToken {
	t.Helper()
	tok, err := cwire.NewPairingToken(&cwire.NewPairingTokenArgs{
		ResponderStaticPublic: responder.PublicKey(),
		RelayInstanceID:       testRelayID,
		RelayURL:              "https://relay.example.com",
		Expiry:                time.Now().Add(ttl),
	})
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(tok.Free)
	return tok
}

func decodeToken(t *testing.T, tok *cwire.PairingToken) *cwire.PairingToken {
	t.Helper()
	text, err := tok.Text()
	if err != nil {
		t.Fatal(err)
	}
	out, err := cwire.DecodePairingToken(text)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(out.Free)
	return out
}

type side struct {
	code string
	rec  *crypto.PairingRecord
	err  error
}

// runSide runs one side's handshake and finish with the given verdict.
func runSide(p *cwire.Pairing, accept bool, local []byte) side {
	if err := p.Handshake(); err != nil {
		return side{err: err}
	}
	code, err := p.Code()
	if err != nil {
		return side{err: err}
	}
	rec, err := p.Finish(accept, local)
	return side{code: code, rec: rec, err: err}
}

func TestPairingOverGoIdentities(t *testing.T) {
	resID := newIdentity(t, "responder")
	iniID := newIdentity(t, "initiator")
	resTok := newToken(t, resID, time.Minute)
	iniTok := decodeToken(t, resTok)
	ip, rp := newMemPipePair()
	defer ip.Close()

	ini, err := cwire.NewPairingInitiator(&cwire.PairingArgs{Pipe: ip, Token: iniTok, Identity: iniID})
	if err != nil {
		t.Fatal(err)
	}
	defer ini.Free()
	res, err := cwire.NewPairingResponder(&cwire.PairingArgs{Pipe: rp, Token: resTok, Identity: resID})
	if err != nil {
		t.Fatal(err)
	}
	defer res.Free()
	if _, err := ini.Code(); !errors.Is(err, cwire.ErrPairingState) {
		t.Fatalf("Code before the handshake: got %v, want ErrPairingState", err)
	}

	resCh := make(chan side, 1)
	go func() { resCh <- runSide(res, true, resID.PublicKey()) }()
	is := runSide(ini, true, iniID.PublicKey())
	rs := <-resCh
	if is.err != nil || rs.err != nil {
		t.Fatalf("initiator %v, responder %v", is.err, rs.err)
	}
	if is.code != rs.code || len(is.code) != 6 {
		t.Fatalf("codes %q / %q", is.code, rs.code)
	}
	if is.rec.PeerInstanceID != resID.InstanceID() || rs.rec.PeerInstanceID != iniID.InstanceID() {
		t.Fatalf("peer instance IDs %q / %q", is.rec.PeerInstanceID, rs.rec.PeerInstanceID)
	}
	if is.rec.Role != crypto.RoleInitiator || rs.rec.Role != crypto.RoleResponder {
		t.Fatalf("roles %d / %d", is.rec.Role, rs.rec.Role)
	}
	if !bytes.Equal(is.rec.PairingSecret, rs.rec.PairingSecret) {
		t.Fatal("pairing secrets differ")
	}
	if !resTok.Used() {
		t.Fatal("responder token not consumed")
	}
}

func TestPairingTamperedMessagesFailBothSides(t *testing.T) {
	for _, tc := range []struct {
		name      string
		initiator bool // tamper what the initiator sends (message 1)
		offset    int
	}{
		{"message 1 ephemeral", true, 0},
		{"message 1 static", true, 40},
		{"message 1 tag", true, 95},
		{"message 2 ephemeral", false, 0},
		{"message 2 secret", false, 40},
		{"message 2 tag", false, 79},
	} {
		t.Run(tc.name, func(t *testing.T) {
			resID := newIdentity(t, "responder")
			iniID := newIdentity(t, "initiator")
			resTok := newToken(t, resID, time.Minute)
			iniTok := decodeToken(t, resTok)
			ip, rp := newMemPipePair()
			flip := func(index int, f []byte) []byte {
				if index == 0 {
					f[tc.offset] ^= 1
				}
				return f
			}
			if tc.initiator {
				ip.tamper = flip
			} else {
				rp.tamper = flip
			}
			ini, err := cwire.NewPairingInitiator(&cwire.PairingArgs{Pipe: ip, Token: iniTok, Identity: iniID})
			if err != nil {
				t.Fatal(err)
			}
			defer ini.Free()
			res, err := cwire.NewPairingResponder(&cwire.PairingArgs{Pipe: rp, Token: resTok, Identity: resID})
			if err != nil {
				t.Fatal(err)
			}
			defer res.Free()
			resErr := make(chan error, 1)
			go func() {
				err := res.Handshake()
				ip.Close() // a failed side aborts the connection
				resErr <- err
			}()
			iErr := ini.Handshake()
			ip.Close()
			rErr := <-resErr
			if iErr == nil || rErr == nil {
				t.Fatalf("initiator %v, responder %v: both must fail", iErr, rErr)
			}
			if resTok.Used() {
				t.Fatal("a failed handshake consumed the psk")
			}
		})
	}
}

func TestPairingRejectStoresNothing(t *testing.T) {
	for _, rejecter := range []string{"initiator", "responder"} {
		t.Run(rejecter, func(t *testing.T) {
			resID := newIdentity(t, "responder")
			iniID := newIdentity(t, "initiator")
			resTok := newToken(t, resID, time.Minute)
			iniTok := decodeToken(t, resTok)
			ip, rp := newMemPipePair()
			defer ip.Close()
			ini, err := cwire.NewPairingInitiator(&cwire.PairingArgs{Pipe: ip, Token: iniTok, Identity: iniID})
			if err != nil {
				t.Fatal(err)
			}
			defer ini.Free()
			res, err := cwire.NewPairingResponder(&cwire.PairingArgs{Pipe: rp, Token: resTok, Identity: resID})
			if err != nil {
				t.Fatal(err)
			}
			defer res.Free()
			resCh := make(chan side, 1)
			go func() { resCh <- runSide(res, rejecter != "responder", resID.PublicKey()) }()
			is := runSide(ini, rejecter != "initiator", iniID.PublicKey())
			rs := <-resCh
			for name, s := range map[string]side{"initiator": is, "responder": rs} {
				if !errors.Is(s.err, cwire.ErrPairingRejected) || s.rec != nil {
					t.Errorf("%s: got record %v, err %v; want no record and ErrPairingRejected", name, s.rec, s.err)
				}
			}
		})
	}
}

func TestPairingTokenBinaryRoundTrip(t *testing.T) {
	resID := newIdentity(t, "responder")
	tok := newToken(t, resID, time.Minute)
	bin, err := tok.Binary()
	if err != nil {
		t.Fatal(err)
	}
	back, err := cwire.DecodePairingTokenBinary(bin)
	if err != nil {
		t.Fatal(err)
	}
	defer back.Free()
	if back.RelayInstanceID() != testRelayID || !bytes.Equal(back.ResponderStatic(), resID.PublicKey()) ||
		back.Expiry().Unix() != tok.Expiry().Unix() {
		t.Fatalf("decoded token fields differ: %q", back.RelayInstanceID())
	}
	if _, err := cwire.DecodePairingToken("not+base64url"); !errors.Is(err, cwire.ErrTokenMalformed) {
		t.Fatalf("bad text: got %v", err)
	}
}

// TestPairingAttackerWithTokenCannotImpersonateResponder: an attacker
// holding the token (so the psk) but not the responder's private key
// sits where the responder should be. It cannot decrypt message 1, and
// its best forgery of message 2 does not make the initiator complete.
func TestPairingAttackerWithTokenCannotImpersonateResponder(t *testing.T) {
	resID := newIdentity(t, "responder")
	iniID := newIdentity(t, "initiator")
	resTok := newToken(t, resID, time.Minute)
	iniTok := decodeToken(t, resTok)
	ip, attacker := newMemPipePair()
	defer ip.Close()

	ini, err := cwire.NewPairingInitiator(&cwire.PairingArgs{Pipe: ip, Token: iniTok, Identity: iniID})
	if err != nil {
		t.Fatal(err)
	}
	defer ini.Free()
	go func() {
		if m1, err := attacker.ReadFrame(); err != nil || len(m1) != 96 {
			return
		}
		forged := make([]byte, 80)
		_, _ = rand.Read(forged)
		_ = attacker.WriteFrame(forged)
	}()
	if err := ini.Handshake(); !errors.Is(err, cwire.ErrPairingHandshake) {
		t.Fatalf("initiator against a forged message 2: got %v, want ErrPairingHandshake", err)
	}
	if _, err := ini.Code(); err == nil {
		t.Fatal("initiator has a code after a forged message 2")
	}
}

// TestPairingAttackerWithoutTokenCannotCompleteResponder: an attacker
// that knows the responder's static key and P (both public) but not the
// psk gets message 2 but cannot read it, so it cannot send a valid
// confirm record; the responder never completes and its psk survives
// for the genuine initiator.
func TestPairingAttackerWithoutTokenCannotCompleteResponder(t *testing.T) {
	resID := newIdentity(t, "responder")
	resTok := newToken(t, resID, time.Minute)
	forged := newToken(t, resID, time.Minute) // same key and P, a psk of its own
	evilID := newIdentity(t, "attacker")

	ap, rp := newMemPipePair()
	res, err := cwire.NewPairingResponder(&cwire.PairingArgs{Pipe: rp, Token: resTok, Identity: resID})
	if err != nil {
		t.Fatal(err)
	}
	defer res.Free()
	evil, err := cwire.NewPairingInitiator(&cwire.PairingArgs{Pipe: ap, Token: decodeToken(t, forged), Identity: evilID})
	if err != nil {
		t.Fatal(err)
	}
	defer evil.Free()
	resErr := make(chan error, 1)
	go func() { resErr <- res.Handshake() }()
	if err := evil.Handshake(); !errors.Is(err, cwire.ErrPairingHandshake) {
		t.Fatalf("attacker initiator: got %v, want ErrPairingHandshake", err)
	}
	// Its best effort: a forged confirm record.
	confirm := make([]byte, 17)
	_, _ = rand.Read(confirm)
	confirm[0] = 0x01
	_ = ap.WriteFrame(confirm)
	if err := <-resErr; !errors.Is(err, cwire.ErrPairingHandshake) {
		t.Fatalf("responder against a forged confirm: got %v, want ErrPairingHandshake", err)
	}
	ap.Close()
	if resTok.Used() {
		t.Fatal("a failed attempt consumed the psk")
	}

	// The genuine initiator still pairs with the same token.
	iniID := newIdentity(t, "initiator")
	ip, rp2 := newMemPipePair()
	defer ip.Close()
	ini, err := cwire.NewPairingInitiator(&cwire.PairingArgs{Pipe: ip, Token: decodeToken(t, resTok), Identity: iniID})
	if err != nil {
		t.Fatal(err)
	}
	defer ini.Free()
	res2, err := cwire.NewPairingResponder(&cwire.PairingArgs{Pipe: rp2, Token: resTok, Identity: resID})
	if err != nil {
		t.Fatal(err)
	}
	defer res2.Free()
	resCh := make(chan side, 1)
	go func() { resCh <- runSide(res2, true, resID.PublicKey()) }()
	is := runSide(ini, true, iniID.PublicKey())
	if rs := <-resCh; is.err != nil || rs.err != nil {
		t.Fatalf("genuine pairing after the attack: initiator %v, responder %v", is.err, rs.err)
	}
}
