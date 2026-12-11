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

// 选错修正（试验），两种入口：
// 1. 光标换词：用户把光标点到一个词上（词首或词中，即光标后的词），候选栏列出它的同音候选，按整句分从高到低排，
//    点哪个就把原词整段换成哪个。判断“是不是选错了”交给用户，模型只负责排序，所以没有门槛。
//    最近整段选过的词用选词时记下的同页候选；其他文字（以前打的、粘贴的）由原生管线查词库找出词和同音词。
// 2. 自动提示：句子里每个整段选的词，停顿时补上右侧已打的文字，给原词与同页候选打整句分，
//    停顿时间在设置页调整（默认 1.5 秒，见 SuzuFeatures.fixPauseMs）。某个候选比原词高出门槛时在工具栏提示“A → B”，点了才替换。选了 AI 改过的首位的词选错率高，用较低的门槛。
// 记录来源：管线在选词时把“所选词与同页候选”登记到 librime_jni.so 里的客户端（fix_note），这里在上屏时按上屏文字领取（nativeTake）。
// 打分：nativeScore 经单独的连接请求守护进程，各字对数概率之和；整句分 = score(左文 → X) + score(左文 + X → 右文)。
// 文字只在内存里；统计只写数字（fix_stats.tsv：时间、事件、分差 ×10、原词字数、右文字数、类别 1 = AI 改过的首位、
// 名次、列出候选前等打分的毫秒数），不写日志。
// 事件：take 上屏时领到候选，pick 在输入框里定位到原词，check 打完分（不论是否过门槛），fail 打分失败，
//       shown 显示提示，accepted 采纳，ignored 忽略，stale 点了但文字已变；
//       offer 光标换词列出候选（分差为排第一的候选比原词），chose 换了词（分差为所选比原词，名次从 0 起），
//       short_ctx 词在句首、上文不足 2 个字，不打分；no_cands 同页候选都不在词表里，不打分；
//       fail 只剩守护进程不在、超时或 AI 关闭等真正的打分失败；
//       unchosen 列出后没换；lookup 词库查到了光标处的词，lookup_none 没查到，lookup_timeout 原生管线没有及时回应。
object SuzuFix {
    const val THRESHOLD = 8.0
    const val THRESHOLD_AI = 5.0          // 选了 AI 改过的首位
    private const val BUDGET_MS = 300
    private const val LEFT_MAX = 30
    private const val RIGHT_MAX = 20
    private const val SPAN_MAX = 40       // 自动提示：原词起点到光标最多这么多字，再远就不查了
    private const val KEEP = 8            // 最多记最近这么多个选词
    private const val PER_PAUSE = 4       // 每次停顿最多查这么多个（从最近的起）
    private const val READ_MAX = 200      // 光标换词：光标前后各读这么多字来核对位置
    private const val LOOKUP_SPAN = 6     // 词库查询：光标前后各交给原生管线这么多字
    private const val LOOKUP_WAIT_MS = 500
    private const val OPTIONS_MAX = 8     // 候选栏最多列这么多个
    private const val SHOW_MIN = 3        // 至少列这么多个，分数再低也列
    private const val HIDE_BELOW = -8.0   // 比原文的整句分低这么多就不列（暂定：离线评估里约三成真选错时正确答案分更低，门槛不能太严）
    private const val TOTAL_MS = 1500L    // 光标换词一次查询（查词库、打分）共用的期限，过期不再发新请求，结果作废
    private const val STALE_HIDE_MS = 300L // 光标跳动后旧候选最多留这么久，新结果还没出来就先收起

    class Pick(var start: Int, var word: String, var cands: List<String>, val aiChanged: Boolean) {
        val threshold get() = if (aiChanged) THRESHOLD_AI else THRESHOLD
        var scoredRight: String? = null   // 上次打分时的右文：没变就不再打分
        var dismissed = false             // 提示过而没采纳、或已换过词：不再自动提示
        val end get() = start + word.length

        // 停顿时打过的整句分（键为左文与右文）：光标点回这个词时直接用，不用等打分
        @Volatile var cache: Pair<String, Map<String, Double>>? = null
    }

    // right 是打分用的右文（截到第一个词表外的字符为止），tail 是原词后面到光标的全部文字，替换时用它核对和拼接
    class Suggestion(val pick: Pick, val best: String, val right: String, val tail: String, val cursor: Int, val margin: Double)

