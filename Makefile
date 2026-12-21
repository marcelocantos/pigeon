# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0

# JDK for Kotlin/Android tests. Honor an explicit JDK21= make var, else
# JAVA_HOME, else macOS /usr/libexec/java_home -v 21. No host Cellar pin.
ifndef JDK21
  ifneq ($(JAVA_HOME),)
    JDK21 := $(JAVA_HOME)
  else
    JDK21 := $(shell /usr/libexec/java_home -v 21 2>/dev/null)
  endif
endif

# Android SDK location for AGP (android/pigeon's AAR build).
# Default to the standard Android Studio install path on macOS.
ANDROID_HOME ?= $(HOME)/Library/Android/sdk
export ANDROID_HOME

.PHONY: all build test test-go test-swift test-kotlin test-web \
        e2e e2e-go e2e-swift e2e-kotlin \
        test-live bench clean hygiene \
        build-vendor-deps build-vendor-deps-ios ios-device-e2e test-c test-c-only test-c-asan test-c-ngtcp2 \
        test-c-ngtcp2-unit \
        test-go-race \
        bullseye bullseye-prereq bullseye-strict demo server

# --- Build ---

all: build

build: build-go build-swift

build-go:
	go build ./...

build-swift:
	swift build

# --- Unit tests (local only, no relay needed) ---

test: test-go test-swift test-kotlin test-web

# Pairing Go tests invoke SwiftPM; both suites compile CPigeon against vendored
# ngtcp2/OpenSSL, which gate-clean checkouts do not pre-populate.
test-go: build-vendor-deps
	go test -count=1 -timeout=60s ./...

test-swift: build-vendor-deps
	swift test

test-kotlin:
	JAVA_HOME=$(JDK21) android/gradlew \
		-p $(CURDIR)/android test --no-daemon --console=plain

# The web SDK's node tests (npm test): the WASM core's drift check and
# Noise vectors, and interop with the Go SDK through cmd/pigeon-web-fixture.
# Needs Go and node, not emscripten: the WASM artifacts are committed.
test-web:
	cd web && npm test

# --- Web SDK: the C core as WebAssembly (🎯T73.9) ---
#
# `make wasm` rebuilds web/src/wasm/pigeon_core.{mjs,wasm} (shipped) and
# pigeon_vectors.{mjs,wasm} (test only) from dist/pigeon.c, web/wasm/*.c
# and the vendored libsodium (its committed tree at the submodule's
# pinned commit) with exactly this emscripten release. emsdk and the
# build tree live outside the repo, under scratch-root when it exists.
# The build is reproducible: `make wasm-check` rebuilds into the build
# tree and fails if any committed artifact differs.
EMSCRIPTEN_VERSION = 7.0.1
WASM_SCRATCH = $(shell command -v scratch-root >/dev/null 2>&1 && scratch-root || echo $(HOME)/.cache)
EMSDK_DIR ?= $(WASM_SCRATCH)/emsdk
WASM_BUILD_DIR ?= $(WASM_SCRATCH)/pigeon-wasm-build
WASM_ENV = EMSCRIPTEN_VERSION=$(EMSCRIPTEN_VERSION) EMSDK_DIR=$(EMSDK_DIR) WASM_BUILD_DIR=$(WASM_BUILD_DIR)

.PHONY: wasm wasm-check
wasm:
	$(WASM_ENV) web/wasm/build.sh web/src/wasm

wasm-check:
	$(WASM_ENV) web/wasm/build.sh $(WASM_BUILD_DIR)/check
	@for f in pigeon_core.mjs pigeon_core.wasm pigeon_vectors.mjs pigeon_vectors.wasm manifest.json; do \
		cmp $(WASM_BUILD_DIR)/check/$$f web/src/wasm/$$f || { echo "wasm-check: $$f differs; run make wasm"; exit 1; }; \
	done
	@echo "wasm-check: the committed artifacts match a fresh build"

# --- E2E tests (standalone, against local relay) ---

e2e: e2e-go e2e-swift e2e-kotlin

e2e-go:
	go test -count=1 -timeout=60s -run "TestStreamRoundTrip/local" .

e2e-swift:
	swift run pigeon-e2e-swift

e2e-kotlin:
	JAVA_HOME=$(JDK21) android/gradlew \
		-p $(CURDIR)/android :pigeon:test --no-daemon --console=plain \
		--tests "com.marcelocantos.pigeon.peer.GoBackendPairingTest" \
		--tests "com.marcelocantos.pigeon.jni.NativeConnectionLifecycleTest"

# --- Deploy to Fly.io ---

deploy:
	flyctl deploy

# --- E2E tests against live relay (require PIGEON_TOKEN) ---

e2e-live: deploy e2e-go-live e2e-swift-live

e2e-go-live:
ifndef PIGEON_TOKEN
	$(error PIGEON_TOKEN is required for live E2E tests)
endif
	PIGEON_TOKEN=$(PIGEON_TOKEN) go test -count=1 -timeout=120s -v \
		-run "TestStreamRoundTrip/live" . 2>&1 \
		| grep -E '^\s*(=== RUN|--- |ok |FAIL)'

e2e-swift-live:
ifndef PIGEON_TOKEN
	$(error PIGEON_TOKEN is required for live E2E tests)
endif
	PIGEON_RELAY_HOST=carrier-pigeon.fly.dev PIGEON_RELAY_PORT=4433 PIGEON_TOKEN=$(PIGEON_TOKEN) \
		swift run pigeon-e2e-swift

# --- Benchmarks ---

bench:
	go test -bench=. -benchtime=2s -count=1 -timeout=120s -run=^$$ .

