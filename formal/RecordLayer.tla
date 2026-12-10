---- MODULE RecordLayer ----
\* The v2 record layer (docs/protocol-v2.md sections 11 and 12) under an
\* attacker that owns the channel (🎯T97.2). Hand-written; not generated.
\*
\* What is modelled. One direction of one session: what the sender S
\* sealed, and how the receiver R opens it, as c/src/record.c and
\* c/src/session.c do. S opened streams 1..NumStreams (opener role S;
\* each first frame carries the stream number in clear and the sealed
\* open record at counter 0, section 11.5) and writes on one stream R
\* opened (opener role R, number 1, whose counter 0 is a data record).
\* On every stream S wrote MaxMsgs data records and a close record
\* (section 11.7), and it sent datagrams 0..NumDatagrams-1 (section 12).
\*
\* The attacker. Every frame S writes goes to the attacker, never to R.
\* The attacker delivers any frame it holds, any number of times, in any
\* order, to any of R's QUIC streams (slots) or as a datagram, choosing
\* every cleartext field afresh: the stream-number header of a first
\* frame, the record-type byte, the datagram sequence number. It also
\* holds frames of the other direction, of an earlier session, and frames
\* sealed under a key of its own, and it can end (FIN) or reset any of
\* R's QUIC streams. So it can drop, duplicate, reorder, delay, truncate,
\* replay across streams and between streams and datagrams, and inject.
\*
\* Abstractions.
\* - S is fixed: all of its frames are with the attacker from the start.
\*   The attacker can withhold or delay any frame for ever, so a sender
\*   that writes fewer records, does not close, or writes later is
\*   covered: its behaviours are the ones here in which the attacker
\*   withholds those frames. The properties compare R's deliveries with
\*   what S wrote, and a frame R opens was necessarily written.
\* - Authenticated encryption is perfect and symbolic: a frame records
\*   its key, nonce, sealed type and plaintext, and opens only under the
\*   same key with the same nonce and the same associated data (the type
\*   byte for records, the sequence bytes for datagrams, so a record
\*   never opens as a datagram nor the reverse even under one key). The
\*   attacker knows no session key.
\* - Keys are symbols of what the KDF binds (sections 11.1, 12.1): the
\*   session and direction ("fwd" is this one, S to R; "rev" is R to S;
\*   "old" an earlier session), the opener role and the stream number;
\*   the datagram key binds the session and direction.
\* - One direction: the other uses other keys and is symmetric; its
\*   frames appear here only as attacker material.
\* - Small bounds: NumStreams, MaxMsgs, NumDatagrams, NumSlots QUIC
\*   streams the attacker may open towards R, a seen-stream window of
\*   StreamWindow and a datagram window of DatagramWindow (1024 and 64 in
\*   the spec). The reserved value 2^64 - 1 is the number one past the
\*   largest the sender uses.
\* - Not modelled: stream names and policy, the primary stream and
\*   session close (section 13), datagram fragment headers and channel
\*   IDs, counter exhaustion, frame sizes, R's concurrency (check, open
\*   and commit are one atomic step, as the spec's lock makes them).

EXTENDS Naturals, Sequences, FiniteSets

CONSTANTS NumStreams, MaxMsgs, NumDatagrams, NumSlots, StreamWindow, DatagramWindow

Slots == 1..NumSlots
SlotIDs == {0} \cup Slots                 \* slot 0: R's own stream <<"R", 1>>
ReservedNumber == NumStreams + 1          \* 2^64 - 1 for stream numbers
ReservedSeq == NumDatagrams               \* 2^64 - 1 for datagram sequences
AllStreams == {<<"S", n>> : n \in 1..NumStreams} \cup {<<"R", 1>>}

\* --- Symbolic keys ---
StreamKey(sess, o, n) == <<"stream", sess, o, n>>
DatagramKey(sess) == <<"datagram", sess>>