    /**
     * 光标换词：options 已按整句分从高到低排好；margins 为各候选比原词高多少（打不了分时为 null）。
     * 多种长度混排时 optPicks 给出每个候选替换的范围，为空表示都替换 pick。
     */
    class Choices(
        val pick: Pick,
        val options: List<String>,
        val margins: List<Double>?,
        val rightLen: Int,
        val cursor: Int,
        val optPicks: List<Pick> = emptyList(),
    )

    private val loaded =
        runCatching { System.loadLibrary("rime_jni") }
            .onFailure { Timber.w("SuzuFix: librime_jni.so not loaded") }
            .isSuccess

    @JvmStatic
    private external fun nativeTake(word: ByteArray): Array<ByteArray>?

    @JvmStatic
    private external fun nativeLookupPut(text: ByteArray, cursor: Int): Long

    @JvmStatic
    private external fun nativeLookupWait(id: Long, timeoutMs: Int): Array<ByteArray>?

    @JvmStatic
    private external fun nativeScore(ctx: ByteArray, cands: Array<ByteArray>, budgetMs: Int): DoubleArray?

    private val main = Handler(Looper.getMainLooper())
    private val worker = Executors.newSingleThreadExecutor()
    // 光标换词读宿主文字专用：不在主线程上同步读，也不排在打分后面
    private val reader = Executors.newSingleThreadExecutor()
    private val picks = ArrayDeque<Pick>()
    private var pendingCommit: Pair<String, List<String>>? = null   // 第一项为类别 "1"/"0"，其后为候选
    private var blocked = false
    private var cursor = -1
    @Volatile private var gen = 0         // 任何变化（光标、打字、换输入框）都加一，打分结果回来时不一致就丢弃（后台线程也读）

    /** 当前的提示；变化时在主线程回调（null 表示收起） */
    var current: Suggestion? = null
        private set
    var listener: ((Suggestion?) -> Unit)? = null

    /** 当前列出的光标换词候选；变化时在主线程回调（null 表示收起） */
    var choices: Choices? = null
        private set
    var choicesListener: ((Choices?) -> Unit)? = null
    private var viewShown = false         // 候选栏正显示换词候选（光标跳动后可能已作废，等新结果替换）

    var inputConnection: () -> InputConnection? = { null }

    /** 通知原生管线处理词库查询（由输入法服务设为在 Rime 线程上设运行时开关 suzu_fix_lookup） */
    var requestLookup: () -> Unit = {}

    private val check = Runnable { runCheck() }
    private val staleHide = Runnable { hideStale() }

    // Suzu 词表里的字符。词表外的字符（句号、问号、数字、英文等）会让守护进程把整段记成无效分（-1e12），
    // 所以右文截到第一个词表外的字符为止，原词与候选含词表外字符的不比较。读不到词表时不截，靠分数检查兜底。
    // 下载、更换或删除模型后词表会变，所以按文件的修改时间和大小判断是否重读。读盘放在后台线程，读完之前沿用旧词表（没有就不截）
    @Volatile private var vocabSet: Set<String>? = null
    @Volatile private var vocabStamp: Long? = null
    private val vocab: Set<String>?
        get() {
            val f = File(DataManager.userDataDir, "suzu.vocab.txt")
            val stamp = if (f.isFile) f.lastModified() * 31 + f.length() else -1L
            if (stamp != vocabStamp) {
                vocabStamp = stamp
                if (stamp == -1L) {
                    vocabSet = null
                } else {
                    worker.execute {
                        val set = runCatching { f.readLines().map { it.substringBefore('\t') }.toHashSet() }.getOrNull()
                        if (vocabStamp == stamp) vocabSet = set
                    }
                }
            }
            return vocabSet
        }
    private const val INVALID = -1e11

    private fun inVocab(t: String): Boolean {
        val v = vocab ?: return true
        var i = 0
        while (i < t.length) {
            val n = Character.charCount(t.codePointAt(i))
            if (t.substring(i, i + n) !in v) return false
            i += n
        }
        return true
    }