bench-live:
ifndef PIGEON_TOKEN
	$(error PIGEON_TOKEN is required for live benchmarks)
endif
	PIGEON_TOKEN=$(PIGEON_TOKEN) go test -bench=. -benchtime=2s -count=1 -timeout=120s -run=^$$ .

# --- Hygiene posture (🎯T60.10 / ENT-010) ---

UV ?= uv

hygiene:
	$(UV) run --locked --script ./hygiene_check.py

# --- Server ---

server:
	go run ./cmd/pigeon

# --- Demo ---
#
# Runs the full pigeon stack — relay, backend, client — in one process
# behind an HTTP control server, and opens a web UI at
# http://127.0.0.1:7000 showing live traffic across every channel.

demo:
	go run ./examples/demo

# --- Code generation ---

generate:
	go run ./cmd/protogen protocol/pairing.yaml
	go run ./cmd/protogen --root-pkg=pairing --root-out=pairing protocol/pairing.yaml
	go run ./cmd/protogen --root-pkg=pigeon protocol/session.yaml
	go run ./cmd/protogen protocol/pathswitch.yaml
	go run ./cmd/protogen --wireformats protocol/wireformats.yaml

# --- C library ---

VENDOR_BUILD = c/vendor/build
SODIUM_SENTINEL = $(VENDOR_BUILD)/lib/libsodium.a
SODIUM_CFLAGS = -I$(VENDOR_BUILD)/include
SODIUM_LDFLAGS = $(SODIUM_SENTINEL)

# The stamp (internal/cgostamp) is a header in each cgo package that
# compiles the core from dist/, c/src or c/include: Go's build cache hashes
# a package's own directory only, and without the stamp it serves the old
# core after a C change.
amalgamate: generate
	./c/amalgamate.sh dist
	go run ./cmd/cgostamp

test-c: amalgamate test-c-only

# test-c without the amalgamate prereq, for callers (bullseye) that
# already serialised generate+amalgamate up front and must not re-run
# them in a parallel branch — the regen would rewrite Swift sources
# mid-compile and trip "input file was modified during the build".
test-c-only: $(SODIUM_SENTINEL)
	clang -DPIGEON_CRYPTO_LIBSODIUM -Idist -Ic/src $(SODIUM_CFLAGS) \
		dist/pigeon.c c/test/test_pigeon.c $(SODIUM_LDFLAGS) \
		-o c/test/test_pigeon
	./c/test/test_pigeon
	bash scripts/check-fuzz-flag.sh
	$(MAKE) --no-print-directory test-c-noise
	$(MAKE) --no-print-directory test-c-record
	$(MAKE) --no-print-directory test-c-pairing

# Noise_IKpsk2 handshake (🎯T73.2): published vectors plus negative
# tests, built twice from the amalgamation — plain, then under ASan +
# UBSan (about two seconds). PIGEON_NOISE_TEST_HOOKS compiles in the
# test-only ephemeral-key hook; shipped builds never define it.
# LeakSanitizer is unsupported on macOS, so leak checks run elsewhere.
NOISE_TEST_CFLAGS = -DPIGEON_CRYPTO_LIBSODIUM -DPIGEON_NOISE_TEST_HOOKS \
	-Idist -Ic/src $(SODIUM_CFLAGS)
NOISE_ASAN_LEAKS = $(if $(filter Darwin,$(shell uname -s)),0,1)

.PHONY: test-c-noise
test-c-noise: $(SODIUM_SENTINEL)
	clang $(NOISE_TEST_CFLAGS) \
		dist/pigeon.c c/test/test_noise.c $(SODIUM_LDFLAGS) \
		-o c/test/test_noise
	./c/test/test_noise c/test/noise_vectors.txt
	clang -O1 -g -fno-omit-frame-pointer \
		-fsanitize=address,undefined -fno-sanitize=function \
		-fno-sanitize-recover=all \
		$(NOISE_TEST_CFLAGS) \
		dist/pigeon.c c/test/test_noise.c $(SODIUM_LDFLAGS) \
		-o c/test/test_noise_asan
	ASAN_OPTIONS=detect_leaks=$(NOISE_ASAN_LEAKS):abort_on_error=1:halt_on_error=1 \
		UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
		./c/test/test_noise_asan c/test/noise_vectors.txt

# v2 record layer and session (🎯T73.3): the acceptance tests, built
# three times from the amalgamation — plain, under ASan + UBSan, and the
# concurrency tests under ThreadSanitizer. -Ic/src reaches the internal
# record and session headers; nothing here is in the public headers.
RECORD_TEST_CFLAGS = -DPIGEON_CRYPTO_LIBSODIUM -Idist -Ic/src $(SODIUM_CFLAGS)

.PHONY: test-c-record
test-c-record: $(SODIUM_SENTINEL)
	clang $(RECORD_TEST_CFLAGS) \
		dist/pigeon.c c/test/test_record.c $(SODIUM_LDFLAGS) -lpthread \
		-o c/test/test_record
	./c/test/test_record
	clang -O1 -g -fno-omit-frame-pointer \
		-fsanitize=address,undefined -fno-sanitize=function \
		-fno-sanitize-recover=all \
		$(RECORD_TEST_CFLAGS) \
		dist/pigeon.c c/test/test_record.c $(SODIUM_LDFLAGS) -lpthread \
		-o c/test/test_record_asan
	ASAN_OPTIONS=detect_leaks=$(NOISE_ASAN_LEAKS):abort_on_error=1:halt_on_error=1 \
		UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
		./c/test/test_record_asan
	clang -O1 -g -fno-omit-frame-pointer -fsanitize=thread \
		$(RECORD_TEST_CFLAGS) \
		dist/pigeon.c c/test/test_record.c $(SODIUM_LDFLAGS) -lpthread \
		-o c/test/test_record_tsan
	TSAN_OPTIONS=halt_on_error=1 ./c/test/test_record_tsan --concurrency

