# machgen: one description of a protocol, everything else generated

Status: design with a working slice, on branch `machgen-merge`. Nothing
here is wired into pigeon's build or gates yet.

## Recommendation

Finish it, as sqlpipe's machgen grown to cover what pigeon's protogen
covers, living in pigeon as the package `machgen/` and the command
`cmd/machgen`. The base is machgen, not protogen: protogen's generated
machines leave guards and most updates to hand-written callbacks, and no
shipped pigeon code runs them, while machgen's step function is complete
and is what sqlpipe ships. The first shippable step is sqlpipe building
its machines with this tool (its outputs are byte-identical today) and
T155 writing its round as a protocol description that also yields the
system model, the seeded-fault run and the versioned wire examples.

What it is worth, plainly: it will not move the line count much (thousands
of generated lines per protocol, not millions), but it is the first
generator in the estate whose output is behaviour and whose checks come
with it. One 365-line description gives 2,635 generated lines in two
languages and four models, and 58 seeded faults were tried against it
without anyone writing a test; 48 were caught.

## What was built

`machgen/examples/rounds.yaml` describes the machine T155 needs (sqlpipe
`docs/schema-as-rows.md` section 3): a round names the schema version its
rows need; the answerer refuses with its own version when it has another;
the asker waits for the definition and always starts a round after one; a
reconnect starts a round; a retry timer covers loss; protocol 10 falls
back to 9 against an old answerer. From that one file, `machgen gen`
writes:

| Output | Lines | What it is |
|---|---|---|
| `gen/cpp/rounds.hpp` | 741 | messages, wire codec, both step functions, trace records (C++20, no dependencies) |
| `gen/go/rounds/rounds.go` | 816 | the same in Go |
| `gen/tla/*Machine.tla`, `*Any.tla` | 251 | each machine as a TLA+ operator, and each against any environment |
| `gen/tla/RoundsSystem.tla`, `RoundsSettles.tla` | 267 | both machines, a network that loses, repeats and reorders, a link cut, schema changes; and the same system with patient timers and fairness |
| `gen/tla/StepTrace.tla`, `StepUncovered.tla` | 50 | recorded steps checked against the operators; every transition must have been taken |
| `gen/cpp/rounds_conform.cpp`, `gen/go/rounds/conform*.go` | 341 | random steps and wire-example checks in both languages |
| `gen/wire/examples.json` | 9 | every message at every version, as bytes |
| `gen/docs/rounds.md` | 121 | the protocol page |

`machgen/examples/check.sh` runs everything below. What I saw it do:

1. **Stale gate.** `machgen gen --check` fails on a changed, missing or
   extra generated file (tried all three).
2. **Two languages, one behaviour.** The C++ and Go programs take the
   same 20,000 random steps per machine (same generator, same draws) and
   write the same file byte for byte: 20,708 distinct steps. TLC then
   checks each recorded step against the generated TLA+ operator, and that
   every transition was taken. Both codecs encode and decode the wire
   examples, old version and new.
3. **Models.** `machgen models` runs TLC on all of them. Each machine
   against any environment: AskerAny (128 states), AnswererAny (6). The
   system, RoundsSystem (242,871 states, 7 s on two cores): two
   invariants, and every transition is taken by some run except the six
   marked `unreachable`, which none takes. What it comes to,
   RoundsSettles (41,602 states, 6 s): with patient timers the asker ends
   Live at the answerer's version and stays there, within seven rounds.
4. **Faults seeded in the generators.** Five, each caught by the check
   meant for it: a wrong comparison in the C++ printer and a dropped
   update in the Go printer (the two languages record different steps), a
   wrong comparison in the TLA+ printer (a recorded step is not what the
   operator gives), a byte-order fault in the C++ codec and a version
   fault in the Go codec (the wire example at version 9 does not encode).
5. **Faults seeded in the description.** `machgen mutants` makes 58
   faulty descriptions (a guard dropped or negated, a transition removed,
   an update or a send dropped, a move that stays put) and runs the
   validator and the models on each: 4 refused by the validator, 44 by a
   model, 10 survive. The list is `examples/rounds/mutants.txt`; the
   survivors are discussed under costs below.
6. **sqlpipe moves over unchanged.** `machgen --root <sqlpipe> --check`
   reports the C++ region of `dist/sqlpipe.cpp` and every generated
   `.tla` and `.cfg` identical to what sqlpipe's own `tools/machgen`
   wrote, on `schema-as-rows` (7394d63) and on master (2fea9d0). Its four
   machines also generate as standalone C++ and as Go, new for sqlpipe,
   and pass check 2: master 17,553 distinct steps, replica 20,000,
   notify 1,360, peer 904.