    private fun vocabPrefix(t: String): String {
        val v = vocab ?: return t
        var i = 0
        while (i < t.length) {
            val n = Character.charCount(t.codePointAt(i))
            if (t.substring(i, i + n) !in v) break
            i += n
        }
        return t.substring(0, i)
    }

    // 收起键盘：只清状态，不动屏蔽。同一个密码框再弹出键盘时系统只回调 onStartInputView，不会重新判断
    fun clear() = reset(blocked)

    // 进入一个输入框（密码框、无痕模式等不查）
    fun reset(block: Boolean) {
        blocked = block
        picks.clear()
        pendingCommit = null
        cursor = -1
        cancel()
    }

    // 上屏（主线程）：原生管线登记过的词与上屏文字相同才领取，等光标更新后定位
    fun onCommit(text: String) {
        pendingCommit = null
        if (!loaded || blocked || text.isEmpty()) return
        val cs = runCatching { nativeTake(text.toByteArray()) }.getOrNull() ?: return
        if (cs.size < 2) return
        pendingCommit = text to cs.map { String(it) }
        diag("take", 0.0, text.length, 0, cs[0].contentEquals("1".toByteArray()))
    }

    // 开始打字（出现候选）：收起提示、取消计时
    fun onTyping() = cancel()

    // 光标更新（主线程）。jumped：用户点击或拖动了光标（不是输入法自己的编辑）
    fun onSelection(selStart: Int, selEnd: Int, composing: Boolean, jumped: Boolean) {
        // 有的应用会重复报告同一个光标位置：什么都没变，就别收起刚列出的候选
        if (!jumped && !composing && selStart == selEnd && selStart == cursor && pendingCommit == null) return
        // 光标跳动时先不收起候选栏：等新的候选出来直接替换，没有可列的再收起（先收起会露出一帧工具栏，看着像闪）
        cancel(keepView = jumped)
        cursor = if (selStart == selEnd && !composing) selStart else -1
        if (cursor < 0 || !loaded || blocked) {
            hideStale()
            return
        }
        pendingCommit?.let { (w, cs) ->
            pendingCommit = null
            val start = cursor - w.length
            val ic = inputConnection()
            val before = runCatching { ic?.getTextBeforeCursor(w.length, 0)?.toString() }.getOrNull()
            if (start >= 0 && before == w) {
                // 在中间补字时，同一位置可能还留着旧记录
                picks.removeAll { it.start < cursor && it.end > start }
                val p = Pick(start, w, cs.drop(1), cs[0] == "1")
                picks.addLast(p)
                diag("pick", 0.0, w.length, 0, p.aiChanged)
                while (picks.size > KEEP) picks.removeFirst()
            }
        }
        if (jumped && SuzuFeatures.active(SuzuFeatures.Feature.CursorSwap)) {
            if (offerChoices()) return
            hideStale()
        }
        scheduleHint()
    }

    // 位置可能已经不对（之前的文字改过），打分前按文字核对；这里只决定要不要等停顿
    private fun scheduleHint() {
        if (SuzuFeatures.active(SuzuFeatures.Feature.FixHint) &&
            picks.any { !it.dismissed && it.end <= cursor && cursor - it.start <= SPAN_MAX }
        ) {
            main.postDelayed(check, SuzuFeatures.fixPauseMs)
        }
    }

    private fun cancel(keepView: Boolean = false) {
        gen++
        main.removeCallbacks(check)
        if (current != null) {
            current?.let { it.pick.dismissed = true; stat("ignored", it) }
            current = null
            listener?.invoke(null)
        }
        if (choices != null) {
            choices?.let { diag("unchosen", 0.0, it.pick.word.length, it.rightLen, it.pick.aiChanged) }
            choices = null
        }
        main.removeCallbacks(staleHide)
        if (keepView) main.postDelayed(staleHide, STALE_HIDE_MS) else hideStale()
    }

    // 候选栏还显示着已经作废的换词候选：收起
    private fun hideStale() {
        if (choices == null && viewShown) {
            viewShown = false
            choicesListener?.invoke(null)
        }
    }

    // 异步打分或查词库的结果回到主线程：还是同一次光标位置才显示，没有可列的就收起旧的
    private fun finish(g: Int, cur: Int, result: Choices?, t0: Long) {
        main.post {
            if (gen != g || cursor != cur) return@post
            if (result != null) showChoices(result, System.currentTimeMillis() - t0) else hideStale()
        }
    }

