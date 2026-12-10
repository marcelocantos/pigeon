// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"errors"
	"io"

	"github.com/marcelocantos/pigeon/cwire"
	"github.com/quic-go/quic-go"
	"github.com/quic-go/webtransport-go"
)

// streamCtl is the optional FIN/RST surface on a QUIC-backed stream.
// CloseWrite emits STREAM FIN (write half-close). Reset emits
// RESET_STREAM + STOP_SENDING. Implementations that only have Close()
// treat both as Close.
type streamCtl interface {
	CloseWrite() error
	Reset() error
}

func closeWrite(rwc io.ReadWriteCloser) error {
	if rwc == nil {
		return nil
	}
	if c, ok := rwc.(streamCtl); ok {
		return c.CloseWrite()
	}
	switch s := rwc.(type) {
	case *quic.Stream:
		return s.Close()
	case *webtransport.Stream:
		return s.Close()
	default:
		return rwc.Close()
	}
}

func resetStream(rwc io.ReadWriteCloser) error {
	if rwc == nil {
		return nil
	}
	if c, ok := rwc.(streamCtl); ok {
		return c.Reset()
	}
	switch s := rwc.(type) {
	case *quic.Stream:
		s.CancelWrite(0)
		s.CancelRead(0)
		return nil
	case *webtransport.Stream:
		s.CancelWrite(0)
		s.CancelRead(0)
		return nil
	default:
		return rwc.Close()
	}
}

// readCanceller is a stream that can stop its read side by itself: a
// transport other than QUIC and WebTransport (a test carrier) implements
// it so a stream's release can stop the peer's sending.
type readCanceller interface {
	CancelRead()
}

// cancelRead stops reading a stream: the peer is told to stop sending
// (STOP_SENDING), the stream's QUIC slot can return to the peer, and a
// Read blocked on the stream returns an error. It is a no-op once the
// stream has been read to its end. It leaves the write side alone, so a
// close record and FIN already queued are still delivered.
func cancelRead(rwc io.ReadWriteCloser) {
	switch s := rwc.(type) {
	case nil:
	case *quic.Stream:
		s.CancelRead(0)
	case *webtransport.Stream:
		s.CancelRead(0)
	case readCanceller:
		s.CancelRead()
	}
}

// IsStreamReset reports whether err is a stream reset (ErrStreamReset
// from a Stream, or a QUIC/WebTransport RESET_STREAM), as opposed to a
// clean end (io.EOF) or a truncation.
func IsStreamReset(err error) bool {
	if err == nil {
		return false
	}
	if errors.Is(err, cwire.ErrStreamReset) {
		return true
	}
	var qe *quic.StreamError
	if errors.As(err, &qe) {
		return true
	}
	var we *webtransport.StreamError
	return errors.As(err, &we)
}

func closeWritePair(p readWriteCloserPair) {
	if p == nil {
		return
	}
	if c, ok := p.(streamCtl); ok {
		_ = c.CloseWrite()
		return
	}
	_ = p.Close()
}

// readStopper is the optional "stop reading" surface of a relay stream:
// it ends the read side alone, which tells the sender to stop
// (STOP_SENDING) and returns the stream's slot once the sender has
// answered, without touching the write side, where the other direction
// of the same stream may still be in flight.
type readStopper interface {
	StopReading()
}

// writeEnder is the optional surface that says when a relay stream's
// write side has ended: closed or reset by the relay, or refused by the
// peer (STOP_SENDING). A nil channel never fires.
type writeEnder interface {
	WriteEnded() <-chan struct{}
}

// stopReadingPair stops reading p when it can; a stream with no such
// control is left as it is.
func stopReadingPair(p readWriteCloserPair) {
	if s, ok := p.(readStopper); ok {
		s.StopReading()
	}
}

func resetPair(p readWriteCloserPair) {
	if p == nil {
		return
	}
	if c, ok := p.(streamCtl); ok {
		_ = c.Reset()
		return
	}
	_ = p.Close()
}