\* --- Frames ---
Rec(key, n, type, msg) == [key |-> key, n |-> n, type |-> type, msg |-> msg]
DataMsg(sid, i) == <<"data", sid[1], sid[2], i>>
OpenMsg(n) == <<"open", n>>
DgMsg(q) == <<"dg", q>>

\* The counter of S's i-th data record on sid (1-based): S-opened streams
\* spent counter 0 on the open record.
Counter(sid, i) == IF sid[1] = "S" THEN i ELSE i - 1

\* What S wrote: the plaintexts per stream, and every frame.
Sent(sid) == [i \in 1..MaxMsgs |-> DataMsg(sid, i)]
SWire ==
    {Rec(StreamKey("fwd", "S", n), 0, "data", OpenMsg(n)) : n \in 1..NumStreams}
    \cup {Rec(StreamKey("fwd", sid[1], sid[2]), Counter(sid, i), "data", DataMsg(sid, i)) :
            sid \in AllStreams, i \in 1..MaxMsgs}
    \cup {Rec(StreamKey("fwd", sid[1], sid[2]), Counter(sid, MaxMsgs + 1), "close", <<"close">>) :
            sid \in AllStreams}
    \cup {Rec(DatagramKey("fwd"), q, "dg", DgMsg(q)) : q \in 0..(NumDatagrams - 1)}
\* What else the attacker holds: frames of the reverse direction and of an
\* earlier session (sealed under keys R does not use), and frames sealed
\* under a key of its own.
Foreign == {
    Rec(StreamKey("rev", "S", 1), 0, "data", OpenMsg(1)),
    Rec(StreamKey("rev", "S", 1), 1, "data", <<"data", "rev", 1, 1>>),
    Rec(StreamKey("old", "R", 1), 0, "data", <<"data", "old", 1, 1>>),
    Rec(DatagramKey("rev"), 0, "dg", <<"dg-rev", 0>>),
    Rec(DatagramKey("old"), 1, "dg", <<"dg-old", 1>>),
    Rec(<<"attacker">>, 1, "close", <<"close">>),
    Rec(<<"attacker">>, ReservedSeq - 1, "dg", <<"dg-forged", ReservedSeq - 1>>)
}
Known == SWire \cup Foreign

\* --- Sliding window (section 12.4; section 11.6 uses the same state) ---
\* bits is the set of offsets d whose bit is set: sequence top - d was
\* accepted.
WCheck(w, size, q, reserved) ==
    /\ q /= reserved
    /\ \/ q > w.top
       \/ /\ w.top - q < size
          /\ (w.top - q) \notin w.bits
WCommit(w, size, q) ==
    IF q > w.top
    THEN [top |-> q,
          bits |-> IF q - w.top >= size THEN {0}
                   ELSE {d + (q - w.top) : d \in {b \in w.bits : b + (q - w.top) < size}} \cup {0}]
    ELSE [top |-> w.top, bits |-> w.bits \cup {w.top - q}]
InitWindow == [top |-> 0, bits |-> {}]

VARIABLES
    slot,        \* R's QUIC streams
    seen,        \* R's seen-stream-number window (section 11.6)
    dgWin,       \* R's datagram replay window (section 12.4)
    dgGot,       \* datagrams R delivered, in order
    aborted      \* R aborted the session

vars == <<slot, seen, dgWin, dgGot, aborted>>

\* A slot's status: "idle" (nothing yet), "open" (bound to a stream), then
\* "eof" (clean end), "truncated", "reset", or "discarded" (ended before
\* a first frame). rclosed: a verified close record arrived.
IdleSlot == [st |-> "idle", sid |-> <<"none", 0>>, ctr |-> 0, rclosed |-> FALSE, got |-> <<>>]

Init ==
    /\ slot = [i \in SlotIDs |->
                 IF i = 0 THEN [IdleSlot EXCEPT !.st = "open", !.sid = <<"R", 1>>]
                 ELSE IdleSlot]
    /\ seen = InitWindow
    /\ dgWin = InitWindow
    /\ dgGot = <<>>
    /\ aborted = FALSE

