/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import com.osfans.trime.suzu.AiDaemonLauncher
import com.osfans.trime.suzu.SuzuFeatures
import com.osfans.trime.R
import android.os.Bundle
import android.widget.LinearLayout
import androidx.preference.Preference
import com.google.android.material.materialswitch.MaterialSwitch
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.settingsSheet
import android.os.Handler
import android.os.Looper
import androidx.fragment.app.activityViewModels
import androidx.lifecycle.lifecycleScope
import androidx.preference.PreferenceCategory
import androidx.preference.SwitchPreferenceCompat
import com.osfans.trime.suzu.SuzuFeatures.AiBlock
import com.osfans.trime.suzu.ai.AiBackends
import com.osfans.trime.suzu.ai.AppAiConnection
import com.osfans.trime.suzu.SuzuFeatures.Feature
import com.osfans.trime.ui.common.PaddingPreferenceFragment
import com.osfans.trime.ui.main.MainViewModel
import com.osfans.trime.util.addCategory
import com.osfans.trime.util.toast
import kotlinx.coroutines.launch

/**
 * “AI 与输入辅助”页。开关只显示实际生效的状态：条件不满足时开关是关的、不可点，摘要写明缺什么。
 *
 * AI 重排开关（[SuzuFeatures.aiMaster]）：关闭时 AI 重排关闭，工具栏不显示 AI 徽标。
 * 开着时，工具栏徽标仍可临时暂停或恢复 AI。开关只在 AI 服务在线时显示为开，点了以后等守护进程真正切换完成，页面每秒刷新一次。
 */
class SuzuFeatureFragment : PaddingPreferenceFragment() {
    private val viewModel: MainViewModel by activityViewModels()
    private val handler = Handler(Looper.getMainLooper())

    private lateinit var aiSwitch: SwitchPreferenceCompat
    private val featureSwitches = mutableMapOf<Feature, SwitchPreferenceCompat>()
    private lateinit var fuzzyPairs: Preference
    private lateinit var ambiguousSwitch: SwitchPreferenceCompat

    // 点了 AI 开关后等待守护进程切换：目标状态与截止时间
    private var aiTarget: Boolean? = null
    private var aiTargetUntil = 0L

    private val tick =
        object : Runnable {
            override fun run() {
                refresh()
                handler.postDelayed(this, 1000)
            }
        }

    override fun onCreatePreferences(
        savedInstanceState: Bundle?,
        rootKey: String?,
    ) {
        val ctx = requireContext()
        preferenceScreen =
            preferenceManager.createPreferenceScreen(ctx).apply {
                addCategory(getString(R.string.suzu_cat_ai_rerank)) {
                    aiSwitch =
                        SwitchPreferenceCompat(ctx).apply {
                            isPersistent = false
                            isIconSpaceReserved = false
                            title = getString(R.string.suzu_cat_ai_rerank)
                            setOnPreferenceChangeListener { _, v ->
                                toggleAi(v as Boolean)
                                false // 以守护进程的实际状态为准，由 refresh() 更新
                            }
                        }
                    addPreference(aiSwitch)
                    addFeatures(Feature.Stage2, Feature.Generate)
                }
                addCategory(getString(R.string.suzu_fuzzy)) {
                    val field = RankSettings.Field.FuzzyPenalty
                    addPreference(SwitchPreferenceCompat(ctx).apply {
                        isPersistent = false
                        isIconSpaceReserved = false
                        setTitle(R.string.suzu_fuzzy_ai)
                        setSummary(R.string.suzu_fuzzy_ai_summary)
                        isChecked = RankSettings.value(field, RankSettings.load()) == 2.0
                        setOnPreferenceChangeListener { _, on ->
                            saveFuzzy(mapOf(field to if (on == true) 2.0 else 3.0))
                        }
                    })
                    fuzzyPairs = Preference(ctx).apply {
                        isIconSpaceReserved = false
                        setTitle(R.string.suzu_fuzzy_pairs)
                        setOnPreferenceClickListener {
                            editPairs()
                            true
                        }
                    }
                    addPreference(fuzzyPairs)
                }
                addCategory(getString(R.string.suzu_cat_mixed)) {
                    // 高歧义英文识别：方案配置 llm_rerank/mixed_ambiguous，与桌面设置页同一个键，存在 suzu_rank.yaml，运行时热更新
                    ambiguousSwitch =
                        SwitchPreferenceCompat(ctx).apply {
                            isPersistent = false
                            isIconSpaceReserved = false
                            title = getString(R.string.suzu_rank_mixed_ambiguous)
                            setOnPreferenceChangeListener { _, v ->
                                setAmbiguous(v as Boolean)
                                true
                            }
                        }
                    addPreference(ambiguousSwitch)
                }
                addCategory(getString(R.string.suzu_cat_correction)) { addFeatures(Feature.FixHint, Feature.CursorSwap) }
                addCategory(getString(R.string.suzu_cat_habits)) { addFeatures(Feature.Recent, Feature.Pairs, Feature.Corr) }
            }
        refresh()
    }

