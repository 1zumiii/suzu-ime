/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu

import android.content.SharedPreferences
import androidx.annotation.StringRes
import com.osfans.trime.R
import androidx.core.content.edit
import androidx.preference.PreferenceManager
import com.osfans.trime.core.RimeApi
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.suzu.ai.AiBackends
import com.osfans.trime.suzu.settings.RankSettings
import com.osfans.trime.util.appContext
import org.json.JSONObject
import kotlin.math.roundToInt

/**
 * “AI 与输入辅助”设置页的开关。默认值都是开。
 *
 * - 开关存在共享核心的设置文件里（suzu_rank.yaml，字段与桌面端相同，见 [RankSettings.Field]），原生管线直接读，
 *   改完热重载。旧版存在 SharedPreferences，启动时搬一次，见 [migrateLegacy]。
 * - 选错修正提示和光标换词在 Kotlin 里，[SuzuFix] 经 [RankSettings.cached] 读。
 * - AI 重排本身不存偏好：开关状态以守护进程为准（ai_status.json），见 [aiState]。
 * - 诊断记录用用户目录里的 .enabled 文件，原生管线在部署时读取，见 [Diag]。
 */
object SuzuFeatures {
    enum class Feature(
        /** 旧版 SharedPreferences 的键：只用于迁移和读旧备份 */
        val key: String,
        val field: RankSettings.Field,
        @StringRes private val titleRes: Int,
        @StringRes private val summaryRes: Int,
        val needsAi: Boolean,
    ) {
        Stage2("suzu_feature_stage2", RankSettings.Field.Stage2, R.string.suzu_f_stage2, R.string.suzu_f_stage2_summary, true),
        Generate("suzu_feature_generate", RankSettings.Field.Generate, R.string.suzu_f_generate, R.string.suzu_f_generate_summary, true),
        FixHint("suzu_feature_fix_hint", RankSettings.Field.FixHint, R.string.suzu_f_fixhint, R.string.suzu_f_fixhint_summary, true),
        CursorSwap("suzu_feature_cursor_swap", RankSettings.Field.CursorSwap, R.string.suzu_f_cursor, R.string.suzu_f_cursor_summary, true),
        Predict("suzu_feature_predict", RankSettings.Field.Predict, R.string.suzu_f_predict, R.string.suzu_f_predict_summary, true),
        Recent("suzu_feature_recent", RankSettings.Field.Recent, R.string.suzu_f_recent, R.string.suzu_f_recent_summary, false),
        Pairs("suzu_feature_pairs", RankSettings.Field.Pairs, R.string.suzu_f_pairs, R.string.suzu_f_pairs_summary, false),
        Corr("suzu_feature_corr", RankSettings.Field.Corr, R.string.suzu_f_corr, R.string.suzu_f_corr_summary, false),
        ;

        val title: String get() = appContext.getString(titleRes)
        val summary: String get() = appContext.getString(summaryRes)
    }

    /** 由设置页接管、不在三个点面板里显示的方案开关 */
    val settingsOnlySwitches = setOf("ai_stage2")

    private val prefs get() = PreferenceManager.getDefaultSharedPreferences(appContext)

    fun isOn(f: Feature) = RankSettings.cached(f.field) != 0.0

    // ---- 设置页的 AI 重排开关 ----
    // 关闭时：AI 重排关闭，工具栏不显示 AI 徽标，三个点面板也不显示 AI 项，键盘弹出时不自动启动 AI 服务
    internal const val AI_MASTER = "suzu_ai_master"

    var aiMaster: Boolean
        get() = prefs.getBoolean(AI_MASTER, true)
        set(v) = prefs.edit { putBoolean(AI_MASTER, v) }

    // ---- 选错修正提示的停顿时间（毫秒）----
    const val FIX_PAUSE_KEY = "suzu_fix_pause_ms"
    const val FIX_PAUSE_DEFAULT = 1500
    const val FIX_PAUSE_MIN = 500
    const val FIX_PAUSE_MAX = 5000

    const val FIX_PAUSE_STEP = 500

    /** 取整到 0.5 秒并限制在范围内。存的是秒（核心字段 suzu_fix/hint_pause） */
    var fixPauseMs: Long
        get() = snapPause((RankSettings.cached(RankSettings.Field.FixPause) * 1000).roundToInt()).toLong()
        set(v) {
            RankSettings.save(mapOf(RankSettings.Field.FixPause to snapPause(v.toInt()) / 1000.0))
        }

    private fun snapPause(ms: Int) = ((ms + FIX_PAUSE_STEP / 2) / FIX_PAUSE_STEP * FIX_PAUSE_STEP).coerceIn(FIX_PAUSE_MIN, FIX_PAUSE_MAX)

    /** 写入共享设置。写不进去时抛出异常，消息是核心给的原因 */
    fun set(
        f: Feature,
        on: Boolean,
    ) {
        RankSettings.save(mapOf(f.field to if (on) 1.0 else 0.0))
    }