    // 读光标前后的文字，返回 (文字, 文字起点在输入框里的位置)
    private fun around(ic: InputConnection, cur: Int, before: Int, after: Int): Pair<String, Int>? {
        val b = runCatching { ic.getTextBeforeCursor(before, 0)?.toString() }.getOrNull() ?: return null
        val a = if (after > 0) runCatching { ic.getTextAfterCursor(after, 0)?.toString() }.getOrNull() ?: "" else ""
        return (b + a) to (cur - b.length)
    }

    private fun matches(p: Pick, text: String, base: Int): Boolean {
        val off = p.start - base
        return off >= 0 && off + p.word.length <= text.length && text.regionMatches(off, p.word, 0, p.word.length)
    }

    // 光标点到最近选过的词上：词首正好在光标处（光标后的词）优先，其次光标在词中；光标前的词不算，
    // 免得在句末接着打字时被打扰
    // 没有选词记录（以前打的、粘贴的文字）时改查词库，见 lookupChoices
    // 宿主文字在 reader 线程上读，读完回主线程再按选词记录决定怎么查；作废（gen 变了）的直接丢弃
    private fun offerChoices(): Boolean {
        val cur = cursor
        val ic = inputConnection() ?: return false
        val g = gen
        val deadline = SwapDeadline(TOTAL_MS)
        reader.execute {
            if (gen != g || deadline.expired()) return@execute
            val got = around(ic, cur, READ_MAX, READ_MAX)
            main.post {
                if (gen != g || cursor != cur) return@post
                if (got == null || !offerWith(got.first, got.second, cur, g, deadline)) {
                    hideStale()
                    scheduleHint()   // 光标处没有可换的词：与原先同步判断时一样，照常等停顿提示
                }
            }
        }
        return true
    }

    // 主线程：已读到光标前后的文字。返回 false 表示没有可查的，调用方收起旧候选
    private fun offerWith(text: String, base: Int, cur: Int, g: Int, deadline: SwapDeadline): Boolean {
        val near = picks.filter { it.start <= cur && cur < it.end }
        val valid = near.filter { matches(it, text, base) }
        picks.removeAll { it in near && it !in valid }
        val p = valid.lastOrNull { it.start == cur } ?: valid.lastOrNull() ?: return lookupChoices(text, base, cur, g, deadline)
        val off = p.start - base
        val left = text.substring(maxOf(0, off - LEFT_MAX), off)
        val right = vocabPrefix(text.substring(off + p.word.length).take(RIGHT_MAX))
        val others = p.cands.filter { it != p.word }
        val splittable = p.word.length > 1   // 词的一部分也能单独换，要多查一次词库
        if (others.isEmpty() && !splittable) return false
        val all = listOf(p.word) + others
        val key = cacheKey(left, right)
        val hit = p.cache?.takeIf { it.first == key }?.second?.takeIf { m -> all.all { it in m } }
        if (hit != null && !splittable) {
            showChoices(rank(p, others, DoubleArray(all.size) { hit.getValue(all[it]) }, right.length, cur), 0)
            return true
        }
        val t0 = System.currentTimeMillis()
        val alive = { gen == g && !deadline.expired() }
        worker.execute {
            if (!alive()) return@execute finish(g, cur, null, t0)
            val tot = hit?.let { m -> DoubleArray(all.size) { m.getValue(all[it]) } }
                ?: if (inVocab(p.word)) scoreAll(left, right, all, alive, deadline) else null
            // 作废或过期而没打完：整次放弃，不列半截结果
            if (tot == null && !alive()) return@execute finish(g, cur, null, t0)
            if (tot != null) p.cache = key to all.indices.associate { all[it] to tot[it] }
            var c = rank(p, others, tot, right.length, cur)
            if (splittable) {
                val w = lookupWindow(text, base, cur)
                val spans = w?.let { lookup(it.first, it.second, deadline) }?.let { spansOf(it, it0 = w.first) } ?: emptyList()
                c = merge(listOf(c) + spans.filter { w!!.third + base + it.start != p.start || it.word != p.word }
                    .mapNotNull { scoreSpan(base + w!!.third + it.start, it.word, it.cands, text, base, cur, g, deadline) },
                    text, base, cur)
            }
            finish(g, cur, c.takeIf { it.options.isNotEmpty() && gen == g }, t0)
        }
        return true
    }