    private fun PreferenceCategory.addFeatures(vararg fs: Feature) {
        for (f in fs) {
            // 选错修正提示的说明文字下方带停顿时间的折叠滑块
            val sw =
                (if (f == Feature.FixHint) FixHintPreference(context) else SwitchPreferenceCompat(context)).apply {
                    isPersistent = false
                    isIconSpaceReserved = false
                    title = f.title
                    setOnPreferenceChangeListener { _, v ->
                        SuzuFeatures.set(f, v as Boolean)
                        refresh()
                        true
                    }
                }
            featureSwitches[f] = sw
            addPreference(sw)
        }
    }

    override fun onResume() {
        super.onResume()
        handler.post(tick)
    }

    override fun onPause() {
        handler.removeCallbacks(tick)
        super.onPause()
    }

    private fun refresh() {
        if (!::aiSwitch.isInitialized) return
        val master = SuzuFeatures.aiMaster
        val st = SuzuFeatures.aiState()
        val online = st.block == null
        val waiting =
            aiTarget?.let { t ->
                val reached = if (t) st.working else !(online && st.enabled)
                if (System.currentTimeMillis() < aiTargetUntil && !reached) t else null
            }
        if (waiting == null) aiTarget = null
        val working = master && st.working
        aiSwitch.isChecked = master && online
        aiSwitch.isEnabled = waiting == null && st.block != AiBlock.NoModel && st.block != AiBlock.ShizukuNotRunning
        aiSwitch.summary =
            when {
                waiting == true -> getString(if (online) R.string.suzu_ai_turning_on else R.string.suzu_ai_starting_service)
                waiting == false -> getString(R.string.suzu_turning_off)
                st.block == AiBlock.NoModel -> getString(R.string.suzu_ai_need_model_page)
                st.block == AiBlock.ShizukuNotRunning -> getString(R.string.suzu_ai_need_shizuku)
                !master -> getString(R.string.suzu_ai_master_off)
                st.block == AiBlock.NeedsPermission -> getString(R.string.suzu_ai_will_request_permission)
                st.block == AiBlock.DaemonOffline -> getString(R.string.suzu_ai_will_start)
                !st.enabled -> getString(R.string.suzu_ai_paused)
                st.loaded -> getString(R.string.suzu_on)
                else -> getString(R.string.suzu_ai_on_lazy)
            }
        if (::ambiguousSwitch.isInitialized) {
            val field = RankSettings.Field.MixedAmbiguous
            ambiguousSwitch.isEnabled = working && !SettingsDeploy.running.value
            val values = RankSettings.load()
            fuzzyPairs.isEnabled = !SettingsDeploy.running.value
            fuzzyPairs.summary = RankSettings.pairs.filterKeys { RankSettings.value(it, values) == 1.0 }
                .values.joinToString("、").ifEmpty { getString(R.string.suzu_fuzzy_deploy) }
            ambiguousSwitch.isChecked = working && RankSettings.value(field, values) != 0.0
            ambiguousSwitch.summary = getString(if (working) R.string.suzu_rank_mixed_ambiguous_summary else R.string.suzu_needs_ai_rerank)
        }
        for ((f, sw) in featureSwitches) {
            if (f.needsAi && !working) {
                sw.isEnabled = false
                sw.isChecked = false
                sw.summary = getString(R.string.suzu_needs_ai_rerank)
            } else {
                sw.isEnabled = true
                sw.isChecked = SuzuFeatures.isOn(f)
                sw.summary = f.summary
            }
        }
    }

