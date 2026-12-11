---- MODULE LANPath ----
\* LAN path switching under an attacker on the relay and on the LAN
\* (🎯T97.2). Hand-written from the code, which is the only specification
\* of the upgrade: lan_upgrade.go (offerLAN, handleLANOffer, dialLAN,
\* lanTLSConfig, swapTransport), lan.go (LANServer.handleConn,
\* RegisterPending) and c/src/listener_ngtcp2.c (try_lan_upgrade).
\* docs/protocol-v2.md fixes only the frame: the offer travels on the
\* sealed library stream 0x00 || "pigeon.lan" (section 11.5), stream
\* numbers and datagram sequences are per session, not per carrier
\* (section 11.5), and loss must surface as an error, never as silence
\* (sections 13 and 18).
\*
\* The upgrade. After the handshake the backend B makes a 32-byte
\* challenge, registers it as pending for the client's instance ID, and
\* sends the offer (LAN address, challenge, hash of its LAN certificate)
\* over the relay, sealed by the record layer. The client C dials the
\* address, refuses a server whose certificate does not hash to the
\* offer's, sends {challenge, instance ID} on the direct connection and
\* waits for "ok". B's LAN server consumes the pending entry only on a
\* matching challenge, hands the connection to the session, which swaps
\* its carrier to it, and only then writes "ok". C swaps when "ok"
\* arrives and then closes its relay carrier: "ok" says B is already off
\* the relay. B keeps its relay carrier until the relay connection has
\* ended or lanUpgradeTimeout has passed since its swap: until "ok"
\* reaches C, C is on the relay. Each side gives up after a timeout and
\* stays on the relay; there is one offer per session.
\*
\* Until 2026-12-11 (🎯T97.18) "ok" was written before the hand-off and
\* each side closed its relay carrier 50 ms after its own swap, so a side
\* that swapped first could end the relay connection under the other,
\* which reported the session lost. NoSelfInflictedLoss is that property;
\* both old behaviours are its mutants in scripts/ci-run-tlc.sh.
\*
\* The attacker. It carries the relay (it can withhold the offer, or cut
\* the relay connection) and it is on the LAN: it can make C's dial land
\* on a server of its own (answering for the offered address), answer on
\* that server with anything, dial B's LAN server itself with any
\* challenge it knows and the client's instance ID (instance IDs are
\* public), drop or delay any packet, and cut any LAN connection. It has
\* no session key and no private key of B's LAN certificate.
\*
\* Abstractions.
\* - The offer is sealed (RecordLayer.tla checks the record layer): the
\*   attacker can deliver it or not, but cannot forge or alter it.
\* - TLS on the direct connection is perfect: certificate pinning by
\*   hash means C completes a handshake only with the holder of B's
\*   LAN key, and nobody else reads or writes inside that connection.
\* - Challenges are symbols: B's ("chB"), and one the attacker made
\*   ("chA"). Guessing a 32-byte challenge is not modelled.
\* - One session, one client identity, one offer; at most
\*   MaxAttackerDials connections from the attacker.
\* - Timeouts, the swap grace period and QUIC idle timeouts are
\*   nondeterministic steps. Closing a carrier is noticed by the side
\*   that holds the other end, which then reports the session lost.
\* - faulted records that something outside the two SDKs went wrong: the
\*   attacker cut a connection, C gave up waiting for "ok", or B's bound
\*   ran out with C still on the relay. It is history, read only by
\*   NoSelfInflictedLoss.
\* - A close record sent on the relay's primary stream between the two
\*   swaps is not modelled (the receiver reads the old primary stream for
\*   50 ms after its swap, then the new one).
\* - Traffic is not modelled record by record: once a side's carrier is a
\*   connection, its streams and datagrams travel on it. Replays of
\*   records across carriers meet the per-session windows that
\*   RecordLayer.tla checks for any delivery order.

EXTENDS Naturals, FiniteSets

CONSTANTS MaxAttackerDials

\* --- Honest actors' states (the vacuity gate requires each reachable) ---
backend_Relay == "backend_Relay"         \* session up on the relay, no offer yet
backend_Offered == "backend_Offered"     \* offer sent, challenge pending
backend_LAN == "backend_LAN"             \* carrier swapped to a direct connection
backend_Expired == "backend_Expired"     \* offerLAN timed out: stays on the relay
backend_Lost == "backend_Lost"           \* its carrier closed: session reported lost

