# machgen: one description of a protocol, everything else generated

Status: design with a working slice, on branch `machgen-merge`. Nothing
here is wired into pigeon's build or gates yet.

## What works

The 372 lines in `examples/rounds.yaml` describe an example of sqlpipe
T155. The asker names the schema version its rows need, waits for the
definition after a refusal, and retries after loss or reconnect. The
answerer can refuse a newer protocol. This is a provisional fixed-width
protocol. The deployed sqlpipe framing, noncontiguous versions and
variable-length fields remain outside this example.

The example produces 3,261 lines including configuration and ownership
metadata. The frozen peer and integration checks add 161 hand-written lines.
The reviewed survivor list has nine entries.

| Output | Lines |
|---|---:|
| C++20 header | 814 |
| Go package | 926 |
| TLA+ modules and configurations | 607 |
| C++ and Go conformance executables | 725 |
| Wire examples | 9 |
| Protocol page | 158 |
| Ownership manifest | 22 |

## Contract for new protocols

* Use a separate explicit `--out` directory per protocol. Regeneration
  adopts identical files, refuses conflicting files and removes only
  obsolete files matching the last manifest. Check mode ignores unrelated
  files. Move a modified output aside before regenerating.
* Use one value per constant, e.g. `limit: {value: 5}`. The legacy
  sqlpipe entry point preserves its own bindings and checks its version
  constants against the public header.
* `int` is signed 32-bit, `seq` signed 64-bit, `round` unsigned 64-bit.
  `u8`, `u16` and `u32` are unsigned. Addition and subtraction saturate
  at both endpoints. Use a fresh supplier for a unique id. Wire widths
  must match the logical type. Explicitly supply all send fields, even
  fields omitted at earlier versions. Use zero or false for a default.
* An extern returns one value per step, fetched lazily on first use.
  Updates read pre-step variables. In a send, `next.x` reads the result.
  Commands declare argument types, e.g. `args: {value: u32, note: text}`.
  Text and error codes are literals. Numeric and Boolean arguments are
  expressions. A log carries a level and text. Text cannot contain NUL.
* Wire versions occupy one byte in a contiguous interval. The stable
  envelope holds tag then version. Check `NewerOffer` / `newer_offer`
  before decoding a request, and refuse a newer offer without reading
  its body. Unknown versions still fail normal decoding. The receive
  adapter supplies `has_x` alongside each field. Absent fields read as
  zero. Supply any external guard facts separately. A refused delivery
  consumes that copy of the message and leaves the machine unchanged.
* Keep one generated Timer per timer in the serial executor. On an arm
  command, save the new token in the callback. Cancel on disarm. Deliver
  the firing event only if Fire accepts that token. The model assumes
  this filtering. Calling the step function directly bypasses it.

## What the checks establish

1. The committed examples match a fresh generation. A separately built
   C++ answerer from `examples/interop/v9.yaml` refuses a Go version 10
   request and answers the version 9 retry. The test checks exact bytes,
   presence and the final Live state.
2. Each conformance executable takes 20,000 samples per machine, starting
   with generated initial values. The two outputs agree on 20,767 distinct
   rounds records. The programs pass sends through the codecs and adapters.
   TLC compares recorded steps including command arguments, logs and ordered
   effects. Extern call order is compared between executables. These are
   sampled individual steps. The model does not check executor side effects.
3. TLC explored 128 asker states, 6 answerer states, 242,871 system states
   and 41,602 patient-timer states. The seven-round result applies inside
   the generated page's bounds. In particular, histories with four
   in-flight requests are outside the model. TLC cannot exercise the full
   unsigned 32-bit or 64-bit ranges. Executable tests cover selected edges.
4. Five printer faults must fail for their expected reasons. A compile
   error fails the check. Description mutations must match the reviewed
   list in `examples/rounds.survivors`. Missing or new survivors fail.
5. The sqlpipe check runs vet and the original check invocation with
   `GOWORK=off` in a disposable copy of its tool module. A local replace
   selects this checkout. Standalone C++, Go and TLC also agree on all
   four sqlpipe machines. The legacy emitted C++ and models remain unchanged.
