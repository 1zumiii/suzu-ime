/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu

import com.osfans.trime.data.base.DataManager
import java.io.File
import java.util.concurrent.Executors

/**
 * 上文清空（ai_ctx_reset）的诊断记录（ime-230）。只在用户目录有 input_log.enabled 时记，只写数字，不写文字。
 * ctx_reset_diag.tsv 每行：毫秒时间戳、原因、是否在组字、光标起点变化量、选区长度、距输入法自己上次编辑的毫秒、
 * 距上次按键的毫秒、距上次清空的毫秒（第一次为 -1）。超过 1 MB 换成 .old。
 * 核心那边 input_log 的同一次 cut 事件记着清掉了什么（hl/tr/fc/pp），按时间对齐。
 */
object CtxResetDiag {
    const val START = 1 // 进入输入框
    const val RESTART = 2 // 同一输入框重启输入
    const val DELETE_MISMATCH = 3 // 退格落点与预计不符
    const val JUMP_TO_ZERO = 4 // 光标跳到 0
    const val JUMP = 5 // 光标跳动（不是自己 500 ms 内的编辑）
    const val SELECTION = 6 // 出现非空选区
    const val DELETE_UNKNOWN = 7 // 退格时不知道光标或上文

    private const val FILE = "ctx_reset_diag.tsv"
    private const val MAX_BYTES = 1L shl 20
    private val worker = Executors.newSingleThreadExecutor()
    private var lastResetAt = -1L

    fun line(reason: Int, composing: Boolean, deltaStart: Int, selLen: Int, msOwnEdit: Long, msKey: Long, sinceLast: Long, wallMs: Long): String =
        listOf(wallMs, reason, if (composing) 1 else 0, deltaStart, selLen, msOwnEdit, msKey, sinceLast).joinToString("\t") + "\n"

    fun record(reason: Int, composing: Boolean, deltaStart: Int, selLen: Int, msOwnEdit: Long, msKey: Long, now: Long) {
        val sinceLast = if (lastResetAt < 0) -1 else now - lastResetAt
        lastResetAt = now
        val text = line(reason, composing, deltaStart, selLen, msOwnEdit, msKey, sinceLast, System.currentTimeMillis())
        worker.execute {
            runCatching {
                val dir = DataManager.userDataDir
                if (!File(dir, "input_log.enabled").exists()) return@runCatching
                val f = File(dir, FILE)
                if (f.length() > MAX_BYTES) f.renameTo(File(dir, "$FILE.old"))
                f.appendText(text)
            }
        }
    }
}