client_Relay == "client_Relay"           \* session up on the relay
client_Dialing == "client_Dialing"       \* offer received
client_AwaitOK == "client_AwaitOK"       \* verify sent on the direct connection
client_LAN == "client_LAN"               \* carrier swapped to the direct connection
client_Declined == "client_Declined"     \* upgrade failed: stays on the relay
client_Lost == "client_Lost"             \* its carrier closed: session reported lost

ConnIDs == 1..(1 + MaxAttackerDials)  \* 1 is C's dial; the rest the attacker's
Relay == 0                               \* the relay connection, as a carrier

\* Server end of a connection to B's LAN server: "accepted" (awaiting the
\* verify), "verified" (the challenge matched and is consumed; the
\* hand-off to the session is still to run and "ok" is not written),
\* "owned" (the session's carrier, "ok" written), "closed". "orphaned"
\* (open, held by no one, "ok" written) is the state the hand-off must
\* never produce; only the NoSilentPath mutant in scripts/ci-run-tlc.sh
\* reaches it.
NoConn == [dialer |-> "none", server |-> "none", verify |-> "none",
           cend |-> "none", send |-> "none", ok |-> FALSE]

VARIABLES
    backend_state, client_state,
    b_carrier, c_carrier,   \* Relay or a connection ID
    relayUp,                \* the relay connection is open
    pending,                \* B's LAN server: the challenge pending for C, or "none"
    offer,                  \* "none", "sent" (with the attacker), "delivered"
    conns,                  \* [ConnIDs -> connection]
    attKnows,               \* challenges the attacker knows
    faulted                 \* a connection was cut or a bound ran out (history)

vars == <<backend_state, client_state, b_carrier, c_carrier, relayUp, pending, offer, conns, attKnows, faulted>>

Init ==
    /\ backend_state = backend_Relay
    /\ client_state = client_Relay
    /\ b_carrier = Relay
    /\ c_carrier = Relay
    /\ relayUp = TRUE
    /\ pending = "none"
    /\ offer = "none"
    /\ conns = [i \in ConnIDs |-> NoConn]
    /\ attKnows = {"chA"}
    /\ faulted = FALSE

Alive(s) == s \notin {backend_Lost, client_Lost}
CertMatches(server) == server = "B"
ChallengeMatches(ch) == pending /= "none" /\ ch = pending

\* ---------------------------------------------------------------- B ----

\* offerLAN: register the challenge, send the sealed offer.
BOffer ==
    /\ backend_state = backend_Relay
    /\ backend_state' = backend_Offered
    /\ pending' = "chB"
    /\ offer' = "sent"
    /\ UNCHANGED <<client_state, b_carrier, c_carrier, relayUp, conns, attKnows, faulted>>

\* offerLAN's context expires: it returns and its deferred
\* UnregisterPending drops the challenge.
BTimeout ==
    /\ backend_state = backend_Offered
    /\ backend_state' = backend_Expired
    /\ pending' = "none"
    /\ UNCHANGED <<client_state, b_carrier, c_carrier, relayUp, offer, conns, attKnows, faulted>>

\* LANServer.handleConn reads the verify on connection i. A matching
\* challenge is consumed under the lock; anything else closes the
\* connection and leaves the pending entry alone.
BServerVerify(i) ==
    /\ conns[i].server = "B"
    /\ conns[i].send = "accepted"
    /\ conns[i].verify /= "none"
    /\ IF ChallengeMatches(conns[i].verify)
       THEN /\ pending' = "none"
            /\ conns' = [conns EXCEPT ![i].send = "verified"]
       ELSE /\ conns' = [conns EXCEPT ![i].send = "closed"]
            /\ UNCHANGED pending
    /\ UNCHANGED <<backend_state, client_state, b_carrier, c_carrier, relayUp, offer, attKnows, faulted>>

\* handleConn then calls the pending entry's onVerify (lan_upgrade.go,
\* offerLAN), which swaps the session's carrier to the connection in
\* that goroutine, whether or not offerLAN is still waiting, and only
\* then is "ok" written. A session that has ended refuses: the connection
\* is closed and no "ok" is written. Until 2026-12 a connection handed
\* over after offerLAN had given up stayed open with no owner, "ok"
\* already written; TLC found that as a violation of NoSilentPath.
BOnVerify(i) ==
    /\ conns[i].send = "verified"
    /\ IF Alive(backend_state) /\ backend_state /= backend_LAN
       THEN /\ backend_state' = backend_LAN
            /\ b_carrier' = i
            /\ conns' = [conns EXCEPT ![i].send = "owned", ![i].ok = TRUE]
       ELSE /\ conns' = [conns EXCEPT ![i].send = "closed"] \* late hand-off
            /\ UNCHANGED <<backend_state, b_carrier>>
    /\ UNCHANGED <<client_state, c_carrier, relayUp, pending, offer, attKnows, faulted>>