    private fun saveFuzzy(changes: Map<RankSettings.Field, Double>): Boolean =
        runCatching { RankSettings.saveFuzzy(changes) }
            .onFailure { requireContext().toast(getString(R.string.suzu_save_failed, it.message)) }.isSuccess

    private fun editPairs() {
        val ctx = requireContext()
        val values = RankSettings.load()
        val body = LinearLayout(ctx).apply { orientation = LinearLayout.VERTICAL }
        val switches = RankSettings.pairs.mapValues { (field, label) ->
            MaterialSwitch(ctx).apply {
                text = label
                isChecked = RankSettings.value(field, values) == 1.0
                body.addView(this)
            }
        }
        ctx.settingsSheet(
            icon = "pencil_outline",
            title = getString(R.string.suzu_fuzzy_pairs),
            message = getString(R.string.suzu_fuzzy_deploy),
            body = body,
            confirm = SheetButton(getString(android.R.string.ok)) {
                val next = switches.mapValues { if (it.value.isChecked) 1.0 else 0.0 }
                if (!SettingsDeploy.running.value && next.any { (f, v) -> v != RankSettings.value(f, values) } && saveFuzzy(next)) {
                    SettingsDeploy.start(viewModel.rime) { ok ->
                        if (!ok) ctx.applicationContext.toast(ctx.getString(R.string.suzu_redeploy_failed))
                    }
                    refresh()
                }
            },
            cancel = getString(android.R.string.cancel),
        ).show()
    }

    private fun setAmbiguous(on: Boolean) {
        val app = requireContext().applicationContext
        val next = RankSettings.load().toMutableMap().apply { put(RankSettings.Field.MixedAmbiguous, if (on) 1.0 else 0.0) }
        runCatching { RankSettings.save(next) }
            .onFailure { app.toast(app.getString(R.string.suzu_save_failed, it.message)) }
        refresh()
    }

    private fun toggleAi(on: Boolean) {
        val st = SuzuFeatures.aiState()
        if (st.block == AiBlock.NoModel || st.block == AiBlock.ShizukuNotRunning) {
            refresh()
            return
        }
        SuzuFeatures.aiMaster = on
        AppAiConnection.updateMonitoring()
        if (!on) SuzuFeatures.saveAiChoice(false)
        when (st.block) {
            null -> {
                // 守护进程在线：经 Rime 会话切换，原生管线把它同步给守护进程（与工具栏徽标相同）
                lifecycleScope.launch {
                    viewModel.rime.runOnReady {
                        setRuntimeOption("_ai_manual", true)
                        setRuntimeOption("ai_rerank", on)
                    }
                }
                await(on)
            }
            AiBlock.DaemonOffline -> if (on) startDaemon() else refresh()
            AiBlock.NeedsPermission -> if (on) {
                // 用户拒绝授权：开关退回关闭，和实际状态一致
                AiDaemonLauncher.requestPermission(onDenied = {
                    SuzuFeatures.aiMaster = false
                    if (isAdded) refresh()
                }) { if (isAdded) startDaemon() }
            } else {
                refresh()
            }
            else -> refresh()
        }
    }

    private fun startDaemon() {
        SuzuFeatures.saveAiChoice(true)
        await(true, START_MS)
        val app = requireContext().applicationContext
        val backend = AiBackends.current(app)
        if (backend.isAppService) {
            AiBackends.switchTo(app, backend) { msg ->
                if (AppAiConnection.readyPid <= 0) {
                    aiTarget = null
                    context?.toast(msg)
                }
                if (isAdded) refresh()
            }
            return
        }
        AiDaemonLauncher.start(app) { r ->
            if (r is AiDaemonLauncher.Result.Failed) {
                aiTarget = null
                context?.toast(r.reason)
            }
            if (isAdded) refresh()
        }
    }

    private fun await(
        target: Boolean,
        ms: Long = 8000,
    ) {
        aiTarget = target
        aiTargetUntil = System.currentTimeMillis() + ms
        refresh()
    }

    companion object {
        private const val START_MS = 20000L
    }
}
