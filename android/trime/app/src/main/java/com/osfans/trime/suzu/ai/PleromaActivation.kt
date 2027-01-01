/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.ai

import android.os.Handler
import android.os.Looper
import com.osfans.trime.util.appContext

/**
 * 联合推理组合的启用规则，设置页（PleromaPrefs）和首次引导（SetupFragment）共用。
 *
 * - 资产齐全时直接写入核心，写入成功后才重载推理服务。
 * - 缺资产时由 [PleromaDownloads] 下载，这里只记着用户当前要用的组合（意图）。下载完成时，
 *   只有当前意图仍是“下载并使用”且资产已齐，才写入并重载。
 * - 汇流只差精排模型没下完时，先启用已到位的两个模型，重试时只下载精排模型。
 * - 下载期间切回单模型、改选别的组合、直接启用了已下载的组合，旧意图都作废。
 *   过期的下载照样留下已下载的文件，但不覆盖新的选择。
 *
 * 界面的确认、提示和主题更新仍由两处界面各自负责，结果经 onSettled 回到主线程。
 */
class PleromaActivation(
    private val library: () -> PleromaCore.Library?,
    private val write: (Combination) -> PleromaCore.Result,
    private val reload: () -> Unit,
    /** 开始下载缺失的模型；返回是否开始。onFinish 在下载结束时调用（成功为 true，失败或停止为 false），线程不限 */
    private val download: (missing: List<PleromaCore.Model>, onFinish: (Boolean) -> Unit) -> Boolean,
    /** 切到主线程执行 */
    private val post: (() -> Unit) -> Unit,
) {
    /** [henosis] 为 true 时是汇流：两个模型之上再加精排模型 */
    data class Combination(val a: String, val b: String, val weightA: Double, val henosis: Boolean = false) {
        fun sameModels(other: Combination) = a == other.a && b == other.b && henosis == other.henosis
    }

    sealed interface Outcome {
        /** 已写入核心并已安排重载 */
        data class Applied(val combination: Combination) : Outcome

        /** 核心拒绝写入，原因在 result 里 */
        data class Failed(val result: PleromaCore.Result) : Outcome

        /** 缺资产，已记下组合，等用户确认下载 */
        data class NeedsDownload(val missing: List<PleromaCore.Model>) : Outcome

        /** 已开始下载，完成后经 onSettled 回报 */
        data object Downloading : Outcome

        /** 缺资产但没有开始下载（有模型不能下载，或另一个下载还没结束）。意图仍保留，资产齐了会照常启用 */
        data object NotStarted : Outcome

        /** 下载结束时用户已改了选择：文件留下，选择不写入 */
        data object Superseded : Outcome

        /** 下载失败或被停止；意图不再等待下载，重试需要重新确认 */
        data object DownloadFailed : Outcome
    }

    private class Intent(
        @Volatile var combination: Combination,
        /** true：用户确认过“下载并使用”，资产齐了就启用；false：只是选中，尚未确认下载 */
        @Volatile var armed: Boolean,
        val onSettled: (Outcome) -> Unit,
    )

    private var pending: Intent? = null

    /** 当前等待下载的组合（含尚未确认下载的选择）；没有时为 null */
    val pendingCombination: Combination? get() = synchronized(this) { pending?.combination }

    /** 组合里还没下载的模型；名录里找不到的模型不算缺失，交给核心校验 */
    fun missingOf(c: Combination): List<PleromaCore.Model> {
        val library = library()
        val models = library?.models.orEmpty()
        return listOf(c.a, c.b).mapNotNull { id -> models.firstOrNull { it.id == id }?.takeIf { !it.available } } +
            listOfNotNull(library?.refiner?.takeIf { c.henosis && !it.available })
    }

    /** 选了一个组合：资产齐全就直接启用；否则记为当前选择，等用户确认下载 */
    fun choose(c: Combination, onSettled: (Outcome) -> Unit = {}): Outcome {
        val missing = missingOf(c)
        if (missing.isEmpty()) {
            synchronized(this) { pending = null }
            return apply(c)
        }
        synchronized(this) { pending = Intent(c, armed = false, onSettled) }
        return Outcome.NeedsDownload(missing)
    }

    /** 用户确认“下载并使用”。资产已齐时等同 [choose] */
    fun downloadAndUse(c: Combination, onSettled: (Outcome) -> Unit = {}): Outcome {
        val missing = missingOf(c)
        if (missing.isEmpty()) {
            synchronized(this) { pending = null }
            return apply(c)
        }
        val intent = Intent(c, armed = true, onSettled)
        synchronized(this) { pending = intent }
        if (missing.any { !it.canDownload }) return Outcome.NotStarted
        val started = download(missing) { ok -> post { finish(intent, ok) } }
        return if (started) Outcome.Downloading else Outcome.NotStarted
    }

    /**
     * 未启用的选择被修改（例如只改了权重）。同一对模型时保留等待中的下载，完成后按新值启用；
     * 换了模型时等同改选，旧下载不再写入。
     */
    fun revise(c: Combination) {
        synchronized(this) {
            val p = pending
            if (p != null && p.combination.sameModels(c)) {
                p.combination = c
            } else {
                pending = Intent(c, armed = false, p?.onSettled ?: {})
            }
        }
    }

    /** 切回单模型或离开联合推理：等待中的组合作废，已下载的文件不动 */
    fun cancel() {
        synchronized(this) { pending = null }
    }

    /** 在主线程调用：某次下载结束 */
    private fun finish(started: Intent, ok: Boolean) {
        val current: Intent?
        val commit: Intent?
        var base: Combination? = null
        synchronized(this) {
            current = pending
            // 当前意图确认过下载、资产已齐才启用。它可能就是这次请求，也可能改过权重或重新确认了同一组合
            commit = current?.takeIf { ok && it.armed && missingOf(it.combination).isEmpty() }
            if (commit != null) {
                pending = null
            } else if (current === started) {
                // 下载失败、被停止，或下载完核心仍认为缺资产：不再等待，重试需要重新确认
                current.armed = false
                base = current.combination.takeIf { it.henosis }?.copy(henosis = false)?.takeIf { missingOf(it).isEmpty() }
            }
        }
        if (commit != null) {
            val outcome = apply(commit.combination)
            if (commit !== started) started.onSettled(Outcome.Superseded)
            commit.onSettled(outcome)
        } else {
            base?.let { apply(it) }
            started.onSettled(if (current === started) Outcome.DownloadFailed else Outcome.Superseded)
        }
    }

    private fun apply(c: Combination): Outcome {
        val r = write(c)
        if (!r.ok) return Outcome.Failed(r)
        reload()
        return Outcome.Applied(c)
    }

    companion object {
        /** 应用内共用的实例：设置页与首次引导经它写入组合 */
        val shared: PleromaActivation by lazy {
            val main = Handler(Looper.getMainLooper())
            PleromaActivation(
                library = PleromaCore::library,
                write = { c -> PleromaCore.setPair(c.a, c.b, c.weightA, enable = true, refine = c.henosis) },
                reload = { AiBackends.reloadIfRunning(appContext) },
                download = PleromaDownloads::startCombination,
                post = { block -> main.post(block) },
            )
        }
    }
}
