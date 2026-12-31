/*
 * SPDX-FileCopyrightText: 2015 - 2026 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ui.setup

import com.osfans.trime.ui.common.themeColor
import com.osfans.trime.ui.common.mdi
import com.osfans.trime.ui.common.fillRadioCards
import com.osfans.trime.ui.common.SheetOption
import android.graphics.drawable.GradientDrawable
import android.os.Bundle
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.Toast
import android.view.LayoutInflater
import android.view.View
import android.view.ViewGroup
import androidx.fragment.app.Fragment
import androidx.lifecycle.lifecycleScope
import com.osfans.trime.R
import com.osfans.trime.databinding.FragmentSetupBinding
import com.osfans.trime.suzu.SuzuAsset
import com.osfans.trime.suzu.SuzuAssets
import com.osfans.trime.suzu.SuzuModel
import com.osfans.trime.suzu.SuzuModels
import com.osfans.trime.suzu.ai.PleromaActivation
import com.osfans.trime.suzu.ai.PleromaCore
import com.osfans.trime.suzu.ai.PleromaDownloads
import com.osfans.trime.suzu.settings.InferenceTier
import com.osfans.trime.suzu.settings.inferenceModeToggle
import com.osfans.trime.suzu.settings.inferenceTierLabels
import com.osfans.trime.suzu.settings.inferenceToggleHeight
import com.osfans.trime.suzu.settings.SettingsDeploy
import com.osfans.trime.suzu.settings.FuzzyDeployQueue.State
import kotlin.math.abs
import kotlin.math.roundToInt
import com.osfans.trime.util.serializable
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch

class SetupFragment : Fragment() {
    private lateinit var binding: FragmentSetupBinding

    private val page: SetupPage by lazy { requireArguments().serializable("page")!! }
    private var selectedModel: SuzuModel = SuzuModels.default
    private var models: List<SuzuModel> = emptyList()
    private var toggleHolder: FrameLayout? = null

    companion object {
        /** 推理模式一步的选择：默认汇流和“综合增强”，翻页、转屏后保留 */
        private var chosen = InferenceTier.HENOSIS
        private var presetId: String? = null
    }

    override fun onCreateView(
        inflater: LayoutInflater,
        container: ViewGroup?,
        savedInstanceState: Bundle?,
    ): View {
        binding = FragmentSetupBinding.inflate(inflater)
        if (page == SetupPage.Pinyin) {
            val queue = SettingsDeploy.fuzzy
            val options = SetupPinyin(binding.modelOptions, deploy = queue::request)
            options.render()
            viewLifecycleOwner.lifecycleScope.launch {
                queue.state.collect { state ->
                    binding.secondaryButton.apply {
                        visibility = if (state == State.Failed) View.VISIBLE else View.GONE
                        setText(R.string.suzu_fuzzy_retry)
                        setOnClickListener { queue.request() }
                    }
                }
            }
        }
        if (page == SetupPage.Model) {
            val downloading = SuzuAssets.state(SuzuAsset.Model) as? SuzuAssets.State.Downloading
            selectedModel = downloading?.model ?: SuzuModels.byId(savedInstanceState?.getString("selected_model")) ?: SuzuModels.default
            // 列表从新到旧排列，第一项是默认模型
            viewLifecycleOwner.lifecycleScope.launch { SuzuModels.list.collect(::showModels) }
            viewLifecycleOwner.lifecycleScope.launch(Dispatchers.IO) { SuzuModels.refresh() }
            // 推理模式切换放在说明下面、选项上面
            val parent = binding.modelOptions.parent as LinearLayout
            toggleHolder = FrameLayout(requireContext()).also { holder ->
                parent.addView(holder, parent.indexOfChild(binding.modelOptions),
                    LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                        topMargin = (20 * resources.displayMetrics.density).toInt()
                    })
            }
            viewLifecycleOwner.lifecycleScope.launch {
                PleromaDownloads.state.collect {
                    sync()
                    (activity as? SetupActivity)?.updateButtons()
                }
            }
            viewLifecycleOwner.lifecycleScope.launch {
                PleromaDownloads.error.collect { error ->
                    if (error != null) context?.let { Toast.makeText(it, error, Toast.LENGTH_LONG).show() }
                }
            }
        }
        sync()
        viewLifecycleOwner.lifecycleScope.launch {
            SuzuAssets.states.collect {
                sync()
                (activity as? SetupActivity)?.updateButtons()
            }
        }
        return binding.root
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        outState.putString("selected_model", selectedModel.id)
    }

    private fun showModels(list: List<SuzuModel>) {
        models = list
        if (list.none { it.id == selectedModel.id }) list.firstOrNull()?.let { selectedModel = it }
        sync()
    }

    // Called on window focus changed
    fun sync() {
        val ctx = context ?: return
        val done = page.isDone()
        with(binding) {
            iconTile.background = GradientDrawable().apply {
                setColor(ctx.themeColor(com.google.android.material.R.attr.colorPrimaryContainer))
                cornerRadius = 20 * ctx.resources.displayMetrics.density
            }
            stepIcon.setImageDrawable(ctx.mdi(page.icon, ctx.themeColor(com.google.android.material.R.attr.colorOnPrimaryContainer), 32))
            stepText.text = page.getStepText(ctx)
            titleText.text = page.getTitle(ctx)
            hintText.text = page.getHintText(ctx, selectedModel)
            if (page == SetupPage.Pinyin) {
                actionButton.visibility = View.GONE
                return
            }
            if (page == SetupPage.Model) {
                toggleHolder?.apply {
                    removeAllViews()
                    addView(ctx.inferenceModeToggle(ctx.inferenceTierLabels(library?.refiner != null), tier.ordinal) { i ->
                        chosen = InferenceTier.entries[i]
                        // 换了模式：下载中的组合作废，下载完的文件留下但不启用
                        PleromaActivation.shared.cancel()
                        sync()
                        (activity as? SetupActivity)?.updateButtons()
                    }, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, ctx.inferenceToggleHeight()))
                }
                if (tier != InferenceTier.SINGLE) {
                    syncFused()
                    return
                }
            }
            val showModels = page == SetupPage.Model && !done && models.isNotEmpty()
            modelOptions.visibility = if (showModels) View.VISIBLE else View.GONE
            if (showModels) {
                val recommendedId = SuzuModels.default.id
                ctx.fillRadioCards(
                    modelOptions,
                    models.map {
                        val badge = if (it.id == recommendedId) getString(R.string.suzu_recommended) else null
                        SheetOption(it.title, "${it.sizeMb} MB", badge)
                    },
                    models.indexOfFirst { it.id == selectedModel.id },
                    enabled = SuzuAssets.state(SuzuAsset.Model) !is SuzuAssets.State.Downloading,
                ) { i ->
                    selectedModel = models[i]
                    sync()
                }
            }
            val showActionButton = !done && page.isActionAvailable()
            actionButton.visibility = if (showActionButton) View.VISIBLE else View.GONE
            actionButton.text = page.getButtonText(ctx)
            actionButton.setOnClickListener { page.getButtonAction(requireActivity(), selectedModel) }
            val percent = page.downloadPercent()
            progressBar.visibility = if (percent != null) View.VISIBLE else View.GONE
            progressBar.progress = percent ?: 0
            secondaryButton.visibility = View.GONE
            doneRow.visibility = if (done) View.VISIBLE else View.GONE
            doneIcon.setImageDrawable(ctx.mdi("check_circle", ctx.themeColor(androidx.appcompat.R.attr.colorPrimary)))
        }
    }

    // ---- 推理模式一步的交织和汇流：选组合，模型没下载就下载，下载完自动启用

    private val library get() = PleromaCore.library()

    /** 名录里没有精排模型时，汇流按交织处理 */
    private val tier get() = if (chosen == InferenceTier.HENOSIS && library?.refiner == null) InferenceTier.SYZYGY else chosen
    private val henosis get() = tier == InferenceTier.HENOSIS

    private fun shortTitle(id: String) = library?.models?.firstOrNull { it.id == id }?.shortTitle ?: id

    private fun usablePresets(): List<PleromaCore.Preset> {
        val lib = library ?: return emptyList()
        return lib.presets.filter { p ->
            listOf(p.a, p.b).all { id -> lib.models.firstOrNull { it.id == id }?.let { it.available || it.canDownload } == true }
        }
    }

    private fun missingOf(p: PleromaCore.Preset) = PleromaActivation.shared.missingOf(combinationOf(p))

    private fun applied(p: PleromaCore.Preset): Boolean {
        val s = PleromaCore.selection() ?: return false
        return s.enabled && s.mode != "single" && s.id_a == p.a && s.id_b == p.b && abs(s.weight_a - p.weight_a) < 0.005 && s.refine == henosis
    }

    private fun syncFused() {
        val ctx = context ?: return
        val presets = usablePresets()
        val preset = presets.firstOrNull { it.id == presetId }
            ?: presets.firstOrNull { applied(it) }
            ?: presets.firstOrNull { it.id == "general" }
            ?: presets.firstOrNull()
        val download = PleromaDownloads.state.value?.takeIf { it.id == PleromaDownloads.COMBINATION }
        val missing = preset?.let(::missingOf).orEmpty()
        val mb = (missing.sumOf { it.size + it.vocab_size } + 500_000) / 1_000_000
        val done = preset != null && applied(preset)
        with(binding) {
            hintText.text = buildString {
                append(getString(R.string.suzu_setup_inference_hint))
                when {
                    download != null -> append("\n\n").append(getString(R.string.suzu_pleroma_download_progress, download.percent))
                    missing.isNotEmpty() -> append("\n\n").append(getString(R.string.suzu_setup_inference_needs, mb))
                    preset != null -> append("\n\n").append(getString(R.string.suzu_setup_inference_ready))
                }
            }
            modelOptions.visibility = if (presets.isNotEmpty()) View.VISIBLE else View.GONE
            ctx.fillRadioCards(
                modelOptions,
                presets.map { p ->
                    val a = (p.weight_a * 100).roundToInt()
                    val badge = if (missingOf(p).isNotEmpty()) getString(R.string.suzu_pleroma_badge_download) else null
                    val refiner = if (henosis) library?.refiner?.let { " + ${it.shortTitle}" }.orEmpty() else ""
                    SheetOption(p.name.ifBlank { p.title }, "${shortTitle(p.a)} $a% + ${shortTitle(p.b)} ${100 - a}%$refiner", badge)
                },
                presets.indexOf(preset),
                enabled = download == null,
            ) { i ->
                presetId = presets[i].id
                PleromaActivation.shared.revise(combinationOf(presets[i]))
                sync()
                (activity as? SetupActivity)?.updateButtons()
            }
            actionButton.visibility = if (preset != null && !done) View.VISIBLE else View.GONE
            actionButton.text = getString(
                when {
                    download != null -> R.string.suzu_pleroma_stop_download
                    missing.isNotEmpty() -> R.string.suzu_download_and_use
                    else -> R.string.suzu_use
                },
            )
            actionButton.setOnClickListener {
                val p = preset ?: return@setOnClickListener
                if (download != null) PleromaDownloads.stop() else use(p)
            }
            progressBar.visibility = if (download != null) View.VISIBLE else View.GONE
            progressBar.progress = download?.percent ?: 0
            secondaryButton.visibility = View.GONE
            doneRow.visibility = if (done) View.VISIBLE else View.GONE
            doneIcon.setImageDrawable(ctx.mdi("check_circle", ctx.themeColor(androidx.appcompat.R.attr.colorPrimary)))
        }
    }

    private fun combinationOf(p: PleromaCore.Preset) = PleromaActivation.Combination(p.a, p.b, p.weight_a, henosis)

    /** 已就绪直接启用，缺资产时下载后启用；下载期间改了选择或切回单模型则不启用。规则与模型页共用 */
    private fun use(p: PleromaCore.Preset) {
        val outcome = PleromaActivation.shared.downloadAndUse(combinationOf(p), ::settled)
        if (outcome !is PleromaActivation.Outcome.Downloading) settled(outcome)
    }

    private fun settled(outcome: PleromaActivation.Outcome) {
        val app = com.osfans.trime.util.appContext
        when (outcome) {
            is PleromaActivation.Outcome.Failed -> {
                val r = outcome.result
                Toast.makeText(app, app.getString(R.string.suzu_pleroma_save_failed, r.errorMessage() ?: r.body), Toast.LENGTH_LONG).show()
            }
            else -> Unit
        }
        if (isAdded) {
            sync()
            (activity as? SetupActivity)?.updateButtons()
        }
    }
}
