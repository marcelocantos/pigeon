# SDK and credential-store review (2026-12-10)

Second pass on 🎯T97.10, limited to the Swift, Kotlin and TypeScript wrappers and where they keep secrets. The C core, the relay and the protocol models were not re-reviewed. Findings below are new. The November audit's H1–H7 and M1–M12 are not repeated: the Kotlin close-during-recv guard (M8) and the owner-only file create (M11) still match the code that is there now.

Reviewer: Grok 4.7, on a checkout the reviewer did not write. No product source was changed. No device was available, and nothing was sent to a deployed relay. The web interop suite starts its own local fixture; that is the suite, not a deployed service.

## Summary

Three defects are worth fixing before the wrappers are treated as carrying the protections the docs describe.

On macOS, `KeychainCredentialStore` asks for `kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly` and the login keychain stores the item without that attribute. The static private key and the pairing secret therefore live in the login keychain, which Time Machine and a copied `login.keychain-db` take with them. The data-protection keychain, which is what makes `ThisDeviceOnly` real on macOS, is not requested, and requesting it from this unsigned process returns `errSecMissingEntitlement` (-34018).

`PigeonSession.close` and a blocked `PigeonStream.recv` or `PigeonDatagram.recv` share one `BigStackWorker`. Close cannot start until the receive returns. After the QUIC handshake the transport's read deadline is cleared, and the local idle timeout is left at 0, so a peer that advertises `max_idle_timeout = 0` and then stops sending leaves `close()` queued forever. `PigeonListener.close` closes only the register connection, so a parked `accept()` has no cancel either. `PigeonStream.reset()` is off the worker and can unblock a stream receive; session close and datagram receive have no such path. Kotlin already shuts the transport down from the closer's thread (M8).

`copyIn` and `stringIn` write through the pointer `_malloc` returns. On failure that pointer is 0, which is a live address in the WASM module. `Identity.load` of a private-key blob then throws, and `pw_wipe_free(0)` returns without wiping, so the blob stays at the start of linear memory in the process-wide module.

File stores in Swift and Kotlin create the secret file owner-only before any secret byte and replace it by rename. That part of M11 holds. Android Keystore sealing matches its class comment and has still never run on a device. Verification of the relay certificate is on by default in all three SDKs, and the public pairing APIs return a stored record only after both verdicts. The deprecated Swift `PigeonConn` is documented as unencrypted and was left out of scope.

## Findings

### Medium

#### M1. macOS Keychain drops AfterFirstUnlockThisDeviceOnly

Adversary: someone who obtains a copy of the login keychain (`~/Library/Keychains/login.keychain-db`, including a Time Machine backup) and the user's login password.

Impact: the long-term static private key and the pairing-artifact JSON are generic-password items in the login keychain. The accessibility class the store sets is not stored, so the "never migrated to another device" claim does not hold on macOS. A Mac whose login password is known can open the copied keychain. iCloud keychain sync was not shown: `kSecAttrSynchronizable` is unset and the returned attributes do not list it.

Grade: Reproduced.

`Sources/PigeonCore/CredentialStore.swift` sets the class and does not opt into the data-protection keychain:

```102:114:Sources/PigeonCore/CredentialStore.swift
    private func put(_ data: Data, account: String) throws {
        try remove(account: account)
        let attributes: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: account,
            kSecValueData as String: data,
            kSecAttrAccessible as String: kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly,
        ]
        let status = SecItemAdd(attributes as CFDictionary, nil)
```

The class comment and `STABILITY.md` describe that attribute as what is stored:

```57:60:Sources/PigeonCore/CredentialStore.swift
/// Reference Keychain-backed credential store for iOS / macOS. Stores the
/// artifact's canonical JSON and the identity's secret as two
/// `kSecClassGenericPassword` items under one service, accessible after
/// first unlock and never migrated to another device.
```

```1084:1085:STABILITY.md
// Two kSecClassGenericPassword items (AfterFirstUnlockThisDeviceOnly).
public final class KeychainCredentialStore: CredentialStore {
```

`put` deletes the previous item before `SecItemAdd`. A crash in between drops the credential. That is availability, secondary to the attribute drop.

Reproduction (exits 1; deletes its own item before exiting):

```
swift docs/audit/regression-2026-12/keychain-accessible.swift
```

Run on this Mac, 2026-12-10, exit 1:

```
SecItemAdd without kSecUseDataProtectionKeychain: 0
SecItemCopyMatching attributes: 0
  acct = pigeon-identity
  class = genp
  svce = pigeon-audit-sdk-20122113-682E-4359-81DE-A608E7176248
SecItemAdd with kSecUseDataProtectionKeychain: -34018
FAIL: item is missing cku (kSecAttrAccessible=absent)
```

`cku` is `kSecAttrAccessible`. The attribute dictionary the script adds is the store's dictionary. A second add with `kSecUseDataProtectionKeychain = true` returns -34018 (`errSecMissingEntitlement`) from this unsigned `swift` process. A signed Mac app needs the keychain-access-groups entitlement before that flag succeeds. iOS was not run: the data-protection keychain is the only keychain there, so the same flag is the wrong fix to apply blindly, and the class may already stick. Confirm on an iOS device.