\* B closes its relay carrier lanUpgradeTimeout after its swap (sooner
\* only when the relay connection has already ended, which is no step
\* here). If C is still on the relay then, "ok" did not reach it within
\* the bound: the path failed, and C's loss is not B's doing.
BCloseRelay ==
    /\ backend_state = backend_LAN
    /\ relayUp
    /\ relayUp' = FALSE
    /\ faulted' = (faulted \/ c_carrier = Relay) \* B's bound
    /\ UNCHANGED <<backend_state, client_state, b_carrier, c_carrier, pending, offer, conns, attKnows>>

BCarrierClosed ==
    \/ b_carrier = Relay /\ ~relayUp
    \/ b_carrier /= Relay /\ conns[b_carrier].cend = "closed"

BLost ==
    /\ Alive(backend_state)
    /\ BCarrierClosed
    /\ backend_state' = backend_Lost
    /\ UNCHANGED <<client_state, b_carrier, c_carrier, relayUp, pending, offer, conns, attKnows, faulted>>

\* ---------------------------------------------------------------- C ----

\* The attacker delivers the sealed offer (or never does).
CRecvOffer ==
    /\ client_state = client_Relay
    /\ offer = "sent"
    /\ offer' = "delivered"
    /\ client_state' = client_Dialing
    /\ UNCHANGED <<backend_state, b_carrier, c_carrier, relayUp, pending, conns, attKnows, faulted>>

\* dialLAN: the attacker decides whether the dial reaches B's LAN server
\* or its own. C checks the certificate against the offer's hash; on a
\* match it sends {challenge, instance ID}, otherwise it gives up.
CDial(server) ==
    /\ client_state = client_Dialing
    /\ IF CertMatches(server)
       THEN /\ conns' = [conns EXCEPT ![1] = [dialer |-> "C", server |-> server, verify |-> "chB",
                                             cend |-> "open", ok |-> FALSE,
                                             send |-> IF server = "B" THEN "accepted" ELSE "none"]]
            /\ client_state' = client_AwaitOK
            \* The server end reads the verify: an attacker's server learns it.
            /\ attKnows' = IF server = "A" THEN attKnows \cup {"chB"} ELSE attKnows
       ELSE /\ client_state' = client_Declined
            /\ UNCHANGED <<conns, attKnows>>
    /\ UNCHANGED <<backend_state, b_carrier, c_carrier, relayUp, pending, offer, faulted>>

\* "ok" arrives on connection 1: from B's server once it wrote it, or from
\* an attacker's server whenever it likes. C swaps its carrier.
CRecvOK ==
    /\ client_state = client_AwaitOK
    /\ conns[1].cend = "open"
    /\ (conns[1].server = "A" \/ conns[1].ok)
    /\ client_state' = client_LAN
    /\ c_carrier' = 1
    /\ UNCHANGED <<backend_state, b_carrier, relayUp, pending, offer, conns, attKnows, faulted>>

\* dialLAN's read of "ok" fails or times out: C closes the connection and
\* stays on the relay. B may already be on that connection (it swaps
\* before "ok" is written) and then loses the session: a LAN path that
\* dies between B's swap and C's is not survived.
CTimeout ==
    /\ client_state = client_AwaitOK
    /\ client_state' = client_Declined
    /\ conns' = [conns EXCEPT ![1].cend = "closed"]
    /\ faulted' = TRUE
    /\ UNCHANGED <<backend_state, b_carrier, c_carrier, relayUp, pending, offer, attKnows>>

