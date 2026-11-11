// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package pigeon

import (
	"context"
	"crypto/rand"
	"encoding/binary"
	"errors"
	"fmt"
	"net"
	"sync"
	"time"
)

// RFC 8489 STUN Binding (Phase 1). No ICE, no TURN — those are Phase 2.
// A Binding request learns the server-reflexive (NAT-mapped) address of
// the socket it is sent from. That socket is the same PacketConn later
// used for the srflx QUIC path, so the NAT mapping stays valid.

const (
	stunMagicCookie = 0x2112A442
	stunHeaderSize  = 20

	stunBindingRequest = 0x0001
	stunBindingSuccess = 0x0101
	stunAttrMappedAddr = 0x0001
	stunAttrXorMapped  = 0x0020
	stunFamilyIPv4     = 0x01
	stunFamilyIPv6     = 0x02

	defaultStunTimeout = 3 * time.Second
)

// ErrStunTimeout is returned when no Binding Success arrives.
var ErrStunTimeout = errors.New("stun: binding timeout")

// StunServer answers RFC 8489 Binding Requests with XOR-MAPPED-ADDRESS
// of the client's source. It is the optional "pigeon relay STUN
// endpoint" (🎯T43): run it next to the relay, or point peers at any
// other STUN server via RegisterArgs.STUN / ConnectArgs.STUN.
type StunServer struct {
	conn   *net.UDPConn
	closed chan struct{}
	once   sync.Once
}

// NewStunServer listens on addr (e.g. "127.0.0.1:0" or ":3478") and
// serves Binding requests until Close.
func NewStunServer(addr string) (*StunServer, error) {
	if addr == "" {
		addr = ":3478"
	}
	udpAddr, err := net.ResolveUDPAddr("udp", addr)
	if err != nil {
		return nil, fmt.Errorf("stun listen: %w", err)
	}
	conn, err := net.ListenUDP("udp", udpAddr)
	if err != nil {
		return nil, fmt.Errorf("stun listen: %w", err)
	}
	s := &StunServer{conn: conn, closed: make(chan struct{})}
	go s.serve()
	return s, nil
}

// Addr returns host:port the server is bound to.
func (s *StunServer) Addr() string {
	if s == nil || s.conn == nil {
		return ""
	}
	return s.conn.LocalAddr().String()
}

// Close stops the server.
func (s *StunServer) Close() error {
	if s == nil {
		return nil
	}
	var err error
	s.once.Do(func() {
		close(s.closed)
		err = s.conn.Close()
	})
	return err
}

func (s *StunServer) serve() {
	buf := make([]byte, 2048)
	for {
		n, raddr, err := s.conn.ReadFromUDP(buf)
		if err != nil {
			select {
			case <-s.closed:
				return
			default:
				return
			}
		}
		resp, ok := stunBindingSuccessResponse(buf[:n], raddr)
		if !ok {
			continue
		}
		_, _ = s.conn.WriteToUDP(resp, raddr)
	}
}

// StunBinding sends a Binding Request from conn to server (host:port)
// and returns the XOR-MAPPED-ADDRESS (or MAPPED-ADDRESS) as host:port.
// conn must be the socket that will later carry the srflx QUIC path.
func StunBinding(ctx context.Context, conn net.PacketConn, server string) (string, error) {
	if conn == nil {
		return "", errors.New("stun: nil PacketConn")
	}
	if server == "" {
		return "", errors.New("stun: empty server")
	}
	dst, err := net.ResolveUDPAddr("udp", server)
	if err != nil {
		return "", fmt.Errorf("stun resolve: %w", err)
	}

	txid := make([]byte, 12)
	if _, err := rand.Read(txid); err != nil {
		return "", fmt.Errorf("stun txid: %w", err)
	}
	req := encodeStunBindingRequest(txid)

	if deadline, ok := ctx.Deadline(); ok {
		_ = conn.SetDeadline(deadline)
		defer conn.SetDeadline(time.Time{})
	} else {
		_ = conn.SetDeadline(time.Now().Add(defaultStunTimeout))
		defer conn.SetDeadline(time.Time{})
	}

	if _, err := conn.WriteTo(req, dst); err != nil {
		return "", fmt.Errorf("stun write: %w", err)
	}

	buf := make([]byte, 2048)
	for {
		if err := ctx.Err(); err != nil {
			return "", err
		}
		n, _, err := conn.ReadFrom(buf)
		if err != nil {
			if ctx.Err() != nil {
				return "", ctx.Err()
			}
			var ne net.Error
			if errors.As(err, &ne) && ne.Timeout() {
				return "", ErrStunTimeout
			}
			return "", fmt.Errorf("stun read: %w", err)
		}
		mapped, ok := decodeStunMappedAddress(buf[:n], txid)
		if !ok {
			continue
		}
		return mapped, nil
	}
}

func encodeStunBindingRequest(txid []byte) []byte {
	msg := make([]byte, stunHeaderSize)
	binary.BigEndian.PutUint16(msg[0:2], stunBindingRequest)
	binary.BigEndian.PutUint16(msg[2:4], 0)
	binary.BigEndian.PutUint32(msg[4:8], stunMagicCookie)
	copy(msg[8:20], txid)
	return msg
}