7. **pigeon moves over with the same behaviour.** `machgen
   convert-pigeon` turns `protocol/pathswitch.yaml` (428 lines) into
   `examples/pathswitch.yaml` (298) and `protocol/pairing.yaml` (372) into
   `examples/pairingceremony.yaml` (210). A test steps pigeon's own
   generated Go machine and the converted one from every state, with
   every value of every variable, on every event and every combination of
   guard facts: 208,830 steps for PathSwitch's three actors and 8,136 for
   pairing's two agree on next state, variables, actions and sends. In
   7,680 of them the converted machine makes an update pigeon's generated
   Go leaves to a hand-written action. Two faults seeded in the converted
   machine were both caught. All ten of PathSwitch's invariants converted
   and hold in the generated system model (20,760 states). Pairing keeps
   2 of its 7 properties; the rest need cryptography or leads-to.
   `session.yaml` (1,019 lines) converts and generates too, with 17
   notes.

The checks found three things nobody was looking for. The model found a
real fault in my first draft of the round, in five steps: a repeated "unsupported" answer arriving after the fall back to
version 9 looked like a refusal of version 9 and stopped the asker for
good. The fix is a field naming the refused version. sqlpipe's
`replica.yaml` has the same shape (`error_version_refused_*` then
`error_fatal`); whether its transport can repeat or delay a refusal is a
question for the T155 worker, not something I checked. The
every-transition check found a transition in my description that no run
can take (a refusal naming the version the asker already has: the
definition that would make it so always starts a new round first), so I
removed it; all eight faults seeded in it had survived until then. And it
found that nothing in pigeon's PathSwitch sends `relay_resume`, which
pigeon's own description already says in a comment.

## The two generators compared

| | pigeon protogen | sqlpipe machgen |
|---|---|---|
| Generator source | 8,759 lines (core 1,403; machine backends 5,204; wire backends 2,152) | 2,152 lines |
| Descriptions | 1,819 lines, 3 protocols, 8 actors | 1,595 lines, 4 machines |
| Languages | Go, C, Kotlin, Swift, TypeScript (dead) | C++ |
| Several actors and messages | yes | no: one machine per file |
| Guards | named; raw TLA+ text in the model, a hand-written callback in every language | one expression language, printed into every target |
| Updates | generated only for constants and `x + 1`; anything else is "set by action", by hand | all generated |
| Sends | in the model only; the generated code does not send | commands, carried out by the executor |
| What the code is | a table with callback slots | a pure function: state, variables, event, facts in; state, variables, commands out |
| Every case handled | not checked | checked: an event that can fall through is an error |
| Model | whole system, with liveness, fairness, an adversary, symbolic cryptography | each machine against any environment; the system (`Sync.tla`, 968 lines) is hand-written |
| Code against model | none | every step a test takes is recorded and checked by TLC |
| Seeded faults | 16 hand-written model mutants | 43 hand-listed mutants |
| Wire formats | one frame described (the relay greeting), five backends | none: 900 lines of C++ and 1,080 of Go by hand |
| Used in production | one C driver (158 lines) with no guards or actions registered | all four machines; it is how sqlpipe runs |

The line that decides the base: in pigeon, `LANOffered --offer_timeout-->
RelayBackoff` updates `backoff_level` to `Min(backoff_level + 1,
max_backoff_level)` in the model, and the generated Go does nothing unless
someone writes that callback. A test in pigeon
(`pathswitch_executor_fidelity_test.go`) asserts the shipped Go does not
use the generated PathSwitch machines. The real protocol logic is
hand-written twice (C: `session.c`, `session_handshake.c`, `pairing.c`;
Go: `session.go`, `lan.go`, `lan_upgrade.go`). protogen generates
plumbing around behaviour; machgen generates the behaviour.

The merged tool on this branch is 6,590 lines of Go: sqlpipe's 2,152
copied in, about 3,300 added for messages, versions, timers, the system
model, Go, standalone C++, wire, documentation and seeded faults, and
1,100 for the converter from pigeon's form and its comparison test.

So: machgen's meaning (pure step, one expression language, every case
handled, steps checked against the model) with protogen's reach (several
actors, messages, the system model, more languages, wire formats). The
home is pigeon because the other languages, the wire work and the
protocols that need them are already there.

### What one description covers