# v2 pairing (🎯T73.5): token and record codecs, the "pair" handshake,
# single use, expiry, verdicts, and the attacker and tampering cases,
# built twice from the amalgamation: plain, then under ASan + UBSan.
.PHONY: test-c-pairing
test-c-pairing: $(SODIUM_SENTINEL)
	clang $(RECORD_TEST_CFLAGS) \
		dist/pigeon.c c/test/test_pairing.c $(SODIUM_LDFLAGS) -lpthread \
		-o c/test/test_pairing
	./c/test/test_pairing
	clang -O1 -g -fno-omit-frame-pointer \
		-fsanitize=address,undefined -fno-sanitize=function \
		-fno-sanitize-recover=all \
		$(RECORD_TEST_CFLAGS) \
		dist/pigeon.c c/test/test_pairing.c $(SODIUM_LDFLAGS) -lpthread \
		-o c/test/test_pairing_asan
	ASAN_OPTIONS=detect_leaks=$(NOISE_ASAN_LEAKS):abort_on_error=1:halt_on_error=1 \
		UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
		./c/test/test_pairing_asan

# --- Fuzzing (🎯T73.12) ---
#
# libFuzzer harnesses under c/fuzz/ for the Noise handshake, the pairing
# token and record decoders, the session and pairing handshakes through
# the real state code, the record layer, the generated wire decoders and
# machines, and the ngtcp2 transport's receive path. Each is built with
# ASan + UBSan and the fuzzing-only identity cipher
# (PIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG), then run for FUZZ_TIME seconds
# from its checked-in seeds (c/fuzz/corpus). Any finding fails the run.
#
#   make fuzz                          every harness, 60 s each
#   make fuzz FUZZ_TIME=600 FUZZ_JOBS=4
#   make fuzz FUZZ_HARNESSES="record wire"
#   make fuzz FUZZ_REPLAY=1            replay the checked-in corpus once
#   make fuzz-seeds                    regenerate c/fuzz/corpus
#
# Apple clang ships no libFuzzer runtime, so macOS uses Homebrew LLVM's
# clang (the compiler only: nothing links against Homebrew libraries).
ifeq ($(shell uname -s),Darwin)
  FUZZ_CC ?= $(firstword $(wildcard /opt/homebrew/opt/llvm/bin/clang /usr/local/opt/llvm/bin/clang) clang)
else
  FUZZ_CC ?= clang
endif
FUZZ_TIME ?= 60
FUZZ_JOBS ?= 1
FUZZ_HARNESSES ?=
# 🎯T97.5: FUZZ_REPLAY=1 runs each harness once over c/fuzz/corpus (the
# pull-request check); FUZZ_MINIMISE=1 shrinks the grown corpus after a
# clean run; FUZZ_CORPUS names the working corpus root (see scripts/fuzz.sh).
FUZZ_REPLAY ?= 0
FUZZ_MINIMISE ?= 0

.PHONY: fuzz fuzz-seeds
fuzz: amalgamate build-vendor-deps
	FUZZ_CC="$(FUZZ_CC)" FUZZ_TIME=$(FUZZ_TIME) FUZZ_JOBS=$(FUZZ_JOBS) \
		FUZZ_REPLAY=$(FUZZ_REPLAY) FUZZ_MINIMISE=$(FUZZ_MINIMISE) \
		bash scripts/fuzz.sh $(FUZZ_HARNESSES)

FUZZ_SEED_BIN = c/fuzz/work/bin/gen_seeds
fuzz-seeds: amalgamate $(SODIUM_SENTINEL)
	mkdir -p c/fuzz/work/bin
	$(FUZZ_CC) -g -O1 -DFUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION \
		-DPIGEON_FUZZ_UNSAFE_ACCEPT_ANY_TAG -DPIGEON_NOISE_TEST_HOOKS \
		-DPIGEON_CRYPTO_LIBSODIUM -Idist -Ic/src -Ic/include -Ic/fuzz $(SODIUM_CFLAGS) \
		c/fuzz/gen_seeds.c dist/pigeon.c $(SODIUM_LDFLAGS) -lpthread -o $(FUZZ_SEED_BIN)
	@# The corpus also holds the inputs the deep runs grew and the
	@# reproducers of past findings (named by hash): only the named seeds
	@# are written here, never removed.
	./$(FUZZ_SEED_BIN) c/fuzz/corpus

# --- Sanitiser-instrumented C tests ---
#
# AddressSanitizer + UndefinedBehaviorSanitizer catch the kinds of
# memory bugs the heap-scratch and cgo-bridge work introduces (use-
# after-free, leaks, oob, signed overflow, null deref). Run as a
# separate target so the bullseye fast loop stays fast.
#
# UBSan settles for -fno-sanitize=function on Apple silicon where the
# function-type check trips on libsodium's call-into-C pattern.
# LeakSanitizer does not exist on macOS (🎯T97.11): NOISE_ASAN_LEAKS is 0
# there, so the run still happens (ASan and UBSan on) and a leak check is
# left to Linux CI, as in the noise, record and pairing runs.
test-c-asan: amalgamate test-c-asan-only

