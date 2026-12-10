// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

// Connect admission (🎯T97.7, docs/protocol-v2.md section 5.5).
//
// The relay matches a connect to one of a backend's parked listens only
// after the backend has vouched for the connect's handshake message 1:
//
//	client  -> relay:   connect:<id>
//	relay   -> client:  R                        32 fresh random bytes
//	client  -> relay:   message 1                its payload starts with R
//	relay   -> backend: LE64(seq) || R || message 1   on the register control stream
//	backend -> relay:   LE64(seq) || verdict      0x01 accept, 0x00 reject
//
// The backend's check is stateless: message 1 decrypts under its static
// key, the payload starts with R, and the initiator's static key has a
// responder-role pairing record (session) or the ceremony is open
// (pairing). Only on accept does the relay match a parked listen,
// deliver message 1 as that listen's first frame and bridge. A reject,
// a timeout or a malformed verdict refuses the connect exactly as a
// failed admission does, and no listen is consumed. The relay holds no
// secret and learns nothing it did not already know: message 1 is
// opaque to it.

import (
	"context"
	"crypto/rand"
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"log/slog"
	"sync"
	"time"

	"github.com/marcelocantos/pigeon/cwire"
)

const (
	// admitChallengeLen is the size of the relay's challenge R.
	admitChallengeLen = cwire.AdmitChallengeLen
	// admitSeqLen is the size of an admit request's sequence number.
	admitSeqLen = 8
	// admitVerdictLen is the size of a verdict frame: seq || verdict.
	admitVerdictLen = admitSeqLen + 1

	admitAccept byte = 0x01
	admitReject byte = 0x00

	// pairMessage1Len is a pairing message 1: 96 + R (section 6.7).
	pairMessage1Len = 96 + admitChallengeLen
	// sessionMessage1Min and sessionMessage1Max bound a session message
	// 1: 96 + R + RL + a route of 0..128 bytes.
	sessionMessage1Min = 96 + admitChallengeLen + 1
	sessionMessage1Max = sessionMessage1Min + MaxRouteLen

	// maxAdmitMessage1 caps the frame the relay reads after its
	// challenge, before it checks the exact length.
	maxAdmitMessage1 = 512
)

// errConnectRefused is the one refusal a connect gets for a failed
// admission: a silent client, a message 1 of the wrong length, a reject,
// no verdict in time, or a malformed one. It says nothing about which.
var errConnectRefused = errors.New("connect refused")

// admitter is an instance's side of admission: the admit requests
// waiting for the backend's verdict, and the queue that writes them to
// the control stream.
type admitter struct {
	mu      sync.Mutex
	seq     uint64
	pending map[uint64]chan byte
	// out queues admit requests for the control writer. A full queue
	// refuses the connect, so a backend that stops reading its control
	// stream never blocks a connect handler.
	out chan []byte
}

// message1LenValid reports whether n is the exact message 1 length for
// inst's purpose: relay-assigned (pairing) instances take only pairing
// message 1, key-derived (session) instances only session message 1.
func message1LenValid(inst *instance, n int) bool {
	if inst.listenCapability != nil {
		return n == pairMessage1Len
	}
	return n >= sessionMessage1Min && n <= sessionMessage1Max
}

// serveAdmission runs for a registered instance's lifetime: it writes
// queued admit requests to the backend's control stream and delivers
// the backend's verdicts to the connects waiting for them. It returns
// when the control connection ends.
func (h *hub) serveAdmission(inst *instance) {
	go func() {
		for {
			select {
			case frame := <-inst.admit.out:
				if err := inst.control.WriteMessage(frame); err != nil {
					slog.Info("admission: control write failed", "instance", inst.id, "err", err)
					_ = inst.control.Close()
					return
				}
			case <-inst.ctx.Done():
				return
			}
		}
	}()
	for {
		msg, err := inst.control.ReadMessage()
		if err != nil {
			if !errors.Is(err, io.EOF) {
				slog.Debug("admission: control read ended", "instance", inst.id, "err", err)
			}
			return
		}
		// A verdict is exactly seq || byte. Anything else, and any
		// sequence number nobody waits for, is ignored: the connect it
		// might belong to is refused when its AdmitTimeout passes.
		if len(msg) != admitVerdictLen {
			continue
		}
		seq := binary.LittleEndian.Uint64(msg[:admitSeqLen])
		inst.admit.mu.Lock()
		ch := inst.admit.pending[seq]
		delete(inst.admit.pending, seq)
		inst.admit.mu.Unlock()
		if ch != nil {
			ch <- msg[admitSeqLen]
		}
	}
}

