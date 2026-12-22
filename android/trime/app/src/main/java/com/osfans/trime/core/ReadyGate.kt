package com.osfans.trime.core

import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.withTimeoutOrNull

/**
 * 引擎第一次准备词库时让按键排队等着，免得没有引擎接手的字母直接上屏。
 * 平时一眨眼就好；等久了调用一次 [onSlow]。一直没有结果时放行，不让键盘一直没反应
 */
class ReadyGate(
    private val noticeMs: Long = 800L,
    private val limitMs: Long = 60_000L,
    private val onSlow: suspend () -> Unit,
) {
    private val ready = MutableStateFlow(false)

    fun close() {
        ready.value = false
    }

    /** 准备好了，或者没能准备好：都不用再等 */
    fun open() {
        ready.value = true
    }

    suspend fun await() {
        if (ready.value || within(noticeMs)) return
        onSlow()
        if (!within(limitMs)) open()
    }

    private suspend fun within(ms: Long) = withTimeoutOrNull(ms) { ready.first { it } } != null
}