# test-c-asan without the amalgamate prereq, for bullseye and CI (the
# 🎯T99 gate step: test_pigeon.c under ASan + UBSan, with leak checks on
# Linux).
.PHONY: test-c-asan-only
test-c-asan-only: $(SODIUM_SENTINEL)
	clang -O1 -g -fno-omit-frame-pointer \
		-fsanitize=address,undefined -fno-sanitize=function \
		-DPIGEON_CRYPTO_LIBSODIUM -Idist -Ic/src $(SODIUM_CFLAGS) \
		dist/pigeon.c c/test/test_pigeon.c $(SODIUM_LDFLAGS) \
		-o c/test/test_pigeon_asan
	ASAN_OPTIONS=detect_leaks=$(NOISE_ASAN_LEAKS):abort_on_error=1:halt_on_error=1 \
		UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
		./c/test/test_pigeon_asan

# Go race detector on the cwire bridge (covers AEAD nonce races etc). The
# root package alone takes about 80 s under -race (🎯T99: the old 120 s limit
# timed out on a busy machine).
test-go-race:
	go test -race -count=1 -timeout=600s ./cwire/ ./crypto/ ./

# --- Vendored C dependencies (libsodium + ngtcp2 + OpenSSL 3.5) ---
#
# Builds static libs under vendor/build/. libsodium is split out
# because test-c only needs it (not openssl/ngtcp2), so a fast loop
# can build libsodium alone (~10s) rather than the whole stack.
# Outputs:
#   vendor/build/lib/libsodium.a
#   vendor/build/lib/libssl.a
#   vendor/build/lib/libcrypto.a
#   vendor/build/lib/libngtcp2.a
#   vendor/build/lib/libngtcp2_crypto_ossl.a
#
# Requires: cmake, make, perl (for OpenSSL Configure), autoconf +
# automake + libtool (for libsodium's autogen.sh).
# Run once; subsequent builds skip if the sentinel file exists.

VENDOR_SENTINEL = $(VENDOR_BUILD)/lib/libngtcp2_crypto_ossl.a

build-vendor-deps: $(SODIUM_SENTINEL) $(VENDOR_SENTINEL)

$(SODIUM_SENTINEL):
	bash c/vendor/build.sh libsodium

$(VENDOR_SENTINEL):
	bash c/vendor/build.sh openssl
	bash c/vendor/build.sh ngtcp2

# 🎯T97.6: the pinned vendored commits (c/vendor/pins.txt) against OSV.
# Needs the network; CI runs it weekly (.github/workflows/vendor-scan.yml).
.PHONY: vendor-osv
vendor-osv:
	go run ./scripts/vendorosv -pins c/vendor/pins.txt

# iOS (🎯T76): the same five libraries for iphoneos and iphonesimulator
# (arm64), one XCFramework each under c/vendor/build-ios/xcframeworks/,
# which Package.swift links on iOS once they exist. macOS-only builds
# never need this.
IOS_VENDOR_SENTINEL = c/vendor/build-ios/xcframeworks/libsodium.xcframework

build-vendor-deps-ios: $(IOS_VENDOR_SENTINEL)

$(IOS_VENDOR_SENTINEL):
	bash c/vendor/build-ios.sh all

# Physical-iPhone oracle: pairing + encrypted echo through a LAN relay,
# and system-root verification against the deployed relay. The device is
# shared: run it as a cv job in the lab pool (see the script's header).
ios-device-e2e: build-vendor-deps-ios
	bash scripts/ios-device-e2e.sh all

# --- ngtcp2 QUIC transport test ---
#
# Links against the vendored static libraries built by build-vendor-deps.
# Unit tests (vtable wiring, struct layout) run without a live relay.
# Integration test skips gracefully if no relay is running on :4433.

NGTCP2_CFLAGS = \
	-I$(VENDOR_BUILD)/include \
	-Ic/include \
	-Idist

NGTCP2_LDFLAGS = \
	$(VENDOR_BUILD)/lib/libngtcp2_crypto_ossl.a \
	$(VENDOR_BUILD)/lib/libngtcp2.a \
	$(VENDOR_BUILD)/lib/libssl.a \
	$(VENDOR_BUILD)/lib/libcrypto.a \
	-lpthread -ldl

# 🎯T72.2: on Apple platforms the transport verifies the relay's
# certificate with the Security framework (c/src/tls_trust_apple.c).
ifeq ($(shell uname -s),Darwin)
  NGTCP2_LDFLAGS += -framework Security -framework CoreFoundation
endif

# 🎯T73.12: the transport's receive path, slot lifetime, deadlines and
# datagram queue through its test seam (no network), under ASan + UBSan.
# No prerequisites, so make bullseye runs it beside its other checks
# (which must not rebuild dist/ under each other); it needs the vendored
# ngtcp2 built.
.PHONY: test-c-ngtcp2-seam
test-c-ngtcp2-seam:
	clang -O1 -g -fno-omit-frame-pointer \
		-fsanitize=address,undefined -fno-sanitize=function -fno-sanitize-recover=all \
		$(NGTCP2_CFLAGS) $(SODIUM_CFLAGS) -DPIGEON_CRYPTO_LIBSODIUM \
		c/test/test_ngtcp2_fin.c dist/pigeon.c \
		$(NGTCP2_LDFLAGS) $(SODIUM_LDFLAGS) -o c/test/test_ngtcp2_fin
	ASAN_OPTIONS=detect_leaks=$(NOISE_ASAN_LEAKS):abort_on_error=1 ./c/test/test_ngtcp2_fin

# 🎯T99: the transport's unit tests (vtable wiring, struct layout, init
# failure, close), no network. No prerequisites, like the seam target:
# make bullseye runs it beside its other checks.
test-c-ngtcp2-unit:
	clang $(NGTCP2_CFLAGS) $(SODIUM_CFLAGS) \
		c/src/ngtcp2_transport.c \
		c/test/test_ngtcp2.c \
		dist/pigeon.c \
		-DPIGEON_CRYPTO_LIBSODIUM \
		$(NGTCP2_LDFLAGS) $(SODIUM_LDFLAGS) \
		-o c/test/test_ngtcp2
	./c/test/test_ngtcp2