    // 词库查询：把光标前后各几个字交给原生管线（运行时开关通知），由它找出光标处各种长度的词和同音词，
    // 再与选词记录一样打整句分、排序。这样的词不记进 picks，也不自动提示。
    private fun lookupChoices(text: String, base: Int, cur: Int, g: Int, deadline: SwapDeadline): Boolean {
        val w = lookupWindow(text, base, cur) ?: return false
        val t0 = System.currentTimeMillis()
        worker.execute { finish(g, cur, lookupWork(w.first, w.second, text, base, w.third, cur, g, t0, deadline), t0) }
        return true
    }

    // 光标前后各 LOOKUP_SPAN 个字：(文字, 光标在其中的字数位置, 文字在 text 里的起点)；没有汉字时返回 null
    private fun lookupWindow(text: String, base: Int, cur: Int): Triple<String, Int, Int>? {
        val k = cur - base
        if (k < 0 || k > text.length) return null
        var ws = maxOf(0, k - LOOKUP_SPAN)
        var we = minOf(text.length, k + LOOKUP_SPAN)
        if (ws > 0 && Character.isLowSurrogate(text[ws])) ws++   // 别切开代理对
        if (we < text.length && Character.isLowSurrogate(text[we])) we--
        val win = text.substring(ws, we)
        if (win.none { it in '\u4e00'..'\u9fff' }) return null
        return Triple(win, win.codePointCount(0, k - ws), ws)
    }

    // 后台线程：交给原生管线查，返回 [起点, 终点, 原词, 同音词…]；没找到时为空，超时返回 null
    private fun lookup(win: String, kc: Int, deadline: SwapDeadline): List<String>? {
        val wait = deadline.budget(LOOKUP_WAIT_MS)
        if (wait <= 0) return null
        val id = runCatching { nativeLookupPut(win.toByteArray(), kc) }.getOrNull() ?: return null
        requestLookup()
        return runCatching { nativeLookupWait(id, wait) }.getOrNull()?.map { String(it) }
    }

    private class Span(val start: Int, val word: String, val cands: List<String>)

    // 查询结果 [起点, 终点, 原词, 同音词…] 拆成各段（起点是 UTF-16 下标，相对 win）。第一段之外的候选带前缀 \\x01起点:终点:，
    // 起点、终点都是字数
    private fun spansOf(r: List<String>, it0: String): List<Span> {
        if (r.size < 4) return emptyList()
        val groups = LinkedHashMap<Pair<Int, Int>, MutableList<String>>()
        val first = (r[0].toIntOrNull() ?: return emptyList()) to (r[1].toIntOrNull() ?: return emptyList())
        groups[first] = mutableListOf()
        for (x in r.drop(3)) {
            if (x.startsWith("\u0001")) {
                val a = x.substring(1).split(":", limit = 3)
                if (a.size != 3) continue
                val k = (a[0].toIntOrNull() ?: continue) to (a[1].toIntOrNull() ?: continue)
                groups.getOrPut(k) { mutableListOf() }.add(a[2])
            } else {
                groups.getValue(first).add(x)
            }
        }
        return groups.mapNotNull { (k, cs) ->
            val s = runCatching { it0.offsetByCodePoints(0, k.first) }.getOrNull() ?: return@mapNotNull null
            val e = runCatching { it0.offsetByCodePoints(0, k.second) }.getOrNull() ?: return@mapNotNull null
            val w = it0.substring(s, e)
            val others = cs.filter { it != w }
            if (others.isEmpty()) null else Span(s, w, others)
        }
    }

    // 后台线程：查词库、打分；查不到或作废时返回 null
    private fun lookupWork(
        win: String, kc: Int, text: String, base: Int, ws: Int, cur: Int, g: Int, t0: Long, deadline: SwapDeadline,
    ): Choices? {
        run {
            if (gen != g || deadline.expired()) return null
            val r = lookup(win, kc, deadline)
            if (r == null || r.size < 4) {
                diag(if (r == null) "lookup_timeout" else "lookup_none", 0.0, 0, 0, false, ms = System.currentTimeMillis() - t0)
                return null
            }
            val spans = spansOf(r, win)
            if (spans.isEmpty()) return null
            diag("lookup", 0.0, spans.first().word.length, 0, false, ms = System.currentTimeMillis() - t0)
            val groups = spans.mapNotNull { scoreSpan(base + ws + it.start, it.word, it.cands, text, base, cur, g, deadline) }
            if (groups.isEmpty()) return null
            return merge(groups, text, base, cur).takeIf { it.options.isNotEmpty() }
        }
    }