\* R's key for a stream it receives on: this session, direction S to R.
RStreamKey(sid) == StreamKey("fwd", sid[1], sid[2])

\* Any failure that section 11 says aborts the session. An aborted
\* session is over: nothing more happens.
Abort ==
    /\ aborted' = TRUE
    /\ UNCHANGED <<slot, seen, dgWin, dgGot>>

\* The attacker delivers frame f as the first frame of slot i, claiming
\* stream number num in the cleartext header (sections 11.5, 11.6).
RFirstFrame(i, f, num) ==
    /\ ~aborted
    /\ slot[i].st = "idle"
    /\ IF num = 0 \/ num = ReservedNumber THEN Abort
       ELSE IF ~WCheck(seen, StreamWindow, num, ReservedNumber) THEN Abort
       ELSE IF ~(f.key = RStreamKey(<<"S", num>>) /\ f.n = 0 /\ f.type = "data") THEN Abort
       ELSE /\ seen' = WCommit(seen, StreamWindow, num)
            /\ slot' = [slot EXCEPT ![i] = [@ EXCEPT !.st = "open", !.sid = <<"S", num>>, !.ctr = 1]]
            /\ UNCHANGED <<dgWin, dgGot, aborted>>

\* The attacker delivers frame f on slot i as its next record, with
\* cleartext type byte ty (sections 11.3, 11.7, 11.8).
RRecord(i, f, ty) ==
    /\ ~aborted
    /\ slot[i].st = "open"
    /\ IF slot[i].rclosed THEN Abort                         \* bytes after close
       ELSE IF ~(f.key = RStreamKey(slot[i].sid) /\ f.n = slot[i].ctr /\ f.type = ty) THEN Abort
       ELSE IF ty = "close"
            THEN /\ slot' = [slot EXCEPT ![i] = [@ EXCEPT !.rclosed = TRUE, !.ctr = @ + 1]]
                 /\ UNCHANGED <<seen, dgWin, dgGot, aborted>>
            ELSE /\ slot' = [slot EXCEPT ![i] = [@ EXCEPT !.got = Append(@, f.msg), !.ctr = @ + 1]]
                 /\ UNCHANGED <<seen, dgWin, dgGot, aborted>>

\* The attacker ends slot i (QUIC FIN). Only a verified close record makes
\* that a clean end; anything else is a truncation (section 11.7).
RFin(i) ==
    /\ ~aborted
    /\ slot[i].st \in {"idle", "open"}
    /\ slot' = [slot EXCEPT ![i].st =
                  IF slot[i].st = "idle" THEN "discarded"
                  ELSE IF slot[i].rclosed THEN "eof" ELSE "truncated"]
    /\ UNCHANGED <<seen, dgWin, dgGot, aborted>>

RReset(i) ==
    /\ ~aborted
    /\ slot[i].st = "open"
    /\ slot' = [slot EXCEPT ![i].st = "reset"]
    /\ UNCHANGED <<seen, dgWin, dgGot, aborted>>

\* The attacker delivers frame f as a datagram claiming sequence q:
\* check, open, then commit; any failure drops it silently and leaves the
\* window as it was (sections 12.4, 12.5).
RDatagram(f, q) ==
    /\ ~aborted
    /\ WCheck(dgWin, DatagramWindow, q, ReservedSeq)
    /\ IF f.key = DatagramKey("fwd") /\ f.n = q /\ f.type = "dg"
       THEN /\ dgWin' = WCommit(dgWin, DatagramWindow, q)
            /\ dgGot' = Append(dgGot, f.msg)
       ELSE /\ dgWin' = dgWin \* the tag failed: dropped, window untouched
            /\ dgGot' = dgGot
    /\ UNCHANGED <<slot, seen, aborted>>

Next ==
    \/ \E i \in Slots, f \in Known, num \in 0..ReservedNumber : RFirstFrame(i, f, num)
    \/ \E i \in SlotIDs, f \in Known, ty \in {"data", "close"} : RRecord(i, f, ty)
    \/ \E i \in SlotIDs : RFin(i) \/ RReset(i)
    \/ \E f \in Known, q \in 0..ReservedSeq : RDatagram(f, q)