test-c-ngtcp2: build-vendor-deps amalgamate
	$(MAKE) --no-print-directory test-c-ngtcp2-unit
	$(MAKE) --no-print-directory test-c-ngtcp2-seam
	@# 🎯T32.4: cgo-driven live round-trips through the C SDK
	@# (pigeon_register / pigeon_connect / pigeon_listener_accept)
	@# against an in-process Go relay (pigeon.NewQUICServer). Build
	@# tag csdke2e keeps the package out of the default Go build —
	@# only callers with the vendored ngtcp2 + OpenSSL static libs
	@# already built (which `build-vendor-deps` above guarantees)
	@# can link it.
	go test -tags csdke2e -count=1 -timeout=120s ./c/test/csdke2e/
	@# 🎯T72.2: the relay-verification tests again through the generic
	@# OpenSSL trust path (on macOS the default is the Security framework).
	CGO_CFLAGS="$(CSDKE2E_OPENSSL_CGO_CFLAGS)" go test -tags csdke2e -count=1 -timeout=120s -run TestCVerify ./c/test/csdke2e/

# The C SDK's platform trust store and host check against the deployed
# relay (a publicly issued certificate), on this platform's default
# verifier and on the generic OpenSSL one. Needs the network; CI's
# tls-live job runs it after each deploy.
PIGEON_LIVE_RELAY ?= carrier-pigeon.fly.dev
CSDKE2E_OPENSSL_CGO_CFLAGS = $(or $(CGO_CFLAGS),-O2 -g) -DPIGEON_TLS_TRUST_OPENSSL
.PHONY: test-tls-live
test-tls-live: build-vendor-deps
	PIGEON_LIVE_RELAY=$(PIGEON_LIVE_RELAY) go test -tags csdke2e -count=1 -timeout=120s -run TestCVerifyLiveRelay -v ./c/test/csdke2e/
	PIGEON_LIVE_RELAY=$(PIGEON_LIVE_RELAY) CGO_CFLAGS="$(CSDKE2E_OPENSSL_CGO_CFLAGS)" go test -tags csdke2e -count=1 -timeout=120s -run TestCVerifyLiveRelay -v ./c/test/csdke2e/

# --- The journey (🎯T73.13) ---
#
# The owner-visible v2 journey: the relay binary on throwaway loopback
# ports, a Go backend and pairing responder, and one client per SDK (Go,
# C, Swift, Kotlin on the JVM, TypeScript on node + WASM) that pairs,
# disconnects, reconnects from what it stored, exchanges a stream
# message and a datagram each way and closes cleanly; then, at the relay
# position, a recorded-session replay and one-byte tampers of handshake
# messages 1 and 2 against the same relay. Any SDK missing, skipped or
# failing fails the run. cmd/pigeon-journey/main.go has the contract.
#
# journey-only skips the amalgamate prereq, for bullseye (which ran it).
JOURNEY_BUILD = .build/journey
JOURNEY_C_SRCS = c/test/journey/journey_client.c c/src/ngtcp2_transport.c \
	c/src/listener_ngtcp2.c dist/pigeon.c

.PHONY: journey journey-only
journey: amalgamate
	$(MAKE) --no-print-directory journey-only

journey-only: build-vendor-deps
	@mkdir -p $(JOURNEY_BUILD)
	@test -d web/node_modules || (cd web && npm ci)
	go build -o $(JOURNEY_BUILD)/pigeon ./cmd/pigeon
	go build -o $(JOURNEY_BUILD)/pigeon-journey ./cmd/pigeon-journey
	go build -o $(JOURNEY_BUILD)/pigeon-web-fixture ./cmd/pigeon-web-fixture
	clang -O1 -DPIGEON_CRYPTO_LIBSODIUM $(NGTCP2_CFLAGS) -Ic/src $(SODIUM_CFLAGS) \
		$(JOURNEY_C_SRCS) $(NGTCP2_LDFLAGS) $(SODIUM_LDFLAGS) \
		-o $(JOURNEY_BUILD)/journey_client
	swift build --product journey-client-swift
	$(JOURNEY_BUILD)/pigeon-journey -repo $(CURDIR) \
		-relay-bin $(JOURNEY_BUILD)/pigeon \
		-c-client $(JOURNEY_BUILD)/journey_client \
		-swift-client "$$(swift build --show-bin-path)/journey-client-swift" \
		-web-fixture $(JOURNEY_BUILD)/pigeon-web-fixture -jdk "$(JDK21)"

# --- The misbehaving relay (🎯T97.4) ---
#
# A tag-gated build of the relay (cmd/pigeon -tags pigeon_tamper) sits
# between every pair of Go and C peers and drops, duplicates, reorders,
# delays, truncates, flips, injects, splices, replays and resets what it
# bridges, on streams and datagrams, in pairing, the handshake and data,
# and runs seeded datagram loss, duplication and reordering. The oracle
# compares what each side sent with what its SDK delivered, per stream
# and per datagram channel, and checks how each end ended against
# docs/protocol-v2.md section 14. c/test/csdke2e/tamper_*_test.go.
#
# tamper-mutations plants one defect per tamper class in the C core and
# requires the harness to go red (c/test/csdke2e/mutate).
TAMPER_TIMEOUT ?= 60m
.PHONY: tamper tamper-only tamper-clients tamper-mutations
# tamper-only: every tamper class between the Go and C clients and the Go
# and C responders (pairing, handshake, data, datagrams, a replayed
# session, a lossy LAN path); the part make bullseye runs.
#
# tamper-clients: the same session classes against the SDKs that run as
# their own process (TypeScript on node, Swift, Kotlin on the JVM). They
# are built here; one that cannot be run on this machine is named and
# skipped by the test, never dropped silently. They run apart from the
# rest and two at a time: a process client's waits are real time, and a
# machine with no CPU to spare turns them into timeouts.
#
# The tag pigeon_tamper keeps the harness out of the plain csdke2e run of
# make bullseye.
TAMPER_BUILD = .build/tamper
tamper: amalgamate
	$(MAKE) --no-print-directory tamper-only tamper-clients