6. Pigeon comparisons cover bounded successful steps on the converted
   inventory. They supply missing updates from the original specification.
   For example, on offer_timeout in LANOffered, the old executable leaves
   backoff_level at zero and invokes no action. The comparison changes
   that result to one before comparing. The degraded timeout has the
   same issue. Initial values, action failures, send destinations and
   payloads are outside the comparison. Conversion can shrink its own
   inventory. Pairing drops six variables and five properties. Session
   is tested only through generation.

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
max_backoff_level)` in the model, and the generated Go leaves that value unchanged. A test in pigeon
(`pathswitch_executor_fidelity_test.go`) asserts the shipped Go does not
use the generated PathSwitch machines. The real protocol logic is
hand-written twice (C: `session.c`, `session_handshake.c`, `pairing.c`;
Go: `session.go`, `lan.go`, `lan_upgrade.go`). protogen generates
plumbing around behaviour; machgen generates the behaviour.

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
Swift printers, conformance executables and device integration.

**pigeon's own protocols, last.** PathSwitch retains ten invariants. Pairing and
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

Against the 50 million: this does not get there by volume. The rounds
description yields about nine generated lines for one written. What it
changes is which lines need reading. If the merge were not worth it, the
thing worth keeping would be the conformance run alone (same random
steps in every language, checked against the model), bolted onto
protogen; that is the part that lets nobody read the output.

## Costs and limits seen

- Mutation checking is last. Each variant can start four independent
  model checks, including network exploration and temporal checking.
  The suite runs two single-worker JVMs concurrently and stops at the
  first rejection per variant. The 58 variants and the original took
  312 seconds together on the development Mac. The remaining checks
  took 68 seconds.
- Of nine accepted survivors, six leave an already true flag or Asking
  state unchanged. Two omit a fresh round id (`retry_round` and
  `unsupported_fall_back` do not take a new round from `fresh_round()`).
  One removes a fallback guard that matters only below the supported
  version range. Dropping the immediate fallback request is caught by
  the settling model.
  The two round survivors are not a missing property. The machine models
  give the supplier any value, so no property of one machine can tell
  "takes `fresh_round()`" from "ignores it": the correct machine may be
  handed the round it already has. The system model's supplier is
  `round + 1`, but nothing the protocol states depends on distinct ids:
  an answer to a reused round carries the same schema version, because the
  answerer refuses a request whose version is not its own. A check would
  need the identity of the request an answer belongs to, which a
  property cannot see (it reads machine variables and `quiet`), or a
  counter kept in the shipped machine only for the check. Freshness is
  therefore the supplier's contract, and a machine that forgets to take
  a new round is a fault no check here finds. The tenth survivor, a schema change that
  did nothing, was caught by `a_schema_change_moves_the_version`.
- What a command or effect does is outside every generated model, so a
  dropped `emits:` is not seeded: nothing here would catch it.
- `settles` needs a timer that waits long enough to mean a loss
  ("patient"). With impatient timers the round can retry for ever; that
  is true of the protocol, not of the model. `within` is there because
  TLC's size bound otherwise hides a system that never stops.
- The converted system models are not pigeon's: no adversary, no
  cryptography, unordered channels. Successful-step comparison has the limits listed above.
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
4. **Timers in the model.** Recommend both, as built: impatient for
   safety, patient for `settles`.
5. **The repeated-refusal question** for sqlpipe's `replica.yaml`, above:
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
    SQLPIPE_ROOT=/path/to/sqlpipe machgen/examples/check.sh consumer
    SQLPIPE_ROOT=/path/to/sqlpipe machgen/examples/check.sh sqlpipe
    SQLPIPE_ROOT=/path/to/sqlpipe machgen/examples/check.sh

The consumer-only check needs Go and a sqlpipe checkout. To switch the
real tool once the pigeon commit is published, keep the module in
`tools/machgen`. Replace its five Go sources with
`machgen/examples/consumer/main.go.txt` installed as `main.go`. From
that module, set `PIGEON_COMMIT` to the reachable revision and run

    export GOWORK=off
    go mod edit -go=1.26.0
    go get github.com/marcelocantos/pigeon/machgen@"$PIGEON_COMMIT"
    go mod tidy
    go vet ./...
    go run . --root ../.. --check

Keep the existing sqlpipe executor and model gates. Commit the tool
and its module files without any local replace directive.

For model checks set TLA2TOOLS to an absolute jar path if it is outside the usual locations.
Use `quick` for the examples without sqlpipe or mutations. The full run
requires sqlpipe and runs the expensive mutation check once at the end.
