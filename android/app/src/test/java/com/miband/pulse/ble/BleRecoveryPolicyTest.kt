package com.miband.pulse.ble

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class BleRecoveryPolicyTest {

    @Test
    fun `evaluateSilentStream escalates from none to soft wake to hard reconnect`() {
        assertEquals(BleWakeAction.NONE, BleRecoveryPolicy.evaluateSilentStream(8_000L, 0))
        assertEquals(BleWakeAction.SOFT_CCCD_WAKE, BleRecoveryPolicy.evaluateSilentStream(12_000L, 0))
        assertEquals(BleWakeAction.NONE, BleRecoveryPolicy.evaluateSilentStream(15_000L, 1))
        assertEquals(BleWakeAction.HARD_RECONNECT, BleRecoveryPolicy.evaluateSilentStream(22_000L, 1))
        assertEquals(BleWakeAction.NONE, BleRecoveryPolicy.evaluateSilentStream(30_000L, 2))
    }

    @Test
    fun `shouldReconnectForMissingHrs escalates after two retries`() {
        assertFalse(BleRecoveryPolicy.shouldReconnectForMissingHrs(1))
        assertFalse(BleRecoveryPolicy.shouldReconnectForMissingHrs(2))
        assertTrue(BleRecoveryPolicy.shouldReconnectForMissingHrs(3))
    }

    @Test
    fun `buildSilentDiagnosticHint surfaces band stall advice after repeated cycles`() {
        val softHint = BleRecoveryPolicy.buildSilentDiagnosticHint(0, BleWakeAction.SOFT_CCCD_WAKE)
        assertTrue(softHint.contains("软唤醒"))

        val hardHint = BleRecoveryPolicy.buildSilentDiagnosticHint(1, BleWakeAction.HARD_RECONNECT)
        assertTrue(hardHint.contains("0x180D"))

        val bandStallHint = BleRecoveryPolicy.buildSilentDiagnosticHint(2, BleWakeAction.HARD_RECONNECT)
        assertTrue(bandStallHint.contains("-- 次/分"))
        assertTrue(bandStallHint.contains("重启手环"))
    }
}