    // 后台线程：给一段文字（输入框位置 start）的同音候选打整句分；作废或过期而没打完时返回 null（这一段不列）
    private fun scoreSpan(
        start: Int, word: String, cands: List<String>, text: String, base: Int, cur: Int, g: Int, deadline: SwapDeadline,
    ): Choices? {
        val alive = { gen == g && !deadline.expired() }
        if (!alive()) return null
        val p = Pick(start, word, cands, false).apply { dismissed = true }
        val off = start - base
        val left = text.substring(maxOf(0, off - LEFT_MAX), off)
        val right = vocabPrefix(text.substring(off + word.length).take(RIGHT_MAX))
        val tot = if (inVocab(word)) scoreAll(left, right, listOf(word) + cands, alive, deadline) else null
        if (tot == null && !alive()) return null
        return rank(p, cands, tot, right.length, cur)
    }

    // 各段的候选合到一起：不预先判断光标处是词还是单字，统一比“换了之后整句分比原文高多少”。
    // 替换后整段文字相同的（如“天气→天起”和“气→起”）只留替换范围小的；明显变差的不列，但至少留 SHOW_MIN 个
    private fun merge(groups: List<Choices>, text: String, base: Int, cur: Int): Choices {
        class Opt(val word: String, val pick: Pick, val margin: Double?, val result: String)
        val opts = groups.flatMap { c ->
            val off = c.pick.start - base
            c.options.mapIndexed { i, w ->
                Opt(w, c.pick, c.margins?.get(i), text.substring(0, off) + w + text.substring(off + c.pick.word.length))
            }
        }.groupBy { it.result }.values.map { same -> same.minByOrNull { it.pick.word.length }!! }
        // 有一段打不了分时不比较分数，按查到的顺序列
        val scored = opts.all { it.margin != null }
        val sorted = if (scored) opts.sortedByDescending { it.margin!! } else opts
        val shown = (if (scored) sorted.filterIndexed { i, o -> i < SHOW_MIN || o.margin!! >= HIDE_BELOW } else sorted).take(OPTIONS_MAX)
        val first = groups.first()
        return Choices(
            first.pick,
            shown.map { it.word },
            if (scored) shown.map { it.margin!! } else null,
            first.rightLen,
            cur,
            shown.map { it.pick },
        )
    }

    private fun cacheKey(left: String, right: String) = left + "\u0001" + right

    // tot 的第 0 项是原词，其后与 others 同序
    private fun rank(p: Pick, others: List<String>, tot: DoubleArray?, rightLen: Int, cur: Int): Choices =
        if (tot == null || tot[0] == Double.NEGATIVE_INFINITY) {
            Choices(p, others, null, rightLen, cur)   // 打不了分：按原来的页内顺序
        } else {
            val order = others.indices.sortedByDescending { tot[it + 1] }
            Choices(p, order.map { others[it] }, order.map { tot[it + 1] - tot[0] }, rightLen, cur)
        }

    private fun showChoices(c: Choices, waitMs: Long) {
        choices = c
        viewShown = true
        diag("offer", c.margins?.firstOrNull() ?: 0.0, c.pick.word.length, c.rightLen, c.pick.aiChanged, ms = waitMs)
        choicesListener?.invoke(c)
    }

