/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu

import android.os.Handler
import android.os.Looper
import android.view.inputmethod.InputConnection
import com.osfans.trime.data.base.DataManager
import timber.log.Timber
import java.io.File
import java.util.concurrent.Executors

// 联想（试验）：上屏后按光标前的文字推荐接下来可能输入的词，列在候选栏，点按即上屏；开始打字或移动光标就收起。
// 推荐由守护进程算（nativePredict，走选错修正那条单独的连接，后台任务，不计入熔断）。
// 上屏后等光标更新再读光标前的文字，核对末尾就是刚上屏的文字才请求，免得用到宿主还没更新的旧文字。
// 点选推荐后先不收起：旧的一条留在候选栏（点按无效），新推荐算好后原地替换，免得候选栏先切回工具栏再切回来而闪一下；
// 确定没有新推荐（上文不符、没有可推荐的、开始打字或移动光标）时才收起，最多等 HOLD_MS。
// 统计只写数字（predict_stats.tsv：时间、事件、名次、词的字数、毫秒），不写文字。事件：
//   shown 列出推荐（名次为个数，毫秒为请求耗时）；none 没有可推荐的（上文不足、守护进程不在、超时等）；
//   chose 点了推荐（名次从 0 起）；typed 没点，但接着打出的就是某个推荐（名次从 0 起）；
//   missed 没点，接着打出的不是推荐里的词；dismissed 点了关闭。
object SuzuPredict {
    private const val COUNT = 8
    private const val BUDGET_MS = 1000 // 超过守护进程的 kMaxBudgetMs 会回退到默认打分时限
    private const val CONTEXT_MAX = SuzuAppContext.MAX_CHARS
    private const val HOLD_MS = 1200L // 略长于请求时限，兜底收起

    private val loaded =
        runCatching { System.loadLibrary("suzu_jni") }
            .onFailure { Timber.w("SuzuPredict: libsuzu_jni.so not loaded") }
            .isSuccess

    @JvmStatic
    private external fun nativePredict(ctx: ByteArray, k: Int, budgetMs: Int): Array<ByteArray>?

    private val main = Handler(Looper.getMainLooper())
    private val worker = Executors.newSingleThreadExecutor()
    private var blocked = false
    private var pending: String? = null       // 刚上屏、等光标更新后再请求的文字
    @Volatile private var gen = 0             // 任何变化（打字、光标、换输入框）都加一，结果回来时不一致就丢弃
    private var shownWords: List<String>? = null   // 列出过、还没判定结果的推荐：下一次上屏时判定 typed / missed
    private var holding = false               // 点选后旧推荐仍在显示、等下一轮结果
    private val holdTimeout = Runnable { hide() }

    /** 当前列出的推荐；变化时在主线程回调（null 表示收起） */
    var options: List<String>? = null
        private set
    var listener: ((List<String>?) -> Unit)? = null

    var inputConnection: () -> InputConnection? = { null }

    private fun enabled() = loaded && !blocked && SuzuFeatures.active(SuzuFeatures.Feature.Predict)

    /** 进入一个输入框（密码框、无痕模式等不推荐） */
    fun reset(block: Boolean) {
        blocked = block
        pending = null
        shownWords = null
        hide()
    }

    /** 收起键盘 */
    fun clear() = reset(blocked)

    /** 上屏（主线程）：先判定上一次的推荐有没有用上，再等光标更新后请求新的推荐 */
    fun onCommit(text: String) {
        shownWords?.let { words ->
            val i = words.indexOfFirst { text.startsWith(it) }
            if (i >= 0) diag("typed", i, words[i].length) else diag("missed", -1, text.length)
        }
        shownWords = null
        if (holding) gen++ else hide()   // 点选推荐引起的上屏：保持显示，等新推荐
        pending = if (enabled() && text.any { Character.UnicodeScript.of(it.code) == Character.UnicodeScript.HAN }) text else null
    }

    /** 开始打字（出现候选） */
    fun onTyping() = hide()

    /** 光标更新（主线程） */
    fun onSelection(selStart: Int, selEnd: Int, composing: Boolean, jumped: Boolean) {
        val text = pending
        pending = null
        if (jumped || composing || selStart != selEnd) {
            hide()
            return
        }
        if (text == null || !enabled()) {
            if (holding) hide()
            return
        }
        val g = ++gen
        val ic = inputConnection()
        if (ic == null) {
            if (holding) hide()
            return
        }
        worker.execute {
            if (g != gen) return@execute
            val before = runCatching { ic.getTextBeforeCursor(CONTEXT_MAX, 0)?.toString() }.getOrNull()
                ?.let { SuzuAppContext.tail(it, CONTEXT_MAX) }
            if (before == null || !before.endsWith(text)) {
                main.post { if (g == gen && holding) hide() }
                return@execute
            }
            val t0 = System.currentTimeMillis()
            val words = runCatching { nativePredict(before.toByteArray(), COUNT, BUDGET_MS) }.getOrNull()
                ?.map { String(it) }?.filter { it.isNotEmpty() }
            val ms = System.currentTimeMillis() - t0
            main.post {
                if (g != gen) return@post
                if (words.isNullOrEmpty()) {
                    diag("none", -1, 0, ms)
                    if (holding) hide()
                    return@post
                }
                diag("shown", words.size, 0, ms)
                endHold()
                shownWords = words
                options = words
                listener?.invoke(words)
            }
        }
    }

    /** 点了第 i 个推荐：上屏后照常触发下一轮联想 */
    fun choose(i: Int, commit: (String) -> Unit) {
        if (holding) return   // 显示的还是上一轮的推荐
        val w = options?.getOrNull(i) ?: return
        diag("chose", i, w.length)
        shownWords = null
        gen++
        if (options != null) {
            holding = true
            main.postDelayed(holdTimeout, HOLD_MS)
        }
        commit(w)
    }

    /** 点了关闭 */
    fun dismiss() {
        if (options != null) diag("dismissed", -1, 0)
        shownWords = null
        hide()
    }

    private fun endHold() {
        holding = false
        main.removeCallbacks(holdTimeout)
    }

    private fun hide() {
        endHold()
        gen++
        if (options != null) {
            options = null
            listener?.invoke(null)
        }
    }

    private fun diag(event: String, rank: Int, len: Int, ms: Long = -1) {
        val line = "${System.currentTimeMillis() / 1000}\t$event\t$rank\t$len\t$ms\n"
        worker.execute {
            runCatching { File(DataManager.userDataDir, "predict_stats.tsv").appendText(line) }
        }
    }
}