tamper-only: build-vendor-deps
	TAMPER_CLIENTS=none go test -v -tags csdke2e,pigeon_tamper -count=1 -timeout=$(TAMPER_TIMEOUT) -parallel 8 -run 'TestTamper' ./c/test/csdke2e/

tamper-clients: build-vendor-deps
	@mkdir -p $(TAMPER_BUILD)
	@test -d web/node_modules || (cd web && npm ci)
	go build -o $(TAMPER_BUILD)/pigeon-web-fixture ./cmd/pigeon-web-fixture
	@if [ "$$(uname)" = Darwin ]; then swift build --product tamper-client-swift; fi
	TAMPER_WEB_FIXTURE=$(CURDIR)/$(TAMPER_BUILD)/pigeon-web-fixture \
	TAMPER_SWIFT_CLIENT="$$(if [ "$$(uname)" = Darwin ]; then echo "$$(swift build --show-bin-path)/tamper-client-swift"; fi)" \
	TAMPER_JDK="$(JDK21)" \
	go test -v -tags csdke2e,pigeon_tamper -count=1 -timeout=$(TAMPER_TIMEOUT) -parallel 3 -run 'TestTamperProcessClients' ./c/test/csdke2e/

tamper-mutations: build-vendor-deps amalgamate
	go run ./c/test/csdke2e/mutate

# --- Standing invariants (for bullseye_convergence) ---

# Bullseye runs the SDK suites, TLC and ProVerif concurrently. Each step writes
# its own log and a tiny status file (.ok or .fail-<step>); the main
# target waits, then renders the per-step pass/fail summary in stable
# order. Total wall-clock drops from ~serial-sum to roughly the slowest
# single suite (today: swift test).
#
# `make bullseye-strict` adds ASan + UBSan on the C suite and Go's
# race detector on cwire / crypto / root. Slower (~30-40s vs ~10s for
# bullseye) so it's a separate target rather than always-on.
bullseye-strict: bullseye test-c-asan test-go-race
	@echo "✓ bullseye-strict (sanitisers green)"

# Sequential prerequisites for bullseye: codegen and amalgamation must
# happen before the parallel checks fan out, otherwise `make generate`
# / `make amalgamate` (transitively required by test-c) races against
# the gofmt and go vet/build/test branches scanning the same files.
# Also build every vendored C dependency (libsodium, OpenSSL, ngtcp2) up
# front, so the parallel steps neither race one another to build them nor
# find them missing: a fresh checkout or worktree failed the Swift, Kotlin,
# C and Go steps for want of the headers and libraries while another step
# was still building them.
bullseye-prereq: build-vendor-deps
	@bash scripts/formal-fetch-tla2tools.sh
	@bash scripts/formal-fetch-proverif.sh >/dev/null
	@$(MAKE) -s amalgamate >/dev/null

# 🎯T97.5: the C core's hardening checks, which make bullseye runs:
#   check-fuzz-surface   every attack-surface entry point has a fuzz harness
#   check-secrets        no variable-time comparison; key material wiped
#   check-hardening-tests  the hardening inspector fails on each missing flag
#   check-fuzz-coverage  corpus coverage of c/src has not moved (ratchet)
# check-hardening (below) inspects built artifacts and is not part of it.
.PHONY: c-security check-fuzz-surface check-secrets check-hardening-tests check-fuzz-coverage \
        check-hardening
c-security: check-fuzz-surface check-secrets check-hardening-tests check-fuzz-coverage

check-fuzz-surface:
	python3 -I scripts/check-fuzz-surface.py

check-secrets:
	python3 -I scripts/check-secrets.py

check-hardening-tests:
	python3 -I scripts/tests/test_check_hardening.py

# 🎯T99: every Makefile target that runs tests is called by `make bullseye`
# or by a `make` call in a CI workflow, or is listed with a reason in
# scripts/test-target-exclusions.txt; and the check fails on a planted
# uncalled target (its own tests). A step of make bullseye and of CI.
.PHONY: test-wiring check-test-targets check-test-targets-tests
test-wiring: check-test-targets check-test-targets-tests

check-test-targets:
	python3 -I scripts/check-test-targets.py

check-test-targets-tests:
	python3 -I scripts/tests/test_check_test_targets.py

# 🎯T97.9: every security claim in README.md, SECURITY.md, CLAUDE.md and
# docs/protocol-v2.md (sections 17 and 18) is listed in
# docs/security-claims.yaml with its checks; this fails when a check is
# missing, was skipped, did not run in the gate run whose logs are in
# BULLSEYE_OUT, or has never been seen red, when docs/threat-model.md is
# stale, and when the count of unchecked claims moves. The script's own
# tests plant each of those. A step of make bullseye (after all the others,
# since it reads their logs) and of CI (each job that produces logs).
.PHONY: security-claims security-claims-tests
security-claims: security-claims-tests
	python3 -I scripts/check-security-claims.py --logs $(BULLSEYE_OUT)

security-claims-tests:
	python3 -I scripts/tests/test_check_security_claims.py