    /**
     * 点了光标换词的第 i 个候选：在 reader 线程上核对原词还在原处，回主线程后光标没动才整段替换
     * （replace(光标前删几个, 光标后删几个, 新词)）。返回 true 只表示已受理，不表示已经替换
     */
    fun choose(i: Int, replace: (Int, Int, String) -> Boolean): Boolean {
        val c = choices ?: return false
        choices = null
        hideStale()
        val p = c.optPicks.getOrNull(i) ?: c.pick
        val word = c.options.getOrNull(i) ?: return false
        val margin = c.margins?.getOrNull(i) ?: 0.0
        val ic = inputConnection() ?: return false
        val cur = cursor
        if (cur != c.cursor) {
            diag("stale", margin, p.word.length, c.rightLen, p.aiChanged, i)
            return false
        }
        val g = gen
        reader.execute {
            val got = if (gen == g) around(ic, cur, READ_MAX, READ_MAX) else null
            main.post { replaceChecked(c, p, word, margin, i, got, cur, g, replace) }
        }
        return true
    }

    // 主线程：读到的文字里原词还在原处、光标与 gen 都没变，且原词跨过或紧挨光标，才替换
    private fun replaceChecked(
        c: Choices, p: Pick, word: String, margin: Double, i: Int, got: Pair<String, Int>?, cur: Int, g: Int,
        replace: (Int, Int, String) -> Boolean,
    ) {
        if (gen != g || cursor != cur || got == null || !matches(p, got.first, got.second) || p.start > cur || cur > p.end) {
            if (got != null && !matches(p, got.first, got.second)) picks.remove(p)
            diag("stale", margin, p.word.length, c.rightLen, p.aiChanged, i)
            return
        }
        val old = p.word
        val oldEnd = p.end
        if (!replace(cur - p.start, oldEnd - cur, word)) {
            diag("stale", margin, p.word.length, c.rightLen, p.aiChanged, i)
            return
        }
        // 换过的词仍然可以再换（原词放回候选里），后面记录的位置跟着移动
        val delta = word.length - old.length
        for (q in picks) if (q !== p && q.start >= oldEnd) q.start += delta
        p.word = word
        p.cands = p.cands.map { if (it == word) old else it }
        p.dismissed = true
        p.scoredRight = null
        diag("chose", margin, old.length, c.rightLen, p.aiChanged, i)
    }

    private class Job(val pick: Pick, val left: String, val right: String, val tail: String)

    private fun runCheck() {
        val g = gen
        val cur = cursor
        if (cur < 0) return
        val ic = inputConnection() ?: return
        val before = runCatching { ic.getTextBeforeCursor(SPAN_MAX + LEFT_MAX, 0)?.toString() }.getOrNull() ?: return
        val base = cur - before.length
        val jobs = mutableListOf<Job>()
        for (p in picks.toList().asReversed()) {
            if (p.dismissed || p.end > cur || p.start < base) continue   // 光标后面的、太远的不查（也不删，光标换词还要用）
            val off = p.start - base
            if (!matches(p, before, base)) {
                picks.remove(p)   // 前面的文字改过了，位置对不上
                continue
            }
            val tail = before.substring(off + p.word.length)
            val right = vocabPrefix(tail.take(RIGHT_MAX))
            if (right.isEmpty() || right == p.scoredRight || !inVocab(p.word)) continue
            p.scoredRight = right
            // 同页候选里没有词表内的词：没有可比的对象，单独记 no_cands
            if (p.cands.none { it != p.word && inVocab(it) }) {
                diag("no_cands", 0.0, p.word.length, right.length, p.aiChanged)
                continue
            }
            val left = before.substring(maxOf(0, off - LEFT_MAX), off)
            // 守护进程要求上文至少 2 个字，句首的词打不了分：单独记 short_ctx，不算打分失败
            if (left.codePointCount(0, left.length) < 2) {
                diag("short_ctx", 0.0, p.word.length, right.length, p.aiChanged)
                continue
            }
            jobs += Job(p, left, right, tail)
            if (jobs.size >= PER_PAUSE) break
        }
        if (jobs.isEmpty()) return
        worker.execute {
            var best: Suggestion? = null
            for (j in jobs) {
                if (gen != g) return@execute
                val s = score(j, cur) { gen == g }
                if (s == null) {
                    if (gen == g) diag("fail", 0.0, j.pick.word.length, j.right.length, j.pick.aiChanged)
                    continue
                }
                diag("check", s.margin, j.pick.word.length, j.right.length, j.pick.aiChanged)
                // 多个都过门槛时取超出门槛最多的
                if (s.margin > j.pick.threshold &&
                    (best == null || s.margin - j.pick.threshold > best.margin - best.pick.threshold)
                ) {
                    best = s
                }
            }
            val found = best ?: return@execute
            main.post {
                if (gen != g || cursor != cur) return@post
                current = found
                stat("shown", found)
                listener?.invoke(found)
            }
        }
    }

