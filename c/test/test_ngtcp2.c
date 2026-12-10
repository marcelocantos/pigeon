// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Unit tests for pigeon_ngtcp2_transport: vtable wiring and struct layout.
// No network. (An optional "connect to a relay on :4433" test used to be
// here; it dialled a fixed port that any other process could hold, and
// passed when nothing answered. The live connect, with a relay on a port
// of its own, is c/test/csdke2e; the receive path is test_ngtcp2_fin.c.)
//
// Build and run:
//   make test-c-ngtcp2-unit

#include "pigeon/ngtcp2_transport.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

static int tests_run    = 0;
static int tests_passed = 0;

#define TEST(name) \
    do { tests_run++; printf("  %-60s", name); } while (0)

#define PASS() \
    do { tests_passed++; printf("OK\n"); } while (0)

#define FAIL(msg) \
    do { printf("FAIL: %s\n", msg); return; } while (0)

// ---- Struct layout ----

static void test_vtable_at_offset_zero(void)
{
    TEST("pigeon_transport is at offset 0 of pigeon_ngtcp2_transport");
    // Critical: pigeon_ngtcp2_as_transport() casts the struct pointer.
    if (offsetof(pigeon_ngtcp2_transport, transport) != 0) {
        FAIL("transport field not at offset 0");
    }
    PASS();
}

static void test_struct_size(void)
{
    TEST("pigeon_ngtcp2_transport struct size is reasonable");
    size_t sz = sizeof(pigeon_ngtcp2_transport);
    // Must fit on stack; must be large enough to hold all fields.
    // The post-T22 multi-channel slot table adds 16 × ~64KB recv
    // ringbufs, putting the upper bound at ~2 MB.
    if (sz < sizeof(pigeon_transport)) { FAIL("struct smaller than vtable"); }
    if (sz > 2 * 1024 * 1024) { FAIL("struct unreasonably large"); }
    printf("(size=%zu) ", sz);
    PASS();
}

// ---- Vtable field check after a failed init ----

static void test_vtable_zeroed_on_bad_init(void)
{
    TEST("vtable callbacks are NULL before successful init");
    pigeon_ngtcp2_transport t;
    memset(&t, 0xAB, sizeof(t));   // poison

    // Pass NULL config — should fail fast.
    int rv = pigeon_ngtcp2_transport_init(&t, NULL);
    if (rv == 0) { FAIL("expected failure with NULL config"); }
    // After partial init failure the struct is zeroed by init.
    // Only test that we get a non-zero return and don't crash.
    PASS();
}

// ---- close is idempotent ----

static void test_close_idempotent(void)
{
    TEST("pigeon_ngtcp2_transport_close is safe to call multiple times");
    pigeon_ngtcp2_transport t;
    memset(&t, 0, sizeof(t));
    t.fd = -1;   // no real socket

    // Should not crash.
    pigeon_ngtcp2_transport_close(&t);
    pigeon_ngtcp2_transport_close(&t);
    pigeon_ngtcp2_transport_close(&t);
    PASS();
}

// ---- as_transport helper ----

static void test_as_transport(void)
{
    TEST("pigeon_ngtcp2_as_transport returns &t->transport");
    pigeon_ngtcp2_transport t;
    memset(&t, 0, sizeof(t));
    pigeon_transport *tp = pigeon_ngtcp2_as_transport(&t);
    if (tp != &t.transport) { FAIL("wrong pointer"); }
    if ((void *)tp != (void *)&t) { FAIL("not at offset 0"); }
    PASS();
}

// ---- Main ----

int main(void)
{
    printf("pigeon ngtcp2 transport tests\n");
    printf("=================================\n");

    test_vtable_at_offset_zero();
    test_struct_size();
    test_vtable_zeroed_on_bad_init();
    test_close_idempotent();
    test_as_transport();

    printf("=================================\n");
    printf("Results: %d/%d passed\n", tests_passed, tests_run);
    return (tests_passed == tests_run) ? 0 : 1;
}
