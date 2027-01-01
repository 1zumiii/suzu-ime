/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import com.osfans.trime.suzu.SuzuFeatures
import com.osfans.trime.R
import androidx.navigation.fragment.findNavController
import androidx.preference.PreferenceScreen
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.prefs.SettingsSections
import com.osfans.trime.suzu.kbd.android.RimeEngineGateway
import com.osfans.trime.ui.main.NavigationRoute
import com.osfans.trime.util.addPreference
import com.osfans.trime.util.navigateWithAnim
import kotlinx.coroutines.CancellationException
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import androidx.fragment.app.activityViewModels
import androidx.lifecycle.lifecycleScope
import androidx.preference.Preference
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
import kotlinx.coroutines.flow.drop
import kotlinx.coroutines.launch

class SuzuFeatureFragment : FeatureSettingsFragment(inputPage = false)

/**
 * “输入功能”和“AI 与排序”共用的设置逻辑。开关只显示实际生效的状态：条件不满足时开关是关的、不可点，摘要写明缺什么。
 *
 * AI 重排开关（[SuzuFeatures.aiMaster]）：关闭时 AI 重排关闭，工具栏不显示 AI 徽标。
 * 开着时，工具栏徽标仍可临时暂停或恢复 AI。开关只在 AI 服务在线时显示为开，点了以后等守护进程真正切换完成，页面每秒刷新一次。
 */
abstract class FeatureSettingsFragment(private val inputPage: Boolean) : PaddingPreferenceFragment() {
    private val viewModel: MainViewModel by activityViewModels()
    private val handler = Handler(Looper.getMainLooper())