No package test reads back `kSecAttrAccessible`.

Suggested fix: on macOS, pass `kSecUseDataProtectionKeychain` and fail the save if `SecItemAdd` returns an entitlement error, so a missing entitlement is not a silent login-keychain fallback. Keep the accessibility class. State in the class comment that an unentitled Mac process cannot honour `ThisDeviceOnly`. Add a test that queries the stored attribute and deletes the item.

#### M2. Swift close cannot preempt a blocked post-handshake read

Adversary: a peer or relay that completes the handshake and then stops sending. Advertising `max_idle_timeout = 0` makes the wait unbounded. A peer that advertises a normal idle timeout still holds `close()` until that timeout, because close is queued behind the read rather than aborting it.

Impact: `PigeonSession.close()` does not return, and the session, its worker thread and the QUIC connection stay up. The application cannot tear the session down. `PigeonListener.accept()` has the same parked read, and `PigeonListener.close()` does not close that connection, so one accept loop never resumes. Section 18 treats a relay that delays traffic as out of scope when the implementation turns the stall into an error. Here the local close never runs, so the stall does not become an error. That is worse than the non-goal, and it is in scope under `SECURITY.md` ("worse than section 18 describes").

Grade: Reproduced for the scheduling. The "no deadline after the handshake" half is Read (no live QUIC peer was driven; the C loopback never blocks, so the package tests cannot show it).

`close` and `recv` both wait on the single worker. The worker runs one job to completion:

```290:292:Sources/Pigeon/Session.swift
    public func close() async throws {
        let rc = await worker.run { pigeon_session_close(self.sessionPtr) }
        if rc != PIGEON_OK { throw PigeonSessionError.close(rc) }
```

```387:392:Sources/Pigeon/Session.swift
    public func recv() async throws -> Data {
        let result: Result<Data, PigeonSessionError> = await worker.run {
            let cap = Int(PIGEON_MAX_MSG)
            let buf = UnsafeMutablePointer<UInt8>.allocate(capacity: cap)
            defer { buf.deallocate() }
            let n = pigeon_stream_recv(self.ptr, buf, cap)
```

`PigeonDatagram.recv` uses the same `worker.run` around `pigeon_datagram_recv` (`Session.swift` 488–492). `PigeonStream.reset` and `PigeonStream.close` do not: they call `pigeon_stream_reset` and `pigeon_stream_close_write` on the caller (`Session.swift` 426–434). Reset can therefore fail a parked stream read. Session close and a datagram read cannot.

The worker queues the next job until the current one returns:

```72:81:Sources/PigeonCore/BigStackWorker.swift
    public func run<T>(_ body: @escaping () -> T) async -> T {
        await withCheckedContinuation { (cont: CheckedContinuation<T, Never>) in
            lock.lock()
            queue.append { [body] in
                let v = body()
                cont.resume(returning: v)
            }
            lock.unlock()
            semaphore.signal()
        }
    }
```

After bring-up the transport clears the read deadline:

```1912:1912:c/src/ngtcp2_transport.c
    t->read_deadline_ns = 0;
```

A zero deadline is not a timeout. `slot_read_n` waits until the connection is closed, broken, or reset:

```702:704:c/src/ngtcp2_transport.c
static bool deadline_passed(const pigeon_ngtcp2_transport *t)
{
    return t->read_deadline_ns != 0 && now_ns() >= t->read_deadline_ns;
```

```862:863:c/src/ngtcp2_transport.c
        if (deadline_passed(t)) { rv = PIGEON_TRANSPORT_TIMEOUT; break; }
        if (pump(t, t->read_deadline_ns) != 0) { rv = -1; break; }
```

The local transport parameters are the ngtcp2 default (`memset` to 0) plus the stream and datagram fields set in `init_quic`. `max_idle_timeout` is never assigned (`c/src/ngtcp2_transport.c` 1424–1435, `c/vendor/github.com/ngtcp2/ngtcp2/lib/ngtcp2_transport_params.c` 48–58). ngtcp2 then keeps the local value when the peer's idle timeout is 0, and a 0 timeout means no expiry:

```13975:13987:c/vendor/github.com/ngtcp2/ngtcp2/lib/ngtcp2_conn.c
  if (!conn_is_tls_handshake_completed(conn) ||
      conn->remote.transport_params->max_idle_timeout == 0 ||
      (conn->local.transport_params.max_idle_timeout &&
       conn->local.transport_params.max_idle_timeout <
         conn->remote.transport_params->max_idle_timeout)) {
    idle_timeout = conn->local.transport_params.max_idle_timeout;
  } else {
    idle_timeout = conn->remote.transport_params->max_idle_timeout;
  }

  if (idle_timeout == 0) {
    return UINT64_MAX;
  }
```

