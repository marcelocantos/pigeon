// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package com.marcelocantos.pigeon.ci

import org.junit.jupiter.api.condition.EnabledIfEnvironmentVariable
import org.junit.jupiter.api.Test
import kotlin.test.assertTrue

/**
 * Deliberate failure for scripts/ci-oracle-negative-test.sh only.
 * Disabled unless PIGEON_CI_ORACLE_NEGATIVE=1 so :pigeon:test stays green.
 */
@EnabledIfEnvironmentVariable(named = "PIGEON_CI_ORACLE_NEGATIVE", matches = "1")
class CiOracleNegativeControlTest {
    @Test
    fun deliberateFailureForOracleSelfTest() {
        assertTrue(false, "ci oracle negative control — Gradle must exit non-zero")
    }
}