# CI's sdlc job (a clone of the whole history): the claims, the documents'
# tags, the checks named in the source, the recorded red runs, the threat
# model and the ratchet, without the gate's logs, and the script's own tests.
.PHONY: security-claims-static
security-claims-static: security-claims-tests
	python3 -I scripts/check-security-claims.py --steps none

# Line and branch coverage of c/src under the checked-in corpus, per file,
# against c/fuzz/coverage-baseline.txt, in both directions. Needs clang
# with libFuzzer (FUZZ_CC) and the vendored deps; run
# `python3 scripts/fuzz-coverage.py update` to move the baseline, and
# commit it with the change that moved coverage.
# No prerequisites: bullseye-prereq has already amalgamated, and a make
# that rebuilds dist/ under the parallel checks would race them.
check-fuzz-coverage:
	@if [ -f "$(VENDOR_SENTINEL)" ]; then \
	   FUZZ_CC="$(FUZZ_CC)" python3 -I scripts/fuzz-coverage.py check; \
	 else \
	   echo "check-fuzz-coverage: vendored ngtcp2/OpenSSL not built (run 'make build-vendor-deps')" >&2; exit 1; \
	 fi

# Builds the artifacts that ship (the relay, the C library, and the
# Android .so per ABI that has its vendored deps) and inspects them.
check-hardening:
	bash scripts/check-hardening-build.sh

# Symbolic models of protocol v2 (formal/proverif/): every lemma
# proved on the base models and falsified on its mutant. Needs OCaml to
# build the pinned ProVerif on first use.
.PHONY: formal-proverif
formal-proverif:
	bash scripts/formal-proverif.sh

# 🎯T97.16: the connect-admission flood oracle (admission_test.go,
# admission_binary_test.go) without -short: TestAdmissionFlood in process,
# and TestAdmissionFloodRelayBinary against the built relay binary on
# loopback ports. The gotest step of bullseye runs -short, which skips both.
.PHONY: flood
flood:
	go test -v -count=1 -timeout=180s -run 'TestAdmissionFlood' .