The C `pigeon_ngtcp2_transport_close` can run beside a blocked read: `pump` drops `io_mu` while polling and rechecks `t->closed`. The wrapper never reaches that close, because the call is stuck in the worker queue. Kotlin does the shutdown on the closer's thread (`Session.kt` 126–132, `Stream.close` resets when a call is in flight, lines 235–242). That is the M8 shape and it was not re-opened.

`PigeonListener.accept` parks `pigeon_session_accept` on a worker created for that call (`Listener.swift` 83–91). `close` only closes the register control connection:

```127:130:Sources/Pigeon/Listener.swift
    /// Deregister: close the control connection. Sessions already
    /// accepted are unaffected.
    public func close() {
        control.close()
```

The listen transport is a local of the accept job. Nothing outside that job can close it. This half is Read.

`PigeonPairing.confirm` also blocks on the worker, and `close()` / the post-confirm `closeTransport()` run on the caller (`Pairing.swift` 236, 250–251), so pairing is not this bug.

Reproduction of the scheduling (the assertion fails; exit non-zero). The reviewer's out-of-tree package was replaced on 2026-12-11 by the package test `RelayE2ETests.testCloseDoesNotWaitBehindABlockedRecv` (🎯T97.13), which fails with `close` and the receives on one worker:

```
swift test --filter RelayE2ETests/testCloseDoesNotWaitBehindABlockedRecv
```

```
XCTAssertTrue failed - close stayed queued behind the blocked worker job
Test Case '-[CloseBehindRecvTests.CloseBehindRecvTests testCloseStartsWhileAJobIsBlocked]' failed (2.201 seconds)
```

The blocked job is a `DispatchSemaphore.wait` on the real `BigStackWorker`, standing in for `pigeon_stream_recv`. A QUIC-level hang was not executed.

Suggested fix: run the transport shutdown from the thread that called `close`, the way Kotlin calls `connection.shutdown()` and `streamReset` while a receive is still inside `ref.use`. Then queue `pigeon_session_close` only once the read has returned, or stop holding the worker across a blocking read. `PigeonListener.close` needs a handle to the listen transport of the accept that is in flight. Set a non-zero local `max_idle_timeout` so a peer that advertises 0 cannot disable idle expiry.

#### M3. WASM malloc failure writes the caller's secret at address 0 and leaves it there

Adversary: none required. The precondition is `_malloc` returning 0 (the module is out of memory). A script that can already reach the module can also force the stub; a same-origin script is the section 18 endpoint case and is not the interesting part. The interesting part is that a failed `Identity.load` of a key the application just read from storage plants that key at a stable address in the shared module and corrupts the start of linear memory for every later call.

Impact: `loadCore` caches one module. After the throw, `HEAPU8` at offset 0 still holds the 36-byte identity blob (magic, version, 32-byte private key). `pw_wipe_free` does not clear it. The same helpers copy pairing-token text (`stringIn`, the token carries the psk) and inbound frames (`CoreConn.pushFrame`).

Grade: Reproduced.

```177:191:web/src/core.ts
function copyIn(m: CoreModule, data: Uint8Array): number {
  const p = m._malloc(Math.max(data.length, 1));
  m.HEAPU8.set(data, p);
  return p;
}

function stringIn(m: CoreModule, s: string): number {
  const n = m.lengthBytesUTF8(s) + 1;
  const p = m._malloc(n);
  m.stringToUTF8(s, p, n);
  return p;
}
```

`Identity.load` copies first, then asks the core to parse, then wipes:

```239:248:web/src/core.ts
  static async load(blob: Uint8Array): Promise<Identity> {
    const m = await loadCore();
    const b = copyIn(m, blob);
    try {
      const p = m._pw_identity_load(b, blob.length);
      if (!p) throw new PigeonError(Status.MALFORMED, "identity load");
      return new Identity(m, p);
    } finally {
      m._pw_wipe_free(b, blob.length);
    }
  }
```

The core treats pointer 0 as "no buffer" and never reads it. The wipe treats pointer 0 as "nothing to free":

```80:82:web/wasm/pigeon_wasm.c
PW_EXPORT pw_identity *pw_identity_load(const uint8_t *blob, size_t len)
{
    if (!blob || len != PW_IDENTITY_BLOB_LEN) return NULL;
```

```727:733:web/wasm/pigeon_wasm.c
// Wipes len bytes at p and frees it.
PW_EXPORT void pw_wipe_free(void *p, size_t len)
{
    if (!p) return;
    sodium_memzero(p, len);
    free(p);
}
```

`Identity.export` is safer on this one path: it mallocs, and `pw_identity_export` returns an error when `out` is null before it writes (`pigeon_wasm.c` 93–95). The JS side has already decided to write in `copyIn` / `stringIn`.

Reproduction (exits 1):

```
cd web && npx tsx --test ../docs/audit/regression-2026-12/wasm-malloc0.test.ts
```

```
AssertionError: identity blob still at WASM address 0 after a failed load: 50474902a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5
```

`50474902` is `PGI` plus version `0x02`. The test restores those bytes and `_malloc` after the assertion so the shared module is not left corrupted. The suite's own `npm test` does not include this file.