\* C closes its relay carrier after the swap grace period: "ok" came
\* after B's swap, so B no longer depends on the relay.
CCloseRelay ==
    /\ client_state = client_LAN
    /\ relayUp
    /\ relayUp' = FALSE
    /\ UNCHANGED <<backend_state, client_state, b_carrier, c_carrier, pending, offer, conns, attKnows, faulted>>

CCarrierClosed ==
    \/ c_carrier = Relay /\ ~relayUp
    \/ c_carrier /= Relay /\ conns[c_carrier].send = "closed"

CLost ==
    /\ Alive(client_state)
    /\ CCarrierClosed
    /\ client_state' = client_Lost
    /\ UNCHANGED <<backend_state, b_carrier, c_carrier, relayUp, pending, offer, conns, attKnows, faulted>>

\* --------------------------------------------------------- attacker ----

\* Dial B's LAN server with a challenge it knows and C's instance ID.
ADial(i, ch) ==
    /\ i > 1
    /\ conns[i] = NoConn
    /\ ch \in attKnows
    /\ conns' = [conns EXCEPT ![i] = [dialer |-> "A", server |-> "B", verify |-> ch,
                                     cend |-> "open", send |-> "accepted", ok |-> FALSE]]
    /\ UNCHANGED <<backend_state, client_state, b_carrier, c_carrier, relayUp, pending, offer, attKnows, faulted>>

\* Cut a connection (or let it idle out): both ends close.
ACut(i) ==
    /\ conns[i] /= NoConn
    /\ conns[i].cend /= "closed" \/ conns[i].send \notin {"closed", "none"}
    /\ conns' = [conns EXCEPT ![i].cend = "closed",
                              ![i].send = IF @ = "none" THEN "none" ELSE "closed"]
    /\ faulted' = TRUE
    /\ UNCHANGED <<backend_state, client_state, b_carrier, c_carrier, relayUp, pending, offer, attKnows>>

ACutRelay ==
    /\ relayUp
    /\ relayUp' = FALSE
    /\ faulted' = TRUE
    /\ UNCHANGED <<backend_state, client_state, b_carrier, c_carrier, pending, offer, conns, attKnows>>

Next ==
    \/ BOffer \/ BTimeout \/ BCloseRelay \/ BLost
    \/ \E i \in ConnIDs : BServerVerify(i) \/ BOnVerify(i) \/ ACut(i)
    \/ CRecvOffer \/ CRecvOK \/ CTimeout \/ CCloseRelay \/ CLost
    \/ \E server \in {"B", "A"} : CDial(server)
    \/ \E i \in ConnIDs, ch \in {"chA", "chB"} : ADial(i, ch)
    \/ ACutRelay

Spec == Init /\ [][Next]_vars

\* ------------------------------------------------------- properties ----

\* The session never moves to a path the attacker terminates: B's carrier
\* is a connection C dialled, and C's carrier is a connection to B.
NoAttackerPath ==
    /\ backend_state = backend_LAN => conns[b_carrier].dialer = "C"
    /\ client_state = client_LAN => conns[c_carrier].server = "B"

\* B's challenge never reaches the attacker.
ChallengeSecret == "chB" \notin attKnows

\* Traffic is not lost without an error across a switch: while C is on a
\* direct connection, B's end of it is B's carrier, about to become it,
\* or closed (which C notices and reports as a lost session). An open
\* end that nobody owns would swallow C's traffic and never close.
NoSilentPath ==
    client_state = client_LAN => conns[c_carrier].send /= "orphaned"

\* Neither side loses the session to the other side's part in an upgrade
\* (🎯T97.18): a session is reported lost only after the attacker cut a
\* connection, C gave up waiting for "ok", or B's bound ran out with C
\* still on the relay. Closing the relay carrier after a swap, on either
\* side and in either order, never does it.
NoSelfInflictedLoss ==
    (backend_state = backend_Lost \/ client_state = client_Lost) => faulted

\* ------------------------------------------- witnesses (cmd/tlcgate) ----
Reach_BothOnLAN == backend_state = backend_LAN /\ client_state = client_LAN /\ b_carrier = c_carrier
Reach_BothOnLANRelayClosed == Reach_BothOnLAN /\ ~relayUp
Reach_AttackerDialRefused == \E i \in ConnIDs : conns[i].dialer = "A" /\ conns[i].send = "closed"
Reach_AttackerServerRefused == client_state = client_Declined /\ conns[1] = NoConn

====