    /**
     * 旧版把这些开关存在 SharedPreferences：有值就写进共享设置，写成功后删掉旧键（旧备份或旧包迁移导入后再搬一次）。
     * Rime 启动前调用，返回是否搬了
     */
    fun migrateLegacy(prefs: SharedPreferences = this.prefs): Boolean {
        val changes = mutableMapOf<RankSettings.Field, Double>()
        val keys = mutableListOf<String>()
        for (f in Feature.entries) {
            if (!prefs.contains(f.key)) continue
            changes[f.field] = if (prefs.getBoolean(f.key, true)) 1.0 else 0.0
            keys += f.key
        }
        if (prefs.contains(FIX_PAUSE_KEY)) {
            changes[RankSettings.Field.FixPause] = snapPause(prefs.getInt(FIX_PAUSE_KEY, FIX_PAUSE_DEFAULT)) / 1000.0
            keys += FIX_PAUSE_KEY
        }
        if (changes.isEmpty()) return false
        RankSettings.save(changes)
        prefs.edit { keys.forEach { remove(it) } }
        return true
    }

    /** 偏好开着，依赖 AI 的还要设置页的 AI 重排开着（不读文件，可以在按键路径上调用） */
    fun active(f: Feature) = isOn(f) && (!f.needsAi || aiMaster)


    /**
     * 进入输入框时调用（Rime 线程）。开关改由原生管线读设置文件；这里把旧版写过的运行时选项复位，
     * 免得它们继续把功能关着（选项开着就算关，见 input-core 的 CommitAwareHost）
     */
    suspend fun applyRuntimeOptions(api: RimeApi) {
        api.setRuntimeOption("ai_stage2", true)
        api.setRuntimeOption("suzu_gen_off", false)
        api.setRuntimeOption("suzu_recent_off", false)
        api.setRuntimeOption("suzu_pairs_off", false)
        api.setRuntimeOption("suzu_corr_off", false)
    }

    // ---- AI 重排的实际状态 ----

    enum class AiBlock { NoModel, ShizukuNotRunning, NeedsPermission, DaemonOffline }

    /**
     * [block] 为 null 时守护进程在线：[enabled] 是它的开关，[loaded] 表示模型已在内存里。
     * 守护进程不在时 [block] 说明开启前还缺什么；DaemonOffline 表示条件都满足，开启时会启动它。
     */
    data class AiState(
        val block: AiBlock?,
        val enabled: Boolean = false,
        val loaded: Boolean = false,
    ) {
        val working get() = block == null && enabled
    }

    private const val STALE_S = 15

    fun aiState(): AiState {
        if (!SuzuAssets.isInstalled(SuzuAsset.Model)) return AiState(AiBlock.NoModel)
        val j =
            runCatching { JSONObject(DataManager.userDataDir.resolve("ai_status.json").readText()) }.getOrNull()
        val age = if (j != null) System.currentTimeMillis() / 1000 - j.optLong("ts", 0) else Long.MAX_VALUE
        val online = j != null && age <= STALE_S && j.optString("state") != "stopped"
        if (online) {
            return AiState(null, j!!.optBoolean("enabled", true), j.optBoolean("model_loaded"))
        }
        // 应用内推理不需要 Shizuku：服务不在就是离线，开启时绑定启动
        if (AiBackends.current(appContext).isAppService) return AiState(AiBlock.DaemonOffline)
        return when (AiDaemonLauncher.availability()) {
            AiDaemonLauncher.Availability.SHIZUKU_NOT_RUNNING -> AiState(AiBlock.ShizukuNotRunning)
            AiDaemonLauncher.Availability.NEEDS_PERMISSION -> AiState(AiBlock.NeedsPermission)
            AiDaemonLauncher.Availability.READY -> AiState(AiBlock.DaemonOffline)
        }
    }

    /** 守护进程启动时读这个文件决定开关；没有这个文件时默认开 */
    fun saveAiChoice(on: Boolean) {
        runCatching { DataManager.userDataDir.resolve("ai_enabled.state").writeText(if (on) "1" else "0") }
    }

    // ---- 诊断记录 ----

    enum class Diag(
        val file: String,
        @StringRes private val titleRes: Int,
        @StringRes private val summaryRes: Int,
    ) {
        SelectStats("select_stats.enabled", R.string.suzu_d_stats, R.string.suzu_d_stats_summary),
        SelectCorpus("select_corpus.enabled", R.string.suzu_d_corpus, R.string.suzu_d_corpus_summary),
        InputLog("input_log.enabled", R.string.suzu_d_inputlog, R.string.suzu_d_inputlog_summary),
        ;

        val title: String get() = appContext.getString(titleRes)
        val summary: String get() = appContext.getString(summaryRes)
    }

    fun isOn(d: Diag) = DataManager.userDataDir.resolve(d.file).isFile

    /** 返回是否改成功 */
    fun set(
        d: Diag,
        on: Boolean,
    ): Boolean {
        val f = DataManager.userDataDir.resolve(d.file)
        runCatching { if (on) f.createNewFile() else f.delete() }
        return f.isFile == on
    }
}