Suggested fix: if `_malloc` returns 0, throw before any `HEAPU8.set` or `stringToUTF8`. Apply that in `copyIn`, `stringIn`, and the other bare `_malloc` calls (`withErr`, `recordInfo`, `export`). `pw_wipe_free` cannot repair a write that already happened at address 0.

### Low

#### L1. Kotlin Identity keeps the private key for the life of the object, with no wipe

Adversary: a heap dump, or another component in the same process that can read a live `ByteArray`.

Impact: Swift zeroes the heap key pair in `deinit` (`Identity.swift` 105–107) and the WASM wrapper zeroes it in `dispose` / `pw_identity_free`. The Kotlin object holds the 32-byte key until the garbage collector reclaims the array, and nothing zeroes it. `exportPrivateKey` and `privateKeyBytes` return copies and document that the caller wipes the copy; the object's own array stays. `toString` is `Identity(instanceID)` and does not print the key.

Grade: Read.

```17:17:android/pigeon/src/main/kotlin/com/marcelocantos/pigeon/crypto/Identity.kt
class Identity private constructor(private val privateKey: ByteArray) {
```

```36:36:android/pigeon/src/main/kotlin/com/marcelocantos/pigeon/crypto/Identity.kt
    override fun toString(): String = "Identity($instanceID)"
```

There is no `close`, `AutoCloseable`, or `Cleaner`. A device was not required to see this; a heap dump would show the residue and was not taken.

Suggested fix: implement `AutoCloseable`, wipe `privateKey` in `close`, and have `CredentialStore.saveIdentity` / session setup use a copy that they already wipe. Callers that generate an identity and then only need it inside the store should close it.

#### L2. STABILITY.md says web keys never leave WASM memory

Adversary: a script in the page, which section 18 already treats as endpoint compromise. The defect is the false sentence, which tells an integrator the key is not in JavaScript.

Impact: `Identity.export()` and `PairingCeremony.confirm()` return the private key and the pairing record as `Uint8Array`. The public class comment in `core.ts` says the blob holds the private key. The stability paragraph says the opposite, one screen above the signature that admits it.

Grade: Read.

```1451:1452:STABILITY.md
the core queued. Keys never leave WASM memory; TypeScript holds opaque
handles. The client is the initiator only (it scans QR codes and connects
```

```214:217:web/src/core.ts
 * A device's long-term X25519 static key (docs/protocol-v2.md section
 * 3), held inside WASM memory. Persist it with export() and restore it
 * with load(); the blob holds the private key, so store it where the
 * platform protects secrets (e.g. IndexedDB under the origin).
```

`web/src/index.ts` exports `Identity`, `pair`, `connect`, `PairingCeremony`, `Session`. It does not export `CorePairing` or `copyIn`. The record still crosses into JavaScript on `confirm()`.

Suggested fix: delete the "never leave" sentence. Say the core holds the key, and `export()` / `confirm()` hand the persistence blobs to the caller, who has to protect them. IndexedDB under the origin is readable by any script from that origin; say that next to the example.

`README.md` calls PigeonCore "pure Swift, no key handling" (`README.md` 155–157) while `KeychainCredentialStore` and `FileCredentialStore` persist the identity secret. That sentence means "no cryptography", and the stores do hold the key bytes. Worth a wording fix in the same pass; it is the same kind of overclaim, smaller because the store docs say what they store.

## Secrets at rest