| | Covered in the slice | How |
|---|---|---|
| States and transitions | yes | as machgen |
| Guards and effects | yes | expressions; effects with outcomes; facts the executor supplies |
| Messages | yes | `messages:` with sender, receiver, fields; a receipt is an event, `sends:` on a transition |
| Wire format | fixed-width fields only | tag byte, version byte, little-endian fields |
| Versions and fallback | yes | `versions: {current, base}`; `since:` on a message or field; a model assertion that nothing is sent below its version |
| Timers | yes | `timers:`, `start:`, `cancel:`; the armed flag, the commands and the "fired while not armed" case are generated |
| Loss and repetition | yes | `network: {lose, duplicate, capacity}` in the system model; reordering always |
| Reconnect, world events | yes | `environment:` entries with a condition, a budget, and whether the system is owed one |
| Properties | invariants, step properties, "quiet means converged", `settles` with `within`, `unreachable` | per machine and for the system |

Not covered, and it matters for pigeon: leads-to between arbitrary
conditions, symbolic cryptography (pairing's handshake hash and codes),
updates that copy message contents into records, an adversary's actions,
ordered channels, superstates (the converter flattens them), variable-length
wire fields. Not covered by design: what a command does to data.
sqlpipe's `Sync.tla` keeps about 510 lines on that, and a dropped command
is a fault no generated model sees.

## Artefacts, and the hand-written work each replaces

Measured in the two repos today. "Replaces" means the hand-written file
goes away or shrinks by that much once the artefact is in use; nothing
has been deleted on this branch.

| Artefact | sqlpipe | pigeon |
|---|---|---|
| Implementation per language | nothing new in C++ (2,757 lines already generated). A Go step function is new. | The path-switching logic written twice by hand: `lan.go` + `lan_upgrade.go` (680 lines of Go) and its C twin. Not measured how much of `session.c` (1,212) and `pairing.c` (1,104) is step logic. Also protogen's machine backends: 5,204 lines of generator. |
| Wire codec and examples | `protocol.cpp` (653) + message structs (243) + the Go copy (1,080) + its tests and corpus (760) = 2,736, once variable-length fields exist. Not before. | 2,152 lines of wire backends for one frame |
| System model | about 200 of `Sync.tla`'s 968 lines (the environment), and its 636 lines of cfg | `PathSwitch.tla` (401, generated by protogen today); not pairing or session |
| Seeded faults | the 43 hand-listed mutants and the 608 lines of script that apply them | 16 hand-written mutants, two forked models (761 lines), `ci-run-tlc.sh` (153) |
| Random and recorded-run tests | part of 838 + 210 lines of random harness. The slice records single steps, not whole runs: not replaced yet. | none exist to replace; it would be new |
| Documentation | about 360 lines restating the protocol in README, AGENTS.md and a lens | `formal-state-machines.md` (569) |

## Is it worth finishing

Yes, for three users, in this order.

**sqlpipe, now.** It loses nothing (byte-identical) and T155 gets, for
the cost of writing its round as a protocol description: a system model
instead of about 100 more hand-written lines in `Sync.tla`, wire examples
at versions 9 and 10 in C++ and Go, and seeded faults without a hand
list. My estimate for T155's hand-written share of those is 600 to 800
lines; that is an estimate, not a measurement. In tokens, at about 12 a
line, 7,000 to 10,000 written once, and the same again each time the
protocol changes, since the generated parts follow the description.

**The devices, next, and this is the larger prize.** The estate sweep
found machines written twice, in Java for the Fold and Swift for the
iPad: BundleFollow (299 / 300 lines, already pure), DeviceSync (413 /
377), DirectVoice's retry table (401 / 800), HostedSpeech and
HostedRecognition (588 / 471). That is about 3,650 lines, half of it a
second copy that can drift from the first. It needs Kotlin or Java and
Swift printers: about 800 lines each on the pattern of `gogen.go`, with
the conformance run proving them against the Go and C++ ones for free.

**pigeon's own protocols, last.** PathSwitch converts whole. Pairing and
session keep their protogen models for what the new models cannot say
(cryptography, leads-to). The gain there is running the generated step in
production instead of a hand copy, and deleting 5,204 lines of backend
that generate tables nobody runs.

Other code of this shape, by size (hand-written lines; not all of it is
separable step logic): spyder's standing, device and health code (4,500,
47 of 89 commits there are fault fixes), jevons' pad session in Java and
Swift (1,779 / 1,640), `voice.luau` (3,514), `idle_nudge.go` (2,161), the
send queue (1,387), `convomux.go` (1,525), `voice_fsm.go` (477, pure),
MCP reconnect (394), mnemo auto-apply (306), slacker's socket (245),
pairing in Luau and Go (591), live location in four places. Roughly
40,000 lines; if a third is step logic, that is 13,000 lines that would
become about 4,000 lines of description. Payments have no code yet; they
have exactly this shape (retries, repeats, a ledger that must settle),
and would be the first protocol designed in it rather than moved to it.

