/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import com.osfans.trime.suzu.SuzuAsset
import com.osfans.trime.suzu.SuzuAssets
import com.osfans.trime.suzu.SuzuModels
import android.os.Bundle
import android.widget.Toast
import androidx.activity.result.contract.ActivityResultContracts
import androidx.fragment.app.activityViewModels
import androidx.lifecycle.lifecycleScope
import com.osfans.trime.R
import androidx.preference.Preference
import androidx.preference.SwitchPreferenceCompat
import com.osfans.trime.suzu.ai.AiBackend
import com.osfans.trime.suzu.ai.AiBackends
import com.osfans.trime.suzu.ai.PleromaDownloads
import com.osfans.trime.ui.common.PaddingPreferenceFragment
import com.osfans.trime.ui.common.SheetAction
import com.osfans.trime.ui.common.SheetOption
import com.osfans.trime.ui.common.radioSheet
import com.osfans.trime.ui.common.actionSheet
import com.osfans.trime.ui.common.choiceSheet
import com.osfans.trime.ui.common.mdiIcon
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.settingsSheet
import com.osfans.trime.util.addCategory
import com.osfans.trime.ui.main.MainViewModel
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.drop
import kotlinx.coroutines.launch

/** 模型页：顶部是当前 Suzu 模型的卡片，下面是语法模型和已下载模型的管理。文件在就算启用 */
class ModelFragment : PaddingPreferenceFragment() {
    private val viewModel: MainViewModel by activityViewModels()