| Store | What | Where | Protection | Backup | A crash mid-write | Test | Against the docs |
|---|---|---|---|---|---|---|---|
| Swift `KeychainCredentialStore` | Static private key (`StoredIdentity.secret`); artifact JSON, which holds the pairing secret | Two generic-password items, one service. Accounts default to `pigeon-identity` and `pigeon-pairing-artifact` | Requests `kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly`. Does not set `kSecUseDataProtectionKeychain` or `kSecAttrSynchronizable`. On this Mac the stored item has no accessibility attribute (M1) | Login keychain is included in Time Machine and in a copied `login.keychain-db`. Sync attribute absent. iOS not tested | `put` deletes the old item, then adds. A crash between them drops the credential. No partial file | No package test. `docs/audit/regression-2026-12/keychain-accessible.swift` exits 1 | Class comment and `STABILITY.md` 1084 say AfterFirstUnlockThisDeviceOnly and never migrated. macOS did not store the attribute |
| Swift `FileCredentialStore` | Same two values | `url` and `<name>.identity` beside it | `open(O_WRONLY\|O_CREAT\|O_EXCL\|O_CLOEXEC, 0600)`, `fsync`, `rename`. Directory is created `0700` only when it is created. No `NSURLIsExcludedFromBackupKey` | Included. The docs claim a 0600 file, which is what it is; they do not claim backup exclusion | Temp file is 0600 from the first byte. A kill after create and before `unlink` leaves that temp. `rename` replaces the destination in one step. Mode 0600 is not widened by umask | `Tests/PigeonTests/PairingArtifactTests.swift` `testFileCredentialStoreFilesAre0600AndReplaced` | `docs/pairing-lifecycle.md` 35 and `STABILITY.md` 1089–1090 match the mode. `README.md` 169 uses this store in the sample |
| Kotlin `FileCredentialStore` | Artifact JSON; raw 32-byte private key | `path` and `path + ".identity"` | When the posix view exists: temp file `OWNER_READ\|OWNER_WRITE` before the write, `force(true)`, atomic move. Otherwise `createTempFile` with the platform default. Directory `0700` only when it is created and posix exists. Class says not for Android | Included on a desktop. Not excluded by an attribute | Same as Swift on a posix JVM: leftover temp stays owner-only | `PairingArtifactTest.fileCredentialStoreFilesAreOwnerOnlyAndLeaveNoTemporaries` | `STABILITY.md` 1431–1432 matches the posix path |
| Kotlin `AndroidKeystoreCredentialStore` | Sealed artifact JSON; sealed private key | `Context.noBackupFilesDir/pigeon/<name>.pairing.sealed` and `<name>.identity.sealed`. Key alias `pigeon-credential-<name>` | AES-256-GCM inside AndroidKeyStore. `PURPOSE_ENCRYPT\|DECRYPT`, GCM, no padding, 256-bit, `setRandomizedEncryptionRequired(true)`. The key is not extractable. AAD `pigeon/credential/v1/<name>/<kind>`. No `setUserAuthenticationRequired`, no `setUnlockedDeviceRequired`. Files go through `writePrivateFile` | `noBackupFilesDir` is excluded from Auto Backup. The key does not leave the device with the file | Same writer as the file store. On Android the posix view is often absent, so the file mode is the app-private directory's, which was not measured | No test. The class comment says the JVM tests only compile it | `STABILITY.md` 1427–1430 matches the class, including "untested off-device". `SECURITY.md` has no Keystore claim |
| Web SDK | No store. `Identity.export()` is 36 bytes: `PGI`, version `0x02`, 32-byte private key. `confirm()` returns the pairing record | Wherever the caller puts the `Uint8Array` (the comment names IndexedDB) | None in the library. The bytes are an ordinary extractable array. WASM `HEAPU8` is readable by any script that can reach the module | Depends on the caller's store. An origin's IndexedDB is readable by that origin's scripts | Not applicable | `web/src/wasm.test.ts` checks the blob round-trips. Nothing checks storage protection | `STABILITY.md` 1451 says keys never leave WASM memory (L2). `core.ts` 214–217 says the blob holds the private key |

`SECURITY.md` does not mention Keychain attributes, file modes, or IndexedDB. The comparison above is against `STABILITY.md`, `README.md`, the store comments, and `docs/pairing-lifecycle.md`.

## Secrets in memory and in output

| Crossing | Copies | Wiped | In errors, `toString`, or logs |
|---|---|---|---|
| Swift identity heap `pigeon_keypair` | `stored()` copies the private key into `Data` (`Identity.swift` 140–141). `withStaticKey` points a stack `pigeon_noise_static_key` at the heap key for the duration of the closure | `deinit` calls `pigeon_secure_zero` on the heap key (`Identity.swift` 105–107). The `Data` from `stored()` is the caller's | `instanceID` and `publicKey` are public. Descriptions do not include the private key |
| Swift pairing confirm | Encodes the record into a stack array, copies `buf.prefix(len)` into `Data`, then `pigeon_secure_zero` on the array (`Pairing.swift` 229–234). A probe in this session (`swift` writing 32 `0xAB` bytes and wiping through `&buf`) saw the element storage go to zero, so this wipe hits the bytes | The array is wiped. The returned `Data` is the secret the caller stores | `PigeonPairingError` carries a status code. `code()` returns the 6-digit code, which is meant to be shown |
| Swift stream and datagram recv | C plaintext is copied into `Data`. The native buffer is `deallocate`d with no wipe (`Session.swift` 390–396 and 489–499) | Not wiped | The `Data` is the message. It is not interpolated into the error |
| Kotlin `Identity.privateKey` | `exportPrivateKey` / `privateKeyBytes` copy. `generate()` wipes the JNI combined buffer (`Identity.kt` 41–46). `pair` and `connectPaired` wipe their copies in `finally` | The object's array is not wiped (L1) | `toString` is the instance ID |
| Kotlin `PairingRecord` | `toBytes()` copies the encoded record, which holds the pairing secret | Callers of `pair` wipe the JNI buffer (`PairingInitiator.kt` 99). The record object keeps `encoded` | `toString` is role, peer instance ID and relay URL (`PairingArtifact.kt` 59). `hashCode` is `encoded.contentHashCode()`, so a hash of the secret exists if something logs the hash code |
| JNI boundary | `identity_from_jba` copies 32 bytes and `pigeon_secure_zero`s the native buffer. Send paths use `GetByteArrayElements` and `ReleaseByteArrayElements(..., JNI_ABORT)`. Recv paths `pigeon_secure_zero` the native plaintext buffer (`pigeon_jni.c` around 573–597 and 674–702) | Native scratch is wiped. The Java arrays are the ones L1 and the record object keep | Status exceptions carry a message and a code. Spot checks did not find key bytes in those strings |
| WASM identity | `export` mallocs, the core writes the blob, `copyOut` slices a JS array, `pw_wipe_free` wipes the WASM buffer. `load` is the inverse, and on malloc failure the wipe does not run (M3) | The WASM copy is wiped when the pointer is non-zero. The returned `Uint8Array` is the caller's secret | `PigeonError` is `what` plus a status name (`core.ts` 54–56). No key bytes |
| WASM token text | `CoreToken.decode` copies the token, which contains the psk, with `stringIn`, then `pw_wipe_free` (`core.ts` 404–413) | Wiped when malloc succeeds. Same hole as M3 when it returns 0 | The token string is the caller's input |
| WASM outbox | `drain` copies ciphertext out and `pw_conn_out_pop` frees it. Inbound `frames_free` wipes frame bytes; the outbox pop does not wipe ciphertext | Ciphertext residue in freed WASM heap. Plaintext of the application is copied to JS by `recv` because the application needs it | Not logged by the SDK |