Against the 50 million: this does not get there by volume. A protocol
description yields about seven generated lines for one written. What it
changes is which lines need reading. If the merge were not worth it, the
thing worth keeping would be the conformance run alone (same random
steps in every language, checked against the model), bolted onto
protogen; that is the part that lets nobody read the output.

## Costs and limits seen

- The seeded-fault run is the slow part: 4 minutes for 58 faults on
  three cores, against about a minute for everything else on three
  protocols. My first version took 8 minutes and caught 40 of 78; adding
  `settles` and the every-transition check, and running the cheap models
  first, got it here. It should run only the faults in transitions that
  changed.
- The 10 survivors, all looked at. Eight are in the fall back and the
  retry: updates that set what is already set, a retry that reuses its
  round number, and a fall back that forgets to ask again, which the
  retry timer then does for it. No property says "asks at once", so the
  models are right to pass them. One drops a guard that only matters
  against an answerer older than the base version, which the system does
  not contain. One makes a schema change do nothing: no property says a
  change must be seen. That last is a gap in the description's
  properties, not in the generator.
- What a command or effect does is outside every generated model, so a
  dropped `emits:` is not seeded: nothing here would catch it.
- `settles` needs a timer that waits long enough to mean a loss
  ("patient"). With impatient timers the round can retry for ever; that
  is true of the protocol, not of the model. `within` is there because
  TLC's size bound otherwise hides a system that never stops.
- The converted system models are not pigeon's: no adversary, no
  cryptography, unordered channels. The converted machines are the same;
  the models are thinner.
- The converter turns guards that read another actor's variable into
  facts the executor supplies. That is what pigeon's executors do today,
  but it is less than the old model said.
- The copied machgen had one fault class the new uses exposed: an empty
  TLA+ record for a machine with no effects, no facts or no budgets.
  Fixed in one helper, in all five places; sqlpipe's output is
  unaffected.
- Two new words in the notation beyond messages, versions, timers and
  the system: `unreachable` on a transition and `settles` (with
  `within`) on a system property. Each replaces a comment that nothing
  checked.

## Build order

1. **sqlpipe builds with this tool** (first shippable step). sqlpipe's
   `tools/machgen` becomes a call into this package; gate: outputs
   byte-identical, which holds today. Needs pigeon's `machgen/` merged and
   reachable from sqlpipe's tool module.
2. **T155 as a protocol description.** Master and replica in one file
   with their messages; `system:` replaces the environment part of
   `Sync.tla`; the seeded-fault run replaces the hand list for these
   machines. Needs variable-length wire fields before the codec can
   replace `protocol.cpp`.
3. **Recorded whole runs.** A generated random run of the whole system
   through the codecs, in each language, recorded and checked against the
   system model. This is the missing artefact from the list.
4. **Kotlin or Java and Swift printers**, then BundleFollow and
   DeviceSync on both devices from one description each.
5. **pigeon PathSwitch in production** from the generated step (Go and
   C), then delete protogen's machine backends for it.
6. **What pigeon's models still need**: leads-to, ordered channels,
   message contents. Symbolic cryptography stays with protogen and
   ProVerif.

## Open decisions

1. **Home.** Recommend the package `machgen/` in pigeon's module, not a
   nested module and not a new repo, until a third repo uses it. Then a
   repo of its own.
2. **How sqlpipe reaches it.** Recommend sqlpipe's tool module requires
   pigeon at a pinned commit. The alternative, a copied tree, is the
   duplication this work removes.
3. **protogen's future.** Recommend keeping it for pairing and session
   until their models can be said in the new form; no new protocol starts
   in it.
4. **Surviving faults.** Recommend a committed list of accepted survivors
   with a reason each, and a gate that fails on a new one. Not built.
5. **Timers in the model.** Recommend both, as built: impatient for
   safety, patient for `settles`.
6. **The repeated-refusal question** for sqlpipe's `replica.yaml`, above:
   recommend the T155 worker answers it before the wire version is fixed.

## Using it

    go run ./cmd/machgen gen --spec machgen/examples/rounds.yaml \
        --out machgen/examples/rounds/gen \
        --go-import github.com/marcelocantos/pigeon/machgen/examples/rounds/gen/go/rounds
    go run ./cmd/machgen gen ... --check          # stale gate
    go run ./cmd/machgen models --spec machgen/examples/rounds.yaml --jar formal/tla2tools.jar
    go run ./cmd/machgen mutants --spec machgen/examples/rounds.yaml --jar formal/tla2tools.jar
    go run ./cmd/machgen convert-pigeon --in protocol/pathswitch.yaml --out machgen/examples/pathswitch.yaml
    go run ./cmd/machgen --root ../sqlpipe --check  # sqlpipe's machines, as its own tool writes them
    machgen/examples/check.sh                      # all of the above (about 6 minutes; `quick` for 1)