# 🎯T98: every step's log and status go under this checkout, so gates in
# separate checkouts can run at once. Absolute, because steps change directory.
BULLSEYE_OUT ?= $(CURDIR)/.build/bullseye
bullseye: bullseye-prereq
	@mkdir -p $(BULLSEYE_OUT) && rm -f $(BULLSEYE_OUT)/*.status $(BULLSEYE_OUT)/*.log
	@# Tracked files only: a worktree with the vendored submodules checked
	@# out recursively holds third-party Go (OpenSSL's pyca-cryptography).
	@( out=$$(git ls-files -z '*.go' | xargs -0 gofmt -l); \
	   if test -z "$$out"; then echo ok > $(BULLSEYE_OUT)/gofmt.status; \
	   else { echo "$$out" > $(BULLSEYE_OUT)/gofmt.log; echo fail > $(BULLSEYE_OUT)/gofmt.status; }; fi ) & \
	 ( go vet ./... > $(BULLSEYE_OUT)/govet.log 2>&1 \
	   && echo ok > $(BULLSEYE_OUT)/govet.status \
	   || echo fail > $(BULLSEYE_OUT)/govet.status ) & \
	 ( go build ./... > $(BULLSEYE_OUT)/gobuild.log 2>&1 \
	   && echo ok > $(BULLSEYE_OUT)/gobuild.status \
	   || echo fail > $(BULLSEYE_OUT)/gobuild.status ) & \
	 ( go test -v -count=1 -short -timeout=300s ./... > $(BULLSEYE_OUT)/gotest.log 2>&1 \
	   && echo ok > $(BULLSEYE_OUT)/gotest.status \
	   || echo fail > $(BULLSEYE_OUT)/gotest.status ) & \
	 ( swift test > $(BULLSEYE_OUT)/swift-test.log 2>&1 \
	   && echo ok > $(BULLSEYE_OUT)/swift-test.status \
	   || echo fail > $(BULLSEYE_OUT)/swift-test.status ) & \
	 ( JAVA_HOME=$(JDK21) android/gradlew -p $(CURDIR)/android :pigeon:cleanTest :pigeon:test \
	     --no-daemon --console=plain > $(BULLSEYE_OUT)/kotlin.log 2>&1 \
	   && echo ok > $(BULLSEYE_OUT)/kotlin.status \
	   || echo fail > $(BULLSEYE_OUT)/kotlin.status ) & \
	 ( cd web && npm test > $(BULLSEYE_OUT)/web.log 2>&1 \
	   && echo ok > $(BULLSEYE_OUT)/web.status \
	   || echo fail > $(BULLSEYE_OUT)/web.status ) & \
	 ( $(MAKE) -s test-wiring > $(BULLSEYE_OUT)/test-wiring.log 2>&1 \
	   && echo ok > $(BULLSEYE_OUT)/test-wiring.status \
	   || echo fail > $(BULLSEYE_OUT)/test-wiring.status ) & \
	 ( { $(MAKE) test-c-only && $(MAKE) test-c-ngtcp2-seam && $(MAKE) test-c-ngtcp2-unit \
	     && $(MAKE) test-c-asan-only; } > $(BULLSEYE_OUT)/test-c.log 2>&1 \
	   && echo ok > $(BULLSEYE_OUT)/test-c.status \
	   || echo fail > $(BULLSEYE_OUT)/test-c.status ) & \
	 ( bash scripts/ci-run-tlc.sh > $(BULLSEYE_OUT)/tlc.log 2>&1 \
	   && echo ok > $(BULLSEYE_OUT)/tlc.status \
	   || echo fail > $(BULLSEYE_OUT)/tlc.status ) & \
	 ( bash scripts/formal-proverif.sh > $(BULLSEYE_OUT)/proverif.log 2>&1 \
	   && echo ok > $(BULLSEYE_OUT)/proverif.status \
	   || echo fail > $(BULLSEYE_OUT)/proverif.status ) & \
	 ( $(MAKE) -s c-security > $(BULLSEYE_OUT)/c-security.log 2>&1 \
	   && echo ok > $(BULLSEYE_OUT)/c-security.status \
	   || echo fail > $(BULLSEYE_OUT)/c-security.status ) & \
	 ( if [ -f "$(VENDOR_SENTINEL)" ]; then \
	     { go test -v -tags csdke2e -count=1 -timeout=180s ./c/test/csdke2e/ \
	       && CGO_CFLAGS="$(CSDKE2E_OPENSSL_CGO_CFLAGS)" go test -v -tags csdke2e -count=1 -timeout=120s -run TestCVerify ./c/test/csdke2e/; } > $(BULLSEYE_OUT)/interop.log 2>&1 \
	       && echo ok > $(BULLSEYE_OUT)/interop.status \
	       || echo fail > $(BULLSEYE_OUT)/interop.status; \
	   else \
	     echo "skipped: vendored ngtcp2/OpenSSL not built (run 'make build-vendor-deps' to enable)" > $(BULLSEYE_OUT)/interop.log; \
	     echo ok-skipped > $(BULLSEYE_OUT)/interop.status; \
	   fi ) & \
	 wait
	@# 🎯T73.13: the journey runs after the fan-out, alone: it drives
	@# gradle and SwiftPM on this tree too, and has no skip path.
	@( $(MAKE) --no-print-directory journey-only > $(BULLSEYE_OUT)/journey.log 2>&1 \
	   && echo ok > $(BULLSEYE_OUT)/journey.status \
	   || echo fail > $(BULLSEYE_OUT)/journey.status )
	@# 🎯T97.4: the tamper harness, alone: it runs its own relay and
	@# C and Go peers on loopback, so it starts after the fan-out.
	@( $(MAKE) --no-print-directory tamper-only > $(BULLSEYE_OUT)/tamper.log 2>&1 \
	   && echo ok > $(BULLSEYE_OUT)/tamper.status \
	   || echo fail > $(BULLSEYE_OUT)/tamper.status )
	@# 🎯T97.16: the flood oracle against the relay binary, alone: it
	@# floods loopback with 24 strangers and times the paired client.
	@( $(MAKE) --no-print-directory flood > $(BULLSEYE_OUT)/flood.log 2>&1 \
	   && echo ok > $(BULLSEYE_OUT)/flood.status \
	   || echo fail > $(BULLSEYE_OUT)/flood.status )
	@# 🎯T99: the TypeScript, Swift and Kotlin clients against the hostile
	@# relay (about 6 minutes), after everything else and alone: a process
	@# client's waits are real time, and CPU the other steps hold turns them
	@# into timeouts.
	@( $(MAKE) --no-print-directory tamper-clients > $(BULLSEYE_OUT)/tamper-clients.log 2>&1 \
	   && echo ok > $(BULLSEYE_OUT)/tamper-clients.status \
	   || echo fail > $(BULLSEYE_OUT)/tamper-clients.status )
	@# 🎯T97.9: every security claim names a check, and each check ran, was
	@# not skipped and has been seen red (docs/security-claims.yaml). It
	@# reads the other steps' logs, so it runs after all of them.
	@( $(MAKE) --no-print-directory security-claims BULLSEYE_OUT=$(BULLSEYE_OUT) > $(BULLSEYE_OUT)/security-claims.log 2>&1 \
	   && echo ok > $(BULLSEYE_OUT)/security-claims.status \
	   || echo fail > $(BULLSEYE_OUT)/security-claims.status )
	@fail=0; \
	 for step in gofmt govet gobuild gotest swift-test kotlin web c-security test-wiring test-c tlc proverif interop journey tamper flood tamper-clients security-claims; do \
	   status=$$(cat $(BULLSEYE_OUT)/$$step.status 2>/dev/null); \
	   case "$$status" in \
	     ok)         printf "✓ %s\n" "$$step" ;; \
	     ok-skipped) printf "○ %s (skipped)\n" "$$step" ;; \
	     *)          printf "✗ %s\n" "$$step"; \
	                 tail -30 $(BULLSEYE_OUT)/$$step.log 2>/dev/null | sed 's/^/    /'; \
	                 fail=1 ;; \
	   esac; \
	 done; \
	 exit $$fail
	@dirty=$$(git status --porcelain | grep -vE '^.. bullseye\.yaml$$' || true); \
	if [ -z "$$dirty" ]; then echo "✓ working tree clean"; \
	else \
	  echo ""; \
	  echo "================================================================"; \
	  echo "⚠  DIRTY WORKING TREE"; \
	  echo ""; \
	  echo "Warning only — invariants still pass (exit 0)."; \
	  echo "Look at the files below before starting a new target."; \
	  echo "Leftover work from a different objective → park it in a commit first."; \
	  echo "This session's WIP on the recommended target → continue."; \
	  echo "================================================================"; \
	  echo "$$dirty"; \
	  echo "================================================================"; \
	  echo ""; \
	fi

# --- Clean ---

clean:
	rm -rf .build/
	rm -f pigeon pigeon-test-binary pigeon-e2e-server c/test/test_pigeon c/test/test_ngtcp2
	go clean -testcache

# Publish the formula to the Homebrew tap for an existing release. Run after
# the release assets exist — tapper reads them to build the formula.
release-tap:
	./scripts/release-tap.sh $(TAG)

.PHONY: release-tap