## Native lifetimes

| Wrapper | Use after close | Double free | Close vs blocked receive | Callback after the owner is gone | Thread safety |
|---|---|---|---|---|---|
| Swift `PigeonSession` / `PigeonStream` / `PigeonDatagram` | `deinit` frees the C object. A worker closure captures `self`, so `deinit` cannot run during `recv`. `isAborted`, `peerInstanceID`, `name` read C from the caller; those fields are fixed after the handshake | `pigeon_session_free` / `pigeon_stream_free` run once, from `deinit` | M2. `reset()` is off the worker and can unblock a stream read. `session.close()` cannot | The session owns the transport and the identity (`transportAnchors`). The listener lookup is not retained by the session | One worker serialises C calls that go through it. `reset` / `close` on a stream, and `datagram(named:)`, run off the worker. `pigeon_session_get_datagram` only reads the channel table (`session.c` 880–892) |
| Swift `PigeonPairing` | `deinit` frees the pairing, then closes the transport | `pigeon_pairing_free` once | `close()` closes the transport off the worker, so it can unblock `confirm` | The identity is retained by the pairing object. The static-key struct is copied into the handshake; `userdata` points at the retained key pair | Handshake and verdicts run on the worker. `close` does not |
| Swift `PigeonListener` | `close` does not free the listener | Control `close` is idempotent in the C transport | M2, accept half. `close` does not touch the listen socket | `lookupTrampoline` uses `Unmanaged.passUnretained` on `LookupBox`. The accept closure captures the listener for the whole of `pigeon_session_accept`, and the handshake calls the lookup during the handshake (`session_handshake.c` stores it for that call). The returned session does not keep the listener | Each `accept` has its own worker |
| Swift `Ngtcp2Transport` | `close` and `deinit` both call `pigeon_ngtcp2_transport_close`, which returns immediately when `t->closed` is set (`ngtcp2_transport.c` 1968–1974) | C close is idempotent | C close waits for in-flight I/O users and sets `closed`, which `pump` observes. The Swift worker bug is what prevents the session from calling it | The convenience init copies a private key into a temporary key pair, passes it through init, then zeroes it. The proof runs during init | `closed` is an unsynchronised `Bool`. A call retains `self`, so `deinit` does not overlap an in-progress `close` |
| Swift `BigStackWorker` | `deinit` sets `stopping` and does not join. The thread exits after the current job and any job already queued | Not applicable | The queue is the M2 bug | The thread block holds `weak self` | The queue is under `NSLock`. Jobs are FIFO on one thread |
| Kotlin `NativeRef` | `close` sets `closed` and drops the owner reference. `use` after close throws. `free` runs on the last release | `close` returns false the second time. `free` runs once | `beforeRelease` runs on the closer while the owner reference is still held, which is how `Stream.close` resets and `Session.close` shuts the connection (M8, still in place) | A child holds a reference on the parent, taken in `init` and dropped after `free` | `refs` and `closed` are under `lock` |
| Kotlin `Session` / `Stream` / `Datagram` | `sessionClose` is best-effort inside `ref.close`. Children are closed first | `NativeRef` | Stream: reset if a call is in flight, otherwise a graceful close. Datagram `close` does not wake a parked recv; the comment says session close does, via `connection.shutdown()` | Handles are longs inside `NativeRef`. Public methods go through `ref.use` | `children` is under `lock`. JNI calls are off the lock, inside `use` |
| Kotlin `PairingToken` | Internal. `pair` uses `use` and frees once | A caller of the internal `close` twice would free twice. Not a public type | `pair` closes the connection in `finally` | The token handle does not outlive `pair`'s `use` | One ceremony |
| WASM `Identity` | `dispose` zeroes `ptr` and unregisters the finalizer before `pw_identity_free`. `pw_identity_free(NULL)` returns | A finalizer already queued when `dispose` runs could free twice. Not observed; would need a GC timing test. Left as suspected and not filed | No blocked receive on an identity | The finalizer closes over the module and the pointer | One JS thread in the browser. Node tests are single-threaded |
| WASM `CoreConn` / sessions | `free` zeroes `ptr`. `pull` returns before `push` when `conn.ptr` is 0 (`relay.ts` 225) | `pw_conn_free` is not reviewed call-by-call for idempotence. `free()` guards on `ptr` | `Session.close` ends the carrier, which fails pending WebTransport reads. `Stream.recv` is not on a worker that `close` also needs | `end()` rejects `acceptStream` waiters and fails datagram waiters (`relay.ts` 740–756) | JS promises. `recv` is chained per stream so two reads do not overlap |

