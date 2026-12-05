package com.miband.pulse.ble

enum class BleWakeAction {
    NONE,
    SOFT_CCCD_WAKE,
    HARD_RECONNECT
}

object BleRecoveryPolicy {
    const val SOFT_WAKE_THRESHOLD_MS = 12_000L
    const val HARD_RECONNECT_THRESHOLD_MS = 22_000L
    const val MAX_MISSING_HRS_RETRIES = 2

    fun evaluateSilentStream(elapsedMs: Long, currentRecoveryStage: Int): BleWakeAction = when {
        elapsedMs >= HARD_RECONNECT_THRESHOLD_MS && currentRecoveryStage < 2 -> BleWakeAction.HARD_RECONNECT
        elapsedMs >= SOFT_WAKE_THRESHOLD_MS && currentRecoveryStage < 1 -> BleWakeAction.SOFT_CCCD_WAKE
        else -> BleWakeAction.NONE
    }

    fun shouldReconnectForMissingHrs(missingAttempts: Int): Boolean =
        missingAttempts > MAX_MISSING_HRS_RETRIES

    fun buildSilentDiagnosticHint(consecutiveSilentCycles: Int, stage: BleWakeAction): String = when {
        consecutiveSilentCycles >= 2 ->
            "手环连续无心率包：大概率手环端卡在 -- 次/分，请先在手环手动测一次心率（或开一下自由训练），仍不动则重启手环"
        stage == BleWakeAction.HARD_RECONNECT ->
            "软唤醒未恢复心率流，正在断开旧连接并重新扫描 0x180D 唤醒..."
        stage == BleWakeAction.SOFT_CCCD_WAKE ->
            "超过 12s 未收到心率包，已尝试 0x2A37 退订→重订软唤醒..."
        else -> ""
    }
}
