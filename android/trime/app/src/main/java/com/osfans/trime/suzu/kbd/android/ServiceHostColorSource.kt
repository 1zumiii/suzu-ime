// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd.android

import com.osfans.trime.suzu.kbd.EditorSpec
import com.osfans.trime.suzu.kbd.HostColorSource
import com.osfans.trime.suzu.kbd.HostColors
import com.osfans.trime.suzu.kbd.ThemeSelector
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.async
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.withTimeoutOrNull
import java.util.concurrent.CopyOnWriteArrayList
import kotlin.coroutines.resume

class ServiceHostColorSource(
    private val requestTextAppearance: () -> Boolean,
    private val shizukuDark: (pkg: String, (Boolean?) -> Unit) -> Unit,
    private val sdkInt: Int,
    private val shizukuAvailable: () -> Boolean = { true },
) : HostColorSource {
    private data class PendingTextColor(
        val pkg: String,
        val deferred: CompletableDeferred<Int>,
    )

    private val pendingTextColors = CopyOnWriteArrayList<PendingTextColor>()

    /** 服务在 onUpdateCursorAnchorInfo 中调用 */
    fun onTextColor(pkg: String, color: Int) {
        for (entry in pendingTextColors) {
            if (entry.pkg == pkg) {
                entry.deferred.complete(color)
            }
        }
    }

    override suspend fun query(editor: EditorSpec): HostColors? = coroutineScope {
        val textDeferred = async { queryTextColor(editor.packageName) }
        val shizukuDeferred = if (shizukuAvailable()) {
            async { queryShizuku(editor.packageName) }
        } else {
            null
        }

        val textColor = textDeferred.await()
        if (textColor != null && ThemeSelector.decideFromText(textColor) != null) {
            shizukuDeferred?.cancel()
            return@coroutineScope HostColors(background = null, text = textColor)
        }

        val dark = shizukuDeferred?.await()
        if (textColor == null && dark == null) {
            null
        } else {
            HostColors(
                background = dark?.let { if (it) BLACK else WHITE },
                text = textColor,
            )
        }
    }

    private suspend fun queryTextColor(pkg: String): Int? {
        if (sdkInt < MIN_TEXT_APPEARANCE_SDK) return null
        val entry = PendingTextColor(pkg, CompletableDeferred())
        pendingTextColors.add(entry)
        return try {
            if (!requestTextAppearance()) return null
            withTimeoutOrNull(TEXT_COLOR_TIMEOUT_MS) {
                entry.deferred.await()
            }
        } finally {
            pendingTextColors.remove(entry)
        }
    }

    private suspend fun queryShizuku(pkg: String): Boolean? {
        for (attempt in SHIZUKU_RETRY_DELAYS_MS.indices) {
            val wait = SHIZUKU_RETRY_DELAYS_MS[attempt]
            if (wait > 0L) {
                delay(wait)
            }
            val result = withTimeoutOrNull(SHIZUKU_ATTEMPT_TIMEOUT_MS) {
                suspendCancellableCoroutine<Boolean?> { cont ->
                    shizukuDark(pkg) { dark ->
                        if (cont.isActive) {
                            cont.resume(dark)
                        }
                    }
                }
            }
            if (result != null) return result
        }
        return null
    }

    companion object {
        private const val MIN_TEXT_APPEARANCE_SDK = 34
        private const val TEXT_COLOR_TIMEOUT_MS = 300L
        private const val SHIZUKU_ATTEMPT_TIMEOUT_MS = 500L
        private val SHIZUKU_RETRY_DELAYS_MS = longArrayOf(0L, 120L, 300L)
        private const val BLACK = 0xFF000000.toInt()
        private const val WHITE = 0xFFFFFFFF.toInt()
    }
}