JNI was checked at the identity, pairing-handshake, send, recv and record-encode entries, not at every function in `pigeon_jni.c`. The public Kotlin methods that take a handle go through `NativeRef.use`. The pairing static key is a stack `pigeon_noise_static_key` passed into `pigeon_pairing_initiator_new`, which copies it; the key pair the DH callback uses stays in the pairing object until the handshake returns. That is not a dangling stack pointer.

## Verification defaults and API order

| SDK | Relay certificate and host by default | Greeting or pairing bytes before verification | Confirmation code and both verdicts | Unencrypted channel |
|---|---|---|---|---|
| Swift | `RelayTLS()` sets `insecureSkipVerify = false` (`RelayTLS.swift` 26). `PigeonPairing.initiate`, `PigeonPairingResponder.register` and `PigeonListener.register` default the argument to `RelayTLS()`. ngtcp2 calls `check_peer_verified` before the greeting (`ngtcp2_transport.c` 1472–1476) and sends the greeting only after the handshake (`1902–1911`) | The greeting is inside `Ngtcp2Transport` init, after that check | `confirm()` calls `pigeon_pairing_finish(true)` and returns the record only when that returns `PIGEON_OK` (`Pairing.swift` 223–234). `reject()` finishes false. `record()` and the step calls are internal, not public. The confirm record is queued inside the handshake, before the user sees the code; that is the protocol (section 7), not a skipped code | `PigeonConn` is deprecated and documented unencrypted (`README.md` 157, `Package.swift` 37–39). Out of scope. No other public connect returns a raw pipe |
| Kotlin | `RelayTLS.insecureSkipVerify` defaults to false (`RelayClient.kt` 32). `pair` and `connectPaired` default `tls` to `RelayTLS()`. `NativeConnection.connect` runs before `pairingHandshake` (`PairingInitiator.kt` 78–88) | Same C rule: connect returns only after the greeting, which is after `check_peer_verified` | `confirm` is a required callback. The record bytes come from `pairingFinish` after the verdict (`PairingInitiator.kt` 90–99). There is no public "give me the record" that skips it | None found on the public session API |
| TypeScript | Default dialer is `webTransportDialer`, which constructs `WebTransport` and sets `serverCertificateHashes` only when the caller passed that option (`transport.ts` 41–49). The browser checks Web PKI unless hashes are set. `await wt.ready` happens before the greeting write (`relay.ts` 116–122) | `Carrier.dial` writes `encodeRelayGreetingConnect` only after `wt.ready` | `pair` returns a `PairingCeremony` after `readMessage2`, which queues the confirm record (spec). `confirm` / `reject` go through `finish`. `record()` is used only when the outcome is `Status.OK` (`relay.ts` 347–380). A second `finish` throws `STATE`. `CorePairing` is not exported from `index.ts` | A custom `Dialer` can skip TLS. That is an explicit argument. `serverCertificateHashes` opts into pin-instead-of-WebPKI, also explicit. No default path returns a cleartext pigeon session |

`insecureSkipVerify` on Swift and Kotlin accepts any certificate for any host. Both types document that as throwaway-only. It is off by default.

## Test results

| Command | Result |
|---|---|
| `cv` job 1543, `GOWORK=off make build-vendor-deps`, label `pigeon-sdk-review-vendor` | Exit 0. Host `libsodium`, `libcrypto`, `libssl`, `libngtcp2` and `libngtcp2_crypto_quictls` are in `c/vendor/build/lib`. The regressions below were run before this finished; they do not link those libraries |
| `swift test` | Exit 0. `PigeonTests`: 55 tests, 0 failures. `PigeonRelayE2ETests`: 7 tests, 0 failures, against a relay the suite started on loopback |
| `JAVA_HOME=/Library/Java/JavaVirtualMachines/temurin-21.jdk/Contents/Home android/gradlew -p android :pigeon:testDebugUnitTest` | First run failed in 4 seconds: no Android SDK (`ANDROID_HOME` unset, no `android/local.properties`). Re-run with `ANDROID_HOME=$HOME/Library/Android/sdk` (platforms android-34 through android-37.1, NDKs present): BUILD SUCCESSFUL. 53 tests, 0 failures, 2 skipped (`JourneyClientTest.journey`, `CiOracleNegativeControlTest.deliberateFailureForOracleSelfTest`). Desktop JNI was compiled. No instrumented device test ran |
| `cd web && npm ci && npm test` | `npm ci` added 11 packages. `npm test`: 20 tests, 20 passed, 0 failed (wasm manifest and identity, vectors, interop against the local Go fixture). `npm ci` from the repo root fails because `package-lock.json` is in `web/` |
| `swift docs/audit/regression-2026-12/keychain-accessible.swift` | Exit 1. Attribute absent. Data-protection add returned -34018. The item was deleted (a dump of the login keychain afterwards had no `pigeon-audit-sdk-` item) |
| `cd web && npx tsx --test ../docs/audit/regression-2026-12/wasm-malloc0.test.ts` | Exit 1. The 36-byte blob remained at WASM address 0 |
| `swift test --package-path docs/audit/regression-2026-12/close-behind-recv` (removed 2026-12-11; now `RelayE2ETests.testCloseDoesNotWaitBehindABlockedRecv`) | XCTest failed: close was still queued 300 ms after the worker blocked. PigeonCore only; no vendor libraries |