// requestAdmit asks inst's backend whether to admit message1, sent under
// challenge. It returns nil only on the backend's accept. The wait holds
// a slot in the hub's and the instance's admit ceilings (the waiter
// limits, counted separately) and lasts at most AdmitTimeout.
func (h *hub) requestAdmit(ctx context.Context, inst *instance, challenge, message1 []byte) error {
	lim := h.lim()
	if !h.admitting.take(lim.MaxWaiters) {
		return fmt.Errorf("admit: %w (relay ceiling)", errRelayBusy)
	}
	defer h.admitting.release()
	if !inst.admitting.take(lim.MaxWaitersPerInstance) {
		return fmt.Errorf("admit: %w (instance ceiling)", errRelayBusy)
	}
	defer inst.admitting.release()

	verdict := make(chan byte, 1)
	inst.admit.mu.Lock()
	seq := inst.admit.seq
	inst.admit.seq++
	inst.admit.pending[seq] = verdict
	inst.admit.mu.Unlock()
	defer func() {
		inst.admit.mu.Lock()
		delete(inst.admit.pending, seq)
		inst.admit.mu.Unlock()
	}()

	frame := make([]byte, 0, admitSeqLen+len(challenge)+len(message1))
	frame = binary.LittleEndian.AppendUint64(frame, seq)
	frame = append(frame, challenge...)
	frame = append(frame, message1...)
	select {
	case inst.admit.out <- frame:
	default:
		return fmt.Errorf("admit: %w (control queue full)", errRelayBusy)
	}

	timer := time.NewTimer(lim.AdmitTimeout)
	defer timer.Stop()
	select {
	case v := <-verdict:
		if v != admitAccept {
			return errConnectRefused
		}
		return nil
	case <-timer.C:
		return fmt.Errorf("admit: no verdict within %v: %w", lim.AdmitTimeout, errConnectRefused)
	case <-inst.ctx.Done():
		return errors.New("instance unregistered")
	case <-ctx.Done():
		return ctx.Err()
	}
}

// admitPeer is a connect's relay session before it is bridged: the
// relay reads message 1 from it with a size cap and a deadline.
type admitPeer interface {
	relaySession
	readFirstMessage(max int, within time.Duration) ([]byte, error)
}

// admitConnect runs a connect's admission on sess (section 5.5): it
// sends a fresh challenge, reads message 1 within FirstMessageTimeout
// (at most maxAdmitMessage1 bytes, and exactly a message 1 length for
// inst's purpose), and asks the backend. It returns message 1, to be
// the matched listen's first frame, or an error, on which the caller
// refuses the connect. No listen is touched. Until message 1 has
// arrived the connect holds a handshaking slot.
func (h *hub) admitConnect(ctx context.Context, inst *instance, sess admitPeer) ([]byte, error) {
	lim := h.lim()
	if !h.handshaking.take(lim.MaxHandshaking) {
		return nil, fmt.Errorf("admit: %w (handshaking ceiling)", errRelayBusy)
	}
	challenge := make([]byte, admitChallengeLen)
	if _, err := rand.Read(challenge); err != nil {
		h.handshaking.release()
		return nil, fmt.Errorf("admit: challenge: %w", err)
	}
	var message1 []byte
	err := sess.WriteMessage(challenge)
	if err == nil {
		message1, err = sess.readFirstMessage(maxAdmitMessage1, lim.FirstMessageTimeout)
	}
	h.handshaking.release()
	if err != nil {
		return nil, fmt.Errorf("admit: message 1: %w", err)
	}
	if !message1LenValid(inst, len(message1)) {
		return nil, fmt.Errorf("admit: message 1 is %d bytes: %w", len(message1), errConnectRefused)
	}
	if err := h.requestAdmit(ctx, inst, challenge, message1); err != nil {
		return nil, err
	}
	return message1, nil
}

// prefixedSession is an admitted client: its first ReadMessage returns
// message 1, which the relay has already read, so the bridge delivers
// it to the matched listen as the first frame, through the same pump
// (and test tap) as every later frame.
type prefixedSession struct {
	relaySession
	first []byte
}

func (p *prefixedSession) ReadMessage() ([]byte, error) {
	if p.first != nil {
		m := p.first
		p.first = nil
		return m, nil
	}
	return p.relaySession.ReadMessage()
}

// serveBackendAdmission is the backend's side (Go SDK): it answers the
// relay's admit requests on the register control stream with check
// until the stream ends. Requests are checked one at a time; a request
// too short for a sequence number is ignored, and a malformed one is
// refused.
func serveBackendAdmission(control io.ReadWriter, check func(challenge, message1 []byte) bool) error {
	for {
		req, err := readMessage(control)
		if err != nil {
			return err
		}
		if len(req) < admitSeqLen {
			continue
		}
		verdict := admitReject
		if len(req) > admitSeqLen+admitChallengeLen {
			challenge := req[admitSeqLen : admitSeqLen+admitChallengeLen]
			if check(challenge, req[admitSeqLen+admitChallengeLen:]) {
				verdict = admitAccept
			}
		}
		out := append(req[:admitSeqLen:admitSeqLen], verdict)
		if err := writeMessage(control, out); err != nil {
			return err
		}
	}
}