    // 后台线程：各词的整句分（右文为空时只有左文这一段）。词表外或无效的记为负无穷；整体失败返回 null
    // deadline 不为空时（光标换词）每次请求前查 alive 与期限，打分时限用剩余时间；为空时（自动提示）照旧
    private fun scoreAll(
        left: String, right: String, all: List<String>, alive: () -> Boolean, deadline: SwapDeadline? = null,
    ): DoubleArray? {
        val ok = all.map { inVocab(it) }
        val idx = all.indices.filter { ok[it] }
        if (idx.size < 2) return null
        fun budget(): Int = deadline?.budget(BUDGET_MS) ?: BUDGET_MS
        if (!alive()) return null
        val b0 = budget()
        if (b0 <= 0) return null
        val s0 = nativeScore(left.toByteArray(), idx.map { all[it].toByteArray() }.toTypedArray(), b0) ?: return null
        val tot = DoubleArray(all.size) { Double.NEGATIVE_INFINITY }
        val pad = if (right == "的") "了" else "的"
        for ((k, i) in idx.withIndex()) {
            if (!alive()) return null
            if (s0[k] <= INVALID) continue
            var r = 0.0
            if (right.isNotEmpty()) {
                val b = budget()
                if (b <= 0) return null
                val rs = nativeScore((left + all[i]).toByteArray(), arrayOf(right.toByteArray(), pad.toByteArray()), b)
                    ?: return null
                if (rs[0] <= INVALID) return null
                r = rs[0]
            }
            tot[i] = s0[k] + r
        }
        return tot
    }

    // 后台线程：原词与候选的整句分，返回最高的候选（分差可能为负）
    private fun score(j: Job, cur: Int, alive: () -> Boolean): Suggestion? {
        val all = listOf(j.pick.word) + j.pick.cands.filter { it != j.pick.word && inVocab(it) }
        val tot = scoreAll(j.left, j.right, all, alive) ?: return null
        j.pick.cache = cacheKey(j.left, j.right) to all.indices.associate { all[it] to tot[it] }
        if (tot[0] == Double.NEGATIVE_INFINITY) return null
        // 自动提示只比前 4 个候选（离线评估就是这么定的门槛），8 个全打分是为了光标换词的缓存
        var bi = 1
        for (i in 2 until minOf(all.size, 5)) if (tot[i] > tot[bi]) bi = i
        if (tot[bi] == Double.NEGATIVE_INFINITY) return null
        return Suggestion(j.pick, all[bi], j.right, j.tail, cur, tot[bi] - tot[0])
    }

    /** 点了提示：核对光标前的文字仍是“原词 + 后面到光标的文字”，再整段替换。返回是否替换了 */
    fun accept(replace: (Int, String) -> Boolean): Boolean {
        val s = current ?: return false
        current = null
        listener?.invoke(null)
        val ic = inputConnection()
        val want = s.pick.word + s.tail
        val now = runCatching { ic?.getTextBeforeCursor(want.length, 0)?.toString() }.getOrNull()
        if (cursor != s.cursor || now != want) {
            stat("stale", s)
            return false
        }
        picks.remove(s.pick)
        val ok = replace(want.length, s.best + s.tail)
        stat(if (ok) "accepted" else "stale", s)
        return ok
    }

    /** 点了关闭 */
    fun dismiss() = cancel()

    private fun stat(event: String, s: Suggestion) = diag(event, s.margin, s.pick.word.length, s.right.length, s.pick.aiChanged)

    private fun diag(event: String, margin: Double, wordLen: Int, rightLen: Int, aiChanged: Boolean, rank: Int = -1, ms: Long = -1) {
        val cls = if (aiChanged) 1 else 0
        val m = if (margin.isFinite()) Math.round(margin * 10) else -9999
        val line = "${System.currentTimeMillis() / 1000}\t$event\t$m\t$wordLen\t$rightLen\t$cls\t$rank\t$ms\n"
        worker.execute {
            runCatching { File(DataManager.userDataDir, "fix_stats.tsv").appendText(line) }
        }
    }
}