JDK on `PATH` is OpenJDK 21.0.13.1. The Gradle run used Temurin 21 at `/Library/Java/JavaVirtualMachines/temurin-21.jdk/Contents/Home`. Swift is 6.4.2, macOS arm64. Node is v26.14.0.

## What was not covered

- iOS Keychain. M1 is the macOS login keychain. Whether `ThisDeviceOnly` sticks on iOS needs a device, and an unsigned Mac binary cannot stand in for it.
- `AndroidKeystoreCredentialStore` on a device: key generation, AAD, `noBackupFilesDir`, and whether the sealed file's mode is owner-only when the posix view is absent. The class comment already says the JVM tests only compile it. No instrumentation test was run. No emulator was started.
- A browser's WebTransport certificate check, including `serverCertificateHashes`, beyond reading `transport.ts`. The interop suite uses the local fixture's dialer.
- A live ngtcp2 session whose peer stops sending, to time `PigeonSession.close`. The worker regression is the scheduling half. Loopback reads never block.
- Every JNI function against `NativeRef`. The entries named in the lifetimes table were opened. A double-close of the internal pairing token was not turned into a test.
- Rebuilding `web/src/wasm` with emscripten. The committed module was used. `wasm.test.ts` checks the manifest hashes against the current C sources and the committed artifacts, and that test passed.
- The C core, the relay, ProVerif and the fuzz targets. Those are outside this slice. `PigeonConn` was not reviewed.
- Swift `FileCredentialStore` when the directory already exists with a wider mode. The files are still created 0600. The directory mode is unchanged. Left as a table note.
- The `FinalizationRegistry` versus `dispose` race on `Identity`. Confirming it needs a GC that runs the callback after `unregister`. Not observed.

## Regressions

Two of the three commands above still live under `docs/audit/regression-2026-12/`. They fail while the defect is present. They are not part of `swift test` or `npm test` at the package root. The third (`close-behind-recv`) is now a package test, `RelayE2ETests.testCloseDoesNotWaitBehindABlockedRecv`, and its out-of-tree copy is gone.

## Status (2026-12-11, parent session)

Each finding was checked against the code on master before it was
accepted.

| Finding | Status | Evidence |
|---|---|---|
| M1 macOS keychain drops the accessibility class | Confirmed by the reviewer's run; open under 🎯T97.8 | `KeychainCredentialStore.put` never asks for the data-protection keychain; the regression script stays in `docs/audit/regression-2026-12/` until the fix replaces it |
| M2 Swift close waits behind a blocked receive; no local idle timeout | The Swift half is fixed under 🎯T97.13; the C idle timeout is open under 🎯T97.13 (C core) | `PigeonSession.close()` runs on a thread of its own and closes the transport, so a parked `PigeonStream.recv` or `PigeonDatagram.recv` fails with `PigeonSessionError.closed` (`RelayE2ETests.testCloseDoesNotWaitBehindABlockedRecv`); each receive has its own worker; `PigeonListener.close()` ends a parked `accept()` (`testListenerCloseEndsAParkedAccept`). `BigStackWorker` also no longer holds itself alive from its own thread, so a released worker's thread ends. Still open: `init_quic` never sets `max_idle_timeout` |
| M3 a failed WASM allocation writes a secret at address 0 | Fixed in the commit that adds this section | Every allocation in `web/src/core.ts` goes through one checked `alloc`, and sites that make several allocations do so inside their `try`, so a later failure still wipes an earlier copy. `web/src/wasm.test.ts` "allocation failure" is in `npm test`; with the check removed it fails with "the start of WASM memory changed during failed allocations" |
| L1 Kotlin `Identity` is never wiped | Fixed under 🎯T97.13 | `Identity` is `AutoCloseable`; `close()` zeroes the private-key array and later uses of the key throw. `IdentityWipeTest` reads the array after close; with the wipe removed it fails |
| L2 STABILITY.md says web keys never leave WASM memory | Fixed in the same commit | The paragraph now says which two blobs cross into JavaScript. "No key handling" for PigeonCore is now "no cryptography" in README.md, Package.swift and CLAUDE.md |

Not covered by any of the three reviews and still owed under 🎯T97.10:
the iOS keychain and the Android Keystore store on a device, a
browser's own WebTransport certificate check, and every JNI entry point
against `NativeRef`.