func stunBindingSuccessResponse(req []byte, raddr *net.UDPAddr) ([]byte, bool) {
	if len(req) < stunHeaderSize {
		return nil, false
	}
	if binary.BigEndian.Uint16(req[0:2]) != stunBindingRequest {
		return nil, false
	}
	if binary.BigEndian.Uint32(req[4:8]) != stunMagicCookie {
		return nil, false
	}
	txid := req[8:20]

	ip := raddr.IP.To4()
	family := byte(stunFamilyIPv4)
	var xaddr []byte
	if ip != nil {
		xaddr = make([]byte, 4)
		copy(xaddr, ip)
		mc := []byte{0x21, 0x12, 0xA4, 0x42}
		for i := range xaddr {
			xaddr[i] ^= mc[i]
		}
	} else {
		ip = raddr.IP.To16()
		if ip == nil {
			return nil, false
		}
		family = stunFamilyIPv6
		xaddr = make([]byte, 16)
		copy(xaddr, ip)
		mc := []byte{0x21, 0x12, 0xA4, 0x42}
		for i := 0; i < 4; i++ {
			xaddr[i] ^= mc[i]
		}
		for i := 0; i < 12; i++ {
			xaddr[4+i] ^= txid[i]
		}
	}
	xport := uint16(raddr.Port) ^ uint16(stunMagicCookie>>16)

	// attribute: type(2)+len(2)+reserved(1)+family(1)+xport(2)+xaddr
	attrLen := 4 + len(xaddr)
	attr := make([]byte, 4+attrLen)
	binary.BigEndian.PutUint16(attr[0:2], stunAttrXorMapped)
	binary.BigEndian.PutUint16(attr[2:4], uint16(attrLen))
	attr[4] = 0
	attr[5] = family
	binary.BigEndian.PutUint16(attr[6:8], xport)
	copy(attr[8:], xaddr)
	for len(attr)%4 != 0 {
		attr = append(attr, 0)
	}

	msg := make([]byte, stunHeaderSize+len(attr))
	binary.BigEndian.PutUint16(msg[0:2], stunBindingSuccess)
	binary.BigEndian.PutUint16(msg[2:4], uint16(len(attr)))
	binary.BigEndian.PutUint32(msg[4:8], stunMagicCookie)
	copy(msg[8:20], txid)
	copy(msg[20:], attr)
	return msg, true
}

func decodeStunMappedAddress(msg, wantTxid []byte) (string, bool) {
	if len(msg) < stunHeaderSize {
		return "", false
	}
	if binary.BigEndian.Uint16(msg[0:2]) != stunBindingSuccess {
		return "", false
	}
	if binary.BigEndian.Uint32(msg[4:8]) != stunMagicCookie {
		return "", false
	}
	if len(wantTxid) == 12 && string(msg[8:20]) != string(wantTxid) {
		return "", false
	}
	length := int(binary.BigEndian.Uint16(msg[2:4]))
	if stunHeaderSize+length > len(msg) {
		return "", false
	}
	body := msg[stunHeaderSize : stunHeaderSize+length]
	txid := msg[8:20]
	off := 0
	for off+4 <= len(body) {
		atyp := binary.BigEndian.Uint16(body[off : off+2])
		alen := int(binary.BigEndian.Uint16(body[off+2 : off+4]))
		off += 4
		if off+alen > len(body) {
			return "", false
		}
		val := body[off : off+alen]
		pad := (4 - alen%4) % 4
		off += alen + pad
		switch atyp {
		case stunAttrXorMapped:
			if host, ok := decodeXorMapped(val, txid); ok {
				return host, true
			}
		case stunAttrMappedAddr:
			if host, ok := decodeMapped(val); ok {
				return host, true
			}
		}
	}
	return "", false
}

func decodeXorMapped(val, txid []byte) (string, bool) {
	if len(val) < 8 {
		return "", false
	}
	family := val[1]
	xport := binary.BigEndian.Uint16(val[2:4]) ^ uint16(stunMagicCookie>>16)
	switch family {
	case stunFamilyIPv4:
		if len(val) < 8 {
			return "", false
		}
		ip := make(net.IP, 4)
		copy(ip, val[4:8])
		mc := []byte{0x21, 0x12, 0xA4, 0x42}
		for i := range ip {
			ip[i] ^= mc[i]
		}
		return net.JoinHostPort(ip.String(), fmt.Sprintf("%d", xport)), true
	case stunFamilyIPv6:
		if len(val) < 20 || len(txid) < 12 {
			return "", false
		}
		ip := make(net.IP, 16)
		copy(ip, val[4:20])
		mc := []byte{0x21, 0x12, 0xA4, 0x42}
		for i := 0; i < 4; i++ {
			ip[i] ^= mc[i]
		}
		for i := 0; i < 12; i++ {
			ip[4+i] ^= txid[i]
		}
		return net.JoinHostPort(ip.String(), fmt.Sprintf("%d", xport)), true
	default:
		return "", false
	}
}

func decodeMapped(val []byte) (string, bool) {
	if len(val) < 8 {
		return "", false
	}
	family := val[1]
	port := binary.BigEndian.Uint16(val[2:4])
	switch family {
	case stunFamilyIPv4:
		ip := net.IP(val[4:8])
		return net.JoinHostPort(ip.String(), fmt.Sprintf("%d", port)), true
	case stunFamilyIPv6:
		if len(val) < 20 {
			return "", false
		}
		ip := net.IP(val[4:20])
		return net.JoinHostPort(ip.String(), fmt.Sprintf("%d", port)), true
	default:
		return "", false
	}
}