    private lateinit var aiSwitch: SwitchPreferenceCompat
    private val featureSwitches = mutableMapOf<Feature, SwitchPreferenceCompat>()
    private lateinit var fuzzySwitch: SwitchPreferenceCompat
    private lateinit var fuzzyPairs: FuzzyPairsPreference
    private lateinit var typoSwitch: SwitchPreferenceCompat
    private lateinit var latticeAsyncSwitch: SwitchPreferenceCompat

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
                featureSwitches.clear()
                if (inputPage) addInputSettings() else addAiSettings()
            }
        if (inputPage) {
            lifecycleScope.launch {
                SettingsDeploy.fuzzy.state.collect { fuzzyPairs.showState(it) }
            }
            lifecycleScope.launch {
                SettingsDeploy.running.drop(1).collect { if (isAdded) shuangpin?.render() }
            }
        }
        refresh()
    }

    private fun PreferenceScreen.addAiSettings() {
        val ctx = context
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
            addFeatures(Feature.Generate)
            // 长句后台补算：方案配置 llm_rerank/lattice_async，与桌面设置页同一个键，存在 suzu_rank.yaml，运行时热更新
            latticeAsyncSwitch =
                SwitchPreferenceCompat(ctx).apply {
                    isPersistent = false
                    isIconSpaceReserved = false
                    title = getString(R.string.suzu_rank_lattice_async)
                    setOnPreferenceChangeListener { _, v ->
                        setRankBool(RankSettings.Field.LatticeAsync, v as Boolean)
                        true
                    }
                }
            addPreference(latticeAsyncSwitch)
        }
        addCategory(getString(R.string.suzu_cat_habits)) { addFeatures(Feature.Recent, Feature.Pairs, Feature.Corr) }
        addCategory(R.string.suzu_rank_advanced) {
            addPreference(R.string.suzu_ranking) { findNavController().navigateWithAnim(NavigationRoute.Ranking) }
        }
    }

    private fun PreferenceScreen.addInputSettings() {
        val ctx = context
        val general = AppPrefs.defaultInstance().general
        general.createUi(this)
        SettingsSections.arrange(this, general)
        // 输入方式（全拼、双拼、形码、九键）放在页面最上面
        RankSettings.fields.firstOrNull { it.key == ShuangpinPrefs.KEY }?.let { info ->
            val category = PreferenceCategory(ctx).apply {
                title = info.group
                order = -1
            }
            addPreference(category)
            shuangpin = ShuangpinPrefs(
                context = ctx,
                info = info,
                current = { RankSettings.loadAll()[info.key] ?: info.meta.def },
                save = { v ->
                    runCatching { RankSettings.saveAll(mapOf(info.key to v)) }
                        .onSuccess { SettingsDeploy.fuzzy.request() }
                        .onFailure { ctx.toast(ctx.getString(R.string.suzu_save_failed, it.message)) }
                },
                deploy = {
                    val app = ctx.applicationContext
                    SettingsDeploy.start(viewModel.rime) { ok ->
                        if (!ok) app.toast(app.getString(R.string.suzu_redeploy_failed))
                        if (isAdded) shuangpin?.render()
                    }
                    shuangpin?.render()
                },
                t9 = RankSettings.fields.firstOrNull { it.key == ShuangpinPrefs.KEY_T9 }?.let { t9Info ->
                    { (RankSettings.loadAll()[t9Info.key] ?: t9Info.meta.def) != 0.0 }
                },
                saveT9 = { on ->
                    runCatching { RankSettings.saveAll(mapOf(ShuangpinPrefs.KEY_T9 to if (on) 1.0 else 0.0)) }
                        .onSuccess { SettingsDeploy.fuzzy.request() }
                        .onFailure { ctx.toast(ctx.getString(R.string.suzu_save_failed, it.message)) }
                },
                rawInfo = RankSettings.fields.firstOrNull { it.key == ShuangpinPrefs.KEY_RAW },
                raw = { (RankSettings.loadAll()[ShuangpinPrefs.KEY_RAW] ?: 0.0) != 0.0 },
                saveRaw = { on ->
                    runCatching { RankSettings.saveAll(mapOf(ShuangpinPrefs.KEY_RAW to if (on) 1.0 else 0.0)) }
                        .onFailure { ctx.toast(ctx.getString(R.string.suzu_save_failed, it.message)) }
                },
                code = RankSettings.fields.firstOrNull { it.key == ShuangpinPrefs.KEY_CODE },
                codeSwitches = RankSettings.fields.filter {
                    it.key.startsWith(ShuangpinPrefs.CODE_PREFIX) && it.meta.type == RankSettings.Type.Bool
                },
                read = { RankSettings.loadAll()[it.key] ?: it.meta.def },
                write = { field, v ->
                    runCatching { RankSettings.saveAll(mapOf(field.key to v)) }
                        .onSuccess { SettingsDeploy.fuzzy.request() }
                        .onFailure { ctx.toast(ctx.getString(R.string.suzu_save_failed, it.message)) }
                },
                hasKeyRoots = { SettingsCore.keyRoots(it).isNotEmpty() },
            ).also { it.addTo(category) }
        }
        addCategory(R.string.suzu_input_aids) {
            singleChar = SwitchPreferenceCompat(ctx).apply {
                isPersistent = false
                isIconSpaceReserved = false
                isEnabled = false
                setTitle(R.string.suzu_single_char)
                setSummary(R.string.suzu_single_char_summary)
                setOnPreferenceChangeListener { _, value ->
                    updateSingleChar(value as Boolean)
                    false
                }
            }
            addPreference(singleChar)
            addFeatures(Feature.Predict)
        }
        addCategory(getString(R.string.suzu_fuzzy)) {
            val field = RankSettings.Field.FuzzySwitch
            // 需要 AI 重排在工作；勾选了音对时切换开关会改拼写规则，要重新部署。
            // 预设扣分 3↔2 的联动由核心处理，自定扣分不受影响
            fuzzySwitch = SwitchPreferenceCompat(ctx).apply {
                isPersistent = false
                isIconSpaceReserved = false
                setTitle(R.string.suzu_fuzzy_ai)
                setOnPreferenceChangeListener { _, on ->
                    saveFuzzy(mapOf(field to if (on == true) 1.0 else 0.0))
                }
            }
            addPreference(fuzzySwitch)
            fuzzyPairs = FuzzyPairsPreference(ctx)
            addPreference(fuzzyPairs)
        }
        addCategory(getString(R.string.suzu_cat_correction)) {
            typoSwitch = SwitchPreferenceCompat(ctx).apply {
                isPersistent = false
                isIconSpaceReserved = false
                setTitle(R.string.suzu_rank_typo)
                setOnPreferenceChangeListener { _, v ->
                    setRankBool(RankSettings.Field.Typo, v as Boolean)
                    false // refresh() 从已保存的设置读取实际状态
                }
            }
            addPreference(typoSwitch)
            addFeatures(Feature.FixHint, Feature.CursorSwap)
        }
        PreferenceCategory(ctx).also(::addPreference).apply {
            addPreference(R.string.suzu_input_tools) { findNavController().navigateWithAnim(NavigationRoute.InputTools) }
            inputTools = getPreference(0)
        }
    }

    private lateinit var singleChar: SwitchPreferenceCompat
    private var shuangpin: ShuangpinPrefs? = null
    private var inputTools: Preference? = null

    private fun updateSingleChar(value: Boolean? = null) {
        val option = "search_single_char"
        singleChar.isEnabled = false
        viewLifecycleOwner.lifecycleScope.launch {
            try {
                val gateway = RimeEngineGateway(viewModel.rime)
                singleChar.isVisible = gateway.schemaSwitches().any { it.name == option }
                if (!singleChar.isVisible) return@launch
                if (value != null) gateway.applySwitch(mapOf(option to value))
                singleChar.isChecked = viewModel.rime.runOnReady { getRuntimeOption(option) }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                requireContext().toast(getString(R.string.suzu_option_failed))
            } finally {
                singleChar.isEnabled = true
            }
        }
    }

    override fun onStop() {
        if (inputPage && Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
            AppPrefs.defaultInstance().syncToDeviceEncryptedStorage()
        }
        super.onStop()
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
                        runCatching { SuzuFeatures.set(f, v as Boolean) }
                            .onFailure { context.toast(context.getString(R.string.suzu_save_failed, it.message)) }
                        refresh()
                        false // refresh() 从已保存的设置读取实际状态
                    }
                }
            featureSwitches[f] = sw
            addPreference(sw)
        }
    }

    override fun onResume() {
        super.onResume()
        if (inputPage) {
            updateSingleChar()
            shuangpin?.render()
            inputTools?.summary = InputTools.counts().let { (on, all) -> getString(R.string.suzu_input_tools_summary, on, all) }
        }
        handler.post(tick)
    }

    override fun onPause() {
        handler.removeCallbacks(tick)
        super.onPause()
    }

    private fun refresh() {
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
        if (::aiSwitch.isInitialized) {
            aiSwitch.isChecked = master && online
            aiSwitch.isEnabled = waiting == null && st.block != AiBlock.NoModel
            aiSwitch.summary =
                when {
                    waiting == true -> getString(if (online) R.string.suzu_ai_turning_on else R.string.suzu_ai_starting_service)
                    waiting == false -> getString(R.string.suzu_turning_off)
                    st.block == AiBlock.NoModel -> getString(R.string.suzu_ai_need_model_page)
                    !master -> getString(R.string.suzu_ai_master_off)
                    st.block == AiBlock.DaemonOffline -> getString(R.string.suzu_ai_will_start)
                    !st.enabled -> getString(R.string.suzu_ai_paused)
                    st.loaded -> getString(R.string.suzu_on)
                    else -> getString(R.string.suzu_ai_on_lazy)
                }
        }
        if (::fuzzySwitch.isInitialized) {
            fuzzySwitch.isEnabled = working
            fuzzySwitch.isChecked = working && RankSettings.isOn(RankSettings.Field.FuzzySwitch, RankSettings.load())
            fuzzySwitch.summary = getString(if (working) R.string.suzu_fuzzy_ai_summary else R.string.suzu_needs_ai_rerank)
        }
        if (::typoSwitch.isInitialized) {
            typoSwitch.isEnabled = working
            typoSwitch.isChecked = working && RankSettings.value(RankSettings.Field.Typo, RankSettings.load()) != 0.0
            typoSwitch.summary = getString(if (working) R.string.suzu_rank_typo_summary else R.string.suzu_needs_ai_rerank)
        }
        if (::latticeAsyncSwitch.isInitialized) {
            latticeAsyncSwitch.isEnabled = working
            latticeAsyncSwitch.isChecked = working && RankSettings.value(RankSettings.Field.LatticeAsync, RankSettings.load()) != 0.0
            latticeAsyncSwitch.summary = getString(if (working) R.string.suzu_rank_lattice_async_summary else R.string.suzu_needs_ai_rerank)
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
        runCatching { RankSettings.save(changes) }
            .onSuccess { if (it) SettingsDeploy.fuzzy.request() }
            .onFailure { requireContext().toast(getString(R.string.suzu_save_failed, it.message)) }.isSuccess
            .also { refresh() }

    private fun setRankBool(field: RankSettings.Field, on: Boolean) = saveRank(field, if (on) 1.0 else 0.0)

    private fun saveRank(field: RankSettings.Field, value: Double) {
        val app = requireContext().applicationContext
        runCatching { RankSettings.save(mapOf(field to value)) }
            .onFailure { app.toast(app.getString(R.string.suzu_save_failed, it.message)) }
        refresh()
    }

    private fun toggleAi(on: Boolean) {
        val st = SuzuFeatures.aiState()
        if (st.block == AiBlock.NoModel) {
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
            AiBlock.NoModel -> refresh()
        }
    }

    private fun startDaemon() {
        SuzuFeatures.saveAiChoice(true)
        await(true, START_MS)
        val app = requireContext().applicationContext
        AiBackends.switchTo(app, AiBackends.current(app)) { msg ->
            if (AppAiConnection.readyPid <= 0) {
                aiTarget = null
                context?.toast(msg)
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