Spec == Init /\ [][Next]_vars

\* ------------------------------------------------------- properties ----

Bound(i) == slot[i].st \notin {"idle", "discarded"}
IsData(m) == m[1] = "data"
IsPrefix(a, b) == Len(a) <= Len(b) /\ SubSeq(b, 1, Len(a)) = a
OwnData(i) == SelectSeq(slot[i].got, LAMBDA m : IsData(m) /\ <<m[2], m[3]>> = slot[i].sid)

\* A stream delivers a prefix of what was sent on it, in order.
StreamInOrder ==
    \A i \in SlotIDs : Bound(i) => IsPrefix(OwnData(i), Sent(slot[i].sid))

\* A data record never surfaces on another stream: not another number,
\* not the other opener's stream, not another direction or session.
NoCrossStream ==
    \A i \in SlotIDs : \A k \in 1..Len(slot[i].got) :
        IsData(slot[i].got[k]) => <<slot[i].got[k][2], slot[i].got[k][3]>> = slot[i].sid

\* Only data records surface on a stream, and only datagrams this session
\* sent surface as datagrams.
NoCrossChannel ==
    /\ \A i \in SlotIDs : \A k \in 1..Len(slot[i].got) : IsData(slot[i].got[k])
    /\ \A k \in 1..Len(dgGot) : dgGot[k] \in {DgMsg(q) : q \in 0..(NumDatagrams - 1)}

\* A clean end of stream only after the sender's close record, with all
\* it sent delivered: truncation is never a clean close.
CleanCloseOnlyAfterClose ==
    \A i \in SlotIDs : slot[i].st = "eof" => slot[i].got = Sent(slot[i].sid)

\* Each stream reaches the application through at most one of R's QUIC
\* streams: a replayed first frame never opens it again.
StreamOpenedOnce ==
    \A i, j \in SlotIDs : (i /= j /\ Bound(i) /\ Bound(j)) => slot[i].sid /= slot[j].sid

\* A datagram is delivered at most once.
DatagramAtMostOnce ==
    \A j, k \in 1..Len(dgGot) : j /= k => dgGot[j] /= dgGot[k]

\* Only authentic datagrams move the replay window: its top is always 0
\* or a sequence R accepted, so a forged datagram never pushes genuine
\* ones out of the window (section 12.4).
WindowFollowsAccepted ==
    dgWin.top = 0 \/ DgMsg(dgWin.top) \in {dgGot[k] : k \in 1..Len(dgGot)}

\* ------------------------------------------- witnesses (cmd/tlcgate) ----
\* The honest outcomes and the attack outcomes the invariants are about.

Reach_StreamDelivers == \E i \in Slots : slot[i].got = Sent(slot[i].sid)
Reach_ROpenedStreamDelivers == slot[0].got = Sent(<<"R", 1>>)
Reach_CleanClose == \E i \in Slots : slot[i].st = "eof"
Reach_CleanCloseROpened == slot[0].st = "eof"
Reach_Truncated == \E i \in SlotIDs : slot[i].st = "truncated" /\ Len(slot[i].got) > 0
Reach_Reset == \E i \in SlotIDs : slot[i].st = "reset"
Reach_Discarded == \E i \in Slots : slot[i].st = "discarded"
Reach_TwoStreams == \E i, j \in Slots : i /= j /\ Bound(i) /\ Bound(j)
Reach_LaterStreamFirst == \E i \in Slots : slot[i].sid = <<"S", NumStreams>> /\ seen.top = NumStreams /\ seen.bits = {0}
Reach_Aborted == aborted
Reach_AllDatagrams == Len(dgGot) = NumDatagrams
Reach_DatagramsReordered == \E j, k \in 1..Len(dgGot) : j < k /\ dgGot[j][2] > dgGot[k][2]
Reach_WindowSlid == dgWin.top >= DatagramWindow

====