    private val pickGrammar = registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        uri?.let(SuzuAssets::importGrammar)
    }

    private var card: ModelCardPreference? = null
    private var grammarPref: AssetPreference? = null
    private var grammarSwitch: SwitchPreferenceCompat? = null
    private var storagePref: Preference? = null
    private var pleroma: PleromaPrefs? = null

    override fun onCreatePreferences(
        savedInstanceState: Bundle?,
        rootKey: String?,
    ) {
        build()
        lifecycleScope.launch(Dispatchers.IO) { PleromaDownloads.cleanup() }
        // 下载进度或本地模型缓存变化时只刷新这几项，不重建页面
        lifecycleScope.launch {
            SuzuAssets.states.drop(1).collect {
                if (isAdded) render()
            }
        }
        lifecycleScope.launch {
            SuzuAssets.revision.drop(1).collect {
                if (isAdded) {
                    render()
                    pleroma?.render()
                }
            }
        }
        lifecycleScope.launch {
            PleromaDownloads.state.collect { download ->
                if (isAdded) {
                    if (download == null) pleroma?.render() else pleroma?.renderDownloads()
                }
            }
        }
        lifecycleScope.launch {
            PleromaDownloads.error.collect { error ->
                if (isAdded && error != null) Toast.makeText(requireContext(), error, Toast.LENGTH_LONG).show()
            }
        }
        lifecycleScope.launch {
            SettingsDeploy.running.drop(1).collect {
                if (isAdded) render()
            }
        }
        // 先拉最新的模型列表，打开选择面板时就是新的
        lifecycleScope.launch(Dispatchers.IO) { SuzuModels.refresh() }
    }

    // 组合推理的加载状态由推理服务写，回到页面时重读
    override fun onResume() {
        super.onResume()
        pleroma?.render()
    }

    private fun build() {
        val ctx = requireContext()
        val pl = PleromaPrefs(ctx) {
            if (isAdded) build()
        }
        pleroma = pl
        preferenceScreen = preferenceManager.createPreferenceScreen(ctx).apply {
            // 顶部：推理方式切换；单模型时是当前模型卡片，Syzygy 时是组合卡片和“组合配置”
            pl.addMode(this)
            if (pl.enabled) {
                card = null
                pl.addCard(this)
                pl.addConfig(this)
            } else {
                card = ModelCardPreference(ctx) { onModelCardClick() }.also(::addPreference)
            }
            addCategory(getString(R.string.suzu_cat_ai_inference)) {
                addPreference(
                    Preference(ctx).apply {
                        title = getString(R.string.suzu_inference_mode)
                        summary = AiBackends.current(ctx).title
                        mdiIcon("chip")
                        setOnPreferenceClickListener {
                            chooseBackend()
                            true
                        }
                    },
                )
            }
            addCategory(getString(R.string.suzu_cat_grammar)) {
                // 已下载时是开关（删除统一在“存储”里），没下载时点按下载或导入
                if (SuzuAssets.isInstalled(SuzuAsset.Grammar)) {
                    grammarPref = null
                    grammarSwitch = SwitchPreferenceCompat(ctx).apply {
                        isPersistent = false
                        title = getString(R.string.suzu_grammar_title)
                        isSingleLineTitle = false
                        mdiIcon("file_document_outline")
                        setOnPreferenceChangeListener { _, value ->
                            if (SettingsDeploy.running.value) return@setOnPreferenceChangeListener false
                            if (!SuzuAssets.setGrammarEnabled(value as Boolean)) {
                                Toast.makeText(ctx, R.string.suzu_grammar_switch_failed, Toast.LENGTH_SHORT).show()
                                return@setOnPreferenceChangeListener false
                            }
                            // 部署期间开关不可用，部署结束（或超时）后恢复，见 SettingsDeploy
                            SettingsDeploy.start(viewModel.rime) { ok ->
                                if (!ok) Toast.makeText(ctx.applicationContext, R.string.suzu_redeploy_failed, Toast.LENGTH_LONG).show()
                            }
                            true
                        }
                    }.also(::addPreference)
                } else {
                    grammarSwitch = null
                    grammarPref = AssetPreference(ctx).apply {
                        title = getString(R.string.suzu_grammar_title)
                        isSingleLineTitle = false
                        mdiIcon("file_document_outline")
                        setOnPreferenceClickListener {
                            onGrammarClick()
                            true
                        }
                    }.also(::addPreference)
                }
            }
            addCategory(getString(R.string.suzu_cat_storage)) {
                storagePref = Preference(ctx).apply {
                    title = getString(R.string.suzu_manage_models)
                    mdiIcon("harddisk")
                    setOnPreferenceClickListener {
                        manageDownloaded()
                        true
                    }
                }.also(::addPreference)
            }
        }
        render()
        pl.render()
    }

    private fun render() {
        val state = SuzuAssets.state(SuzuAsset.Model)
        card?.apply {
            percent = (state as? SuzuAssets.State.Downloading)?.percent
            when {
                state is SuzuAssets.State.Downloading -> {
                    label = getString(R.string.suzu_model_card_downloading, state.percent, state.doneMb, state.totalMb)
                    name = state.model?.title ?: getString(R.string.suzu_model_name)
                    action = getString(R.string.suzu_cancel_download_short)
                }
                SuzuAssets.isInstalled(SuzuAsset.Model) -> {
                    label = getString(R.string.suzu_model_card_in_use)
                    name = SuzuAssets.installedModelTitle() ?: getString(R.string.suzu_model_name)
                    action = getString(R.string.suzu_choose_model)
                }
                state is SuzuAssets.State.Failed -> {
                    label = getString(R.string.suzu_model_card_failed)
                    name = state.message
                    action = getString(R.string.suzu_choose_model_retry)
                }
                else -> {
                    label = getString(R.string.suzu_model_card_missing)
                    name = getString(R.string.suzu_model_none)
                    action = getString(R.string.suzu_choose_model_download)
                }
            }
            update()
        }
        // 下载完成或在“存储”里删除后，开关和下载项要互换
        if (SuzuAssets.isInstalled(SuzuAsset.Grammar) != (grammarSwitch != null)) {
            build()
            return
        }
        grammarSwitch?.apply {
            isEnabled = !SettingsDeploy.running.value
            isChecked = SuzuAssets.isGrammarEnabled()
            summary = getString(R.string.suzu_grammar_switch_summary)
        }
        grammarPref?.apply {
            val g = SuzuAssets.state(SuzuAsset.Grammar)
            percent = (g as? SuzuAssets.State.Downloading)?.percent
            summary = when {
                g is SuzuAssets.State.Downloading -> getString(R.string.suzu_downloading_tap_cancel, g.percent, g.doneMb, g.totalMb)
                SuzuAssets.isInstalled(SuzuAsset.Grammar) -> SuzuAssets.installedGrammarDescription(requireContext())
                g is SuzuAssets.State.Failed -> getString(R.string.suzu_download_failed_retry, g.message)
                else -> getString(R.string.suzu_grammar_available, SuzuAsset.Grammar.sizeMb)
            }
        }
        val partial = SuzuAssets.leftovers().size
        val downloadedCount = SuzuAsset.entries.count(SuzuAssets::isInstalled) + SuzuAssets.cachedModels().size +
            (pleroma?.storageCount ?: 0)
        storagePref?.summary = downloadedCount.let { n ->
            val base = if (n == 0) getString(R.string.suzu_no_models) else getString(R.string.suzu_models_count, n)
            if (partial > 0) getString(R.string.suzu_models_partial, base, partial) else base
        }
    }

    /** 在应用内推理与 Shizuku 守护进程之间切换，不需要重装。选当前这一项等于重启推理服务 */
    private fun chooseBackend() {
        val ctx = requireContext()
        val all = AiBackend.entries
        ctx.radioSheet(
            icon = "chip",
            title = getString(R.string.suzu_ai_inference_mode),
            options = all.map { SheetOption(it.title, it.summary, it.badge) },
            selected = all.indexOf(AiBackends.current(ctx)),
        ) { which ->
            AiBackends.switchTo(ctx, all[which]) { msg ->
                Toast.makeText(ctx.applicationContext, msg, Toast.LENGTH_LONG).show()
                if (isAdded) build()
            }
        }
    }

    private fun onModelCardClick() {
        if (SuzuAssets.state(SuzuAsset.Model) is SuzuAssets.State.Downloading) {
            SuzuAssets.cancel(SuzuAsset.Model)
            render()
        } else {
            chooseModel()
        }
    }

    private fun onGrammarClick() {
        val asset = SuzuAsset.Grammar
        when {
            SuzuAssets.state(asset) is SuzuAssets.State.Downloading -> SuzuAssets.cancel(asset)
            SuzuAssets.isInstalled(asset) -> return
            else ->
                requireContext().actionSheet(
                    icon = "file_document_outline",
                    title = getString(R.string.suzu_grammar_title),
                    actions = listOf(
                        SheetAction(getString(R.string.suzu_grammar_download_lts, asset.sizeMb), leadingIcon = "download_outline") {
                            SuzuAssets.start(asset)
                            render()
                        },
                        SheetAction(getString(R.string.suzu_choose_downloaded_file), leadingIcon = "folder_open_outline") {
                            pickGrammar.launch(arrayOf("*/*"))
                        },
                    ),
                    closeLabel = getString(android.R.string.cancel),
                )
        }
        render()
    }

    /** 从模型列表里选一个，已下载的直接切换，未下载的下载后换用 */
    private fun chooseModel() {
        val models = SuzuModels.list.value
        if (models.isEmpty()) return
        val installed = SuzuAssets.isInstalled(SuzuAsset.Model)
        val currentTitle = SuzuAssets.installedModelTitle()
        val current = models.indexOfFirst { installed && it.title == currentTitle }.takeIf { it >= 0 }
        val recommendedId = SuzuModels.default.id
        val cached = models.map(SuzuAssets::isModelCached)
        val defaultInitial = models.indexOfFirst { it.id == recommendedId }.takeIf { it >= 0 } ?: 0
        requireContext().choiceSheet(
            icon = "chip",
            title = getString(R.string.suzu_choose_suzu_model),
            message = null,
            options = models.mapIndexed { i, m ->
                val subtitle = when {
                    i == current -> getString(R.string.suzu_in_use)
                    cached[i] -> getString(R.string.suzu_downloaded_size, "${m.sizeMb} MB")
                    else -> getString(R.string.suzu_needs_download_size, m.sizeMb)
                }
                val badge = if (m.id == recommendedId) getString(R.string.suzu_recommended) else null
                SheetOption(m.title, subtitle, badge)
            },
            current = current,
            initial = if (current == null) defaultInitial else models.indices.firstOrNull { it != current } ?: 0,
            confirmLabel = { which ->
                getString(if (cached[which]) R.string.suzu_use_model else R.string.suzu_download_and_use)
            },
        ) { which ->
            SuzuAssets.start(SuzuAsset.Model, models[which])
            if (isAdded) render()
        }
    }

    private fun manageDownloaded() {
        val ctx = requireContext()
        val actions = buildList {
            if (SuzuAssets.isInstalled(SuzuAsset.Model)) {
                add(
                    SheetAction(
                        title = SuzuAssets.installedModelTitle() ?: getString(R.string.suzu_model_name),
                        subtitle = getString(R.string.suzu_in_use),
                        leadingIcon = "chip",
                        trailingIcon = "delete_outline",
                        trailingOnly = true,
                    ) { confirmDelete(SuzuAsset.Model) },
                )
            }
            for (c in SuzuAssets.cachedModels()) {
                val mb = (c.bytes + 500_000) / 1_000_000
                add(
                    SheetAction(
                        title = c.title,
                        subtitle = getString(R.string.suzu_downloaded_size, "$mb MB"),
                        leadingIcon = "chip",
                        trailingIcon = "delete_outline",
                        trailingOnly = true,
                    ) { confirmDeleteCached(c) },
                )
            }
            addAll(pleroma?.storageActions { if (isAdded) render() }.orEmpty())
            if (SuzuAssets.isInstalled(SuzuAsset.Grammar)) {
                add(
                    SheetAction(
                        title = getString(R.string.suzu_grammar_title),
                        subtitle = SuzuAssets.installedGrammarDescription(ctx),
                        leadingIcon = "file_document_outline",
                        trailingIcon = "delete_outline",
                        trailingOnly = true,
                    ) { confirmDelete(SuzuAsset.Grammar) },
                )
            }
        }.toMutableList()
        for (l in SuzuAssets.leftovers()) {
            actions.add(
                SheetAction(
                    title = getString(R.string.suzu_incomplete_item, l.title),
                    subtitle = getString(R.string.suzu_incomplete_size, (l.bytes + 524_288) / 1_048_576),
                    leadingIcon = "download_outline",
                    trailingIcon = "delete_outline",
                    trailingOnly = true,
                ) {
                    SuzuAssets.deleteLeftover(l)
                    if (isAdded) render()
                },
            )
        }
        ctx.actionSheet("harddisk", getString(R.string.suzu_downloaded_models), actions, getString(R.string.suzu_done), emptyText = getString(R.string.suzu_no_models_period))
    }

    private fun confirmDeleteCached(model: SuzuAssets.CachedModel) {
        val ctx = requireContext()
        ctx.settingsSheet(
            icon = "delete_outline",
            title = getString(R.string.suzu_delete_title, model.title),
            message = getString(R.string.suzu_redownload_needed),
            cancel = getString(android.R.string.cancel),
            destructive = true,
            confirm = SheetButton(getString(R.string.suzu_delete)) {
                if (!SuzuAssets.deleteCachedModel(model.id)) {
                    Toast.makeText(ctx, R.string.suzu_pleroma_model_in_use, Toast.LENGTH_LONG).show()
                }
                if (isAdded) render()
            },
        ).show()
    }

    private fun confirmDelete(asset: SuzuAsset) {
        val ctx = requireContext()
        val name = if (asset == SuzuAsset.Model) SuzuAssets.installedModelTitle() ?: asset.title else getString(R.string.suzu_grammar_title)
        ctx.settingsSheet(
            icon = "delete_outline",
            title = getString(R.string.suzu_delete_title, name),
            message = getString(if (asset == SuzuAsset.Model) R.string.suzu_delete_model_message else R.string.suzu_delete_grammar_message),
            cancel = getString(android.R.string.cancel),
            destructive = true,
            confirm = SheetButton(getString(R.string.suzu_delete)) {
                val deleted = SuzuAssets.delete(asset)
                if (!deleted) {
                    Toast.makeText(ctx, R.string.suzu_pleroma_model_in_use, Toast.LENGTH_LONG).show()
                } else if (asset == SuzuAsset.Model) {
                    lifecycleScope.launch { viewModel.rime.runOnReady { setRuntimeOption("ai_rerank", false) } }
                }
                if (isAdded) render()
            },
        ).show()
    }
}
