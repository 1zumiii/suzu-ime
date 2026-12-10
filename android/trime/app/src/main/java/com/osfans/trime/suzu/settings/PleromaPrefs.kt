/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import android.content.Context
import android.os.Handler
import android.os.Looper
import android.view.Gravity
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import androidx.preference.Preference
import androidx.preference.PreferenceScreen
import com.google.android.material.slider.Slider
import com.osfans.trime.R
import com.osfans.trime.suzu.AiDaemonLauncher
import com.osfans.trime.suzu.ai.PleromaCore
import com.osfans.trime.suzu.ai.PleromaDownloads
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.SheetOption
import com.osfans.trime.ui.common.mdiIcon
import com.osfans.trime.ui.common.themeColor
import com.osfans.trime.ui.common.radioSheet
import com.osfans.trime.ui.common.settingsSheet
import com.osfans.trime.util.addCategory
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.jsonPrimitive
import kotlin.math.roundToInt

/**
 * 模型页的组合推理（Syzygy）部分：顶部的推理方式切换、组合卡片、“组合配置”分组（模型 A、模型 B、组合权重）。
 * 模型库和选择都经核心读写（[PleromaCore]），改完重启推理服务生效。onModeChanged 在切换推理方式后调用，页面据此重建。
 */
class PleromaPrefs(
    private val ctx: Context,
    private val onModeChanged: () -> Unit,
) {
    private var mode: InferenceModePreference? = null
    private var card: PleromaCardPreference? = null
    private var modelA: Preference? = null
    private var modelB: Preference? = null
    private var weight: Preference? = null
    private val downloadRows = mutableMapOf<String, AssetPreference>()
    private var stopDownload: Preference? = null
    private var applyRow: AssetPreference? = null
    private var library: PleromaCore.Library? = PleromaCore.library()
    private var sel: PleromaCore.Selection? = PleromaCore.selection()

    /** 联合推理里选中的两个模型与权重；模型没下载时只存在这里，下载完才写入核心 */
    private data class Pair(val a: String, val b: String, val weightA: Double)

    companion object {
        /** 用户切到了联合推理，但组合的模型还没下载完，选择还没写入核心。页面重建时保持联合推理的界面 */
        private var viewFused = false
        private var draft: Pair? = null
    }

    /** 模型库里有模型时才显示切换 */
    val hasLibrary get() = library?.models.orEmpty().isNotEmpty()

    private val applied get() = sel?.enabled == true

    /** 页面按联合推理排版：已启用，或已切过去、等着下载 */
    val enabled get() = hasLibrary && (applied || viewFused)

    fun addMode(screen: PreferenceScreen) {
        if (!hasLibrary) return
        mode = InferenceModePreference(
            ctx,
            listOf(ctx.getString(R.string.suzu_pleroma_mode_single), ctx.getString(R.string.suzu_pleroma_mode_fused)),
        ) { which -> switchMode(which == 1) }.also(screen::addPreference)
    }

    fun addCard(screen: PreferenceScreen) {
        card = PleromaCardPreference(ctx) { pickPreset() }.also(screen::addPreference)
        applyRow = AssetPreference(ctx).apply {
            title = ctx.getString(R.string.suzu_download_and_use)
            isVisible = false
            setOnPreferenceClickListener {
                confirmDownload(current())
                true
            }
        }.also(screen::addPreference)
    }

    fun addConfig(screen: PreferenceScreen) {
        screen.addCategory(ctx.getString(R.string.suzu_cat_pleroma)) {
            modelA = Preference(ctx).apply {
                title = ctx.getString(R.string.suzu_pleroma_model_a)
                icon = BaseModelIconDrawable(ctx.themeColor(androidx.appcompat.R.attr.colorPrimary), ctx.iconPx())
                setOnPreferenceClickListener { pickModel("id_a"); true }
            }.also(::addPreference)
            modelB = Preference(ctx).apply {
                title = ctx.getString(R.string.suzu_pleroma_model_b)
                icon = PartnerModelIconDrawable(ctx.themeColor(androidx.appcompat.R.attr.colorPrimary), ctx.iconPx())
                setOnPreferenceClickListener { pickModel("id_b"); true }
            }.also(::addPreference)
            weight = Preference(ctx).apply {
                title = ctx.getString(R.string.suzu_pleroma_weight)
                mdiIcon("tune")
                setOnPreferenceClickListener { editWeight(); true }
            }.also(::addPreference)
        }
    }

    /** 模型列表只在联合推理下显示；单模型时由“存储”管理已下载的模型 */
    fun addDownloads(screen: PreferenceScreen) {
        if (!enabled) return
        screen.addCategory(ctx.getString(R.string.suzu_pleroma_assets)) {
            for (model in library?.models.orEmpty()) {
                downloadRows[model.id] = AssetPreference(ctx).apply {
                    title = model.title
                    setOnPreferenceClickListener {
                        manageAsset(model.id)
                        true
                    }
                }.also(::addPreference)
            }
            stopDownload = Preference(ctx).apply {
                isVisible = false
                title = ctx.getString(R.string.suzu_pleroma_stop_download)
                mdiIcon("stop")
                setOnPreferenceClickListener {
                    PleromaDownloads.stop()
                    true
                }
            }.also(::addPreference)
        }
    }

    fun renderDownloads() {
        val download = PleromaDownloads.state.value
        for (model in library?.models.orEmpty()) {
            val row = downloadRows[model.id] ?: continue
            val running = download?.takeIf { it.id == model.id }
            val inUse = uses(model.id)
            row.percent = running?.percent
            row.summary = when {
                running != null -> ctx.getString(R.string.suzu_pleroma_download_progress, running.percent)
                inUse -> ctx.getString(R.string.suzu_in_use)
                model.available && !model.owned -> ctx.getString(R.string.suzu_pleroma_reused)
                model.available -> ctx.getString(R.string.suzu_downloaded_size, "${(model.size + 500_000) / 1_000_000} MB")
                PleromaDownloads.hasPartial(model) -> ctx.getString(R.string.suzu_pleroma_resume_download)
                model.canDownload -> ctx.getString(R.string.suzu_needs_download_size, (model.size + 500_000) / 1_000_000)
                else -> ctx.getString(R.string.suzu_pleroma_missing_file)
            }
            row.isEnabled = download == null && !inUse && (if (model.available) model.owned else model.canDownload)
        }
        applyRow?.apply {
            val combining = download?.takeIf { it.id == PleromaDownloads.COMBINATION }
            val missing = missingOf(current())
            isVisible = !applied && (combining != null || missing.isNotEmpty())
            percent = combining?.percent
            summary = if (combining != null) {
                ctx.getString(R.string.suzu_pleroma_download_progress, combining.percent)
            } else {
                ctx.getString(R.string.suzu_pleroma_needs, missing.joinToString("、") { it.pickerTitle }, mb(missing))
            }
            isEnabled = download == null
        }
        stopDownload?.apply {
            isVisible = download != null
            isEnabled = download?.stopping == false
        }
    }

    private fun manageAsset(id: String) {
        val model = library?.models?.firstOrNull { it.id == id } ?: return
        if (!model.available) {
            PleromaDownloads.start(model)
            return
        }
        if (!model.owned || uses(id)) return
        ctx.settingsSheet(
            icon = "delete_outline",
            title = ctx.getString(R.string.suzu_delete_title, model.title),
            message = ctx.getString(R.string.suzu_redownload_needed),
            cancel = ctx.getString(android.R.string.cancel),
            destructive = true,
            confirm = SheetButton(ctx.getString(R.string.suzu_delete)) {
                val result = PleromaCore.remove(id)
                if (!result.ok) Toast.makeText(ctx, result.errorMessage() ?: ctx.getString(R.string.suzu_file_save_failed), Toast.LENGTH_LONG).show()
                render()
            },
        ).show()
    }

    private fun uses(id: String): Boolean {
        val selected = sel?.takeIf { it.enabled } ?: return false
        return if (selected.mode == "single") id == selected.id_single else id == selected.id_a || id == selected.id_b
    }

    private fun model(id: String) = library?.models?.firstOrNull { it.id == id }

    /** 能用或能下载的模型 */
    private fun usable(m: PleromaCore.Model) = m.available || m.canDownload

    private fun missingOf(p: Pair?): List<PleromaCore.Model> =
        if (p == null) emptyList() else listOf(p.a, p.b).mapNotNull { id -> model(id)?.takeIf { !it.available } }

    private fun mb(models: List<PleromaCore.Model>) = (models.sumOf { it.size + it.vocab_size } + 500_000) / 1_000_000

    /** 预设里两个模型都能用或能下载的 */
    private val usablePresets
        get(): List<PleromaCore.Preset> =
            library?.presets.orEmpty().filter { p -> listOf(p.a, p.b).all { id -> model(id)?.let(::usable) == true } }

    /** 卡片上显示的组合：已启用时是核心里的选择，否则是待下载的组合，再否则是上次的选择或“综合增强” */
    private fun current(): Pair? {
        val s = sel
        if (s != null && s.enabled) return Pair(s.id_a, s.id_b, s.weight_a)
        draft?.let { return it }
        if (s != null && model(s.id_a) != null && model(s.id_b) != null && s.id_a != s.id_b) return Pair(s.id_a, s.id_b, s.weight_a)
        val p = usablePresets.firstOrNull { it.id == "general" } ?: usablePresets.firstOrNull() ?: return null
        return Pair(p.a, p.b, p.weight_a)
    }

    private fun presetOf(p: Pair?) =
        library?.presets.orEmpty().firstOrNull { p != null && it.a == p.a && it.b == p.b && kotlin.math.abs(it.weight_a - p.weightA) < 0.005 }

    /** 选了一个组合：模型都在就直接用，否则留在页面上并提示下载 */
    private fun choose(p: Pair, prompt: Boolean = true) {
        val missing = missingOf(p)
        if (missing.isEmpty()) {
            draft = null
            save { PleromaCore.setPair(p.a, p.b, p.weightA, enable = true) }
            return
        }
        draft = p
        viewFused = true
        render()
        if (prompt) confirmDownload(p)
    }

    private fun confirmDownload(p: Pair?) {
        p ?: return
        val missing = missingOf(p)
        if (missing.isEmpty() || missing.any { !it.canDownload }) return
        val app = ctx.applicationContext
        ctx.settingsSheet(
            icon = "download",
            title = ctx.getString(R.string.suzu_pleroma_confirm_title),
            message = ctx.getString(R.string.suzu_pleroma_confirm_message, missing.joinToString("、") { it.pickerTitle }, mb(missing)),
            cancel = ctx.getString(android.R.string.cancel),
            confirm = SheetButton(ctx.getString(R.string.suzu_download_and_use)) {
                PleromaDownloads.startCombination(missing) {
                    Handler(Looper.getMainLooper()).post {
                        val r = PleromaCore.setPair(p.a, p.b, p.weightA, enable = true)
                        if (r.ok) {
                            if (draft == p) draft = null
                            AiDaemonLauncher.reloadIfRunning(app)
                        } else {
                            Toast.makeText(app, app.getString(R.string.suzu_pleroma_save_failed, r.errorMessage() ?: r.body), Toast.LENGTH_LONG).show()
                        }
                    }
                }
                renderDownloads()
            },
        ).show()
    }

    fun render() {
        library = PleromaCore.library()
        sel = PleromaCore.selection()
        val s = sel ?: PleromaCore.Selection()
        if (s.enabled) viewFused = false
        mode?.apply {
            selected = if (enabled) 1 else 0
            update()
        }
        val p = current()
        val a = ((p?.weightA ?: s.weight_a) * 100).roundToInt().coerceIn(0, 100)
        val ta = titleOf(p?.a ?: s.id_a)
        val tb = titleOf(p?.b ?: s.id_b)
        val missing = missingOf(p)
        card?.apply {
            label = ctx.getString(R.string.suzu_pleroma_card_label)
            name = if (applied) s.preset.ifBlank { ctx.getString(R.string.suzu_pleroma_custom) }
                   else presetOf(p)?.let { it.name.ifBlank { it.title } } ?: ctx.getString(R.string.suzu_pleroma_custom)
            // 已加载时不写：权重条两端已经写了两个模型
            status = if (applied) statusText(s) else if (missing.isNotEmpty()) ctx.getString(R.string.suzu_pleroma_needs_download) else null
            left = "$ta · $a%"
            right = "${100 - a}% · $tb"
            weightA = a
            action = ctx.getString(R.string.suzu_pleroma_pick_preset)
            update()
        }
        modelA?.summary = ta
        modelB?.summary = tb
        weight?.summary = ctx.getString(R.string.suzu_pleroma_weight_summary, a, 100 - a)
        renderDownloads()
    }

    /** 切到联合推理：沿用上次的组合，没有就用“综合增强”。模型没下载也切过去，再提示下载 */
    private fun switchMode(fused: Boolean) {
        if (!fused) {
            viewFused = false
            draft = null
            if (applied && !save { PleromaCore.setEnabled(false) }) return
        } else {
            val p = current() ?: return render()
            if (missingOf(p).isEmpty()) {
                draft = null
                if (!save { PleromaCore.setPair(p.a, p.b, p.weightA, enable = true) }) return
            } else {
                draft = p
                viewFused = true
            }
        }
        onModeChanged()
        // 切到联合推理时换上 Pleroma 主题（只这一次），切回单模型时还原；界面由 MainActivity 重建
        PleromaTheme.onInferenceModeChanged(fused)
    }

    private fun titleOf(id: String): String =
        library?.models?.firstOrNull { it.id == id }?.pickerTitle ?: ctx.getString(R.string.suzu_pleroma_unset)

    /** 加载状态由推理服务写（suzu_pleroma_status.json），经核心的读接口带回来。已加载时返回 null，卡片不多写一句 */
    private fun statusText(s: PleromaCore.Selection): String? {
        if (s.load == null) return ctx.getString(R.string.suzu_pleroma_incomplete)
        val st = s.status ?: return ctx.getString(R.string.suzu_pleroma_waiting)
        val state = st["state"]?.jsonPrimitive?.contentOrNull
        val err = st["error"]?.jsonPrimitive?.contentOrNull
        return when {
            state == "failed" && err != null -> ctx.getString(R.string.suzu_pleroma_failed, err)
            state == "loading" -> ctx.getString(R.string.suzu_pleroma_loading)
            state == "ready" && st["loaded"] != null -> null
            else -> ctx.getString(R.string.suzu_pleroma_waiting)
        }
    }

    /** 列表里没下载的选项加“需下载”标签，同 Mac 菜单里的下载图标 */
    private fun badgeIf(missing: Boolean) = if (missing) ctx.getString(R.string.suzu_pleroma_badge_download) else null

    private fun pickModel(slot: String) {
        val models = library?.models.orEmpty().filter(::usable)
        // A 是通才，B 可以是通才或专家
        val list = if (slot == "id_a") models.filter { !it.expert } else models
        val p = current() ?: return
        val now = if (slot == "id_a") p.a else p.b
        if (list.isEmpty()) return
        ctx.radioSheet(
            icon = "layers_outline",
            title = ctx.getString(if (slot == "id_a") R.string.suzu_pleroma_model_a else R.string.suzu_pleroma_model_b),
            options = list.map { SheetOption(it.pickerTitle, it.note, badgeIf(!it.available)) },
            selected = list.indexOfFirst { it.id == now },
        ) { which ->
            val id = list[which].id
            // 选了另一边正在用的模型时两边互换，同 Mac
            val next = if (slot == "id_a") Pair(id, if (id == p.b) p.a else p.b, p.weightA)
                       else Pair(if (id == p.a) p.b else p.a, id, p.weightA)
            choose(next)
        }
    }

    private fun pickPreset() {
        val list = usablePresets
        if (list.isEmpty()) {
            Toast.makeText(ctx, R.string.suzu_pleroma_download_pair, Toast.LENGTH_SHORT).show()
            return
        }
        val p = current()
        ctx.radioSheet(
            icon = "star_outline",
            title = ctx.getString(R.string.suzu_pleroma_presets),
            options = list.map { preset ->
                val a = (preset.weight_a * 100).roundToInt()
                val text = "${titleOf(preset.a)} $a% + ${titleOf(preset.b)} ${100 - a}%"
                SheetOption(preset.name.ifBlank { preset.title }, text, badgeIf(missingOf(Pair(preset.a, preset.b, preset.weight_a)).isNotEmpty()))
            },
            selected = list.indexOfFirst { p != null && it.a == p.a && it.b == p.b && kotlin.math.abs(it.weight_a - p.weightA) < 0.005 },
        ) { which -> list[which].let { preset -> choose(Pair(preset.a, preset.b, preset.weight_a)) } }
    }

    /** 滑杆上方左右两端分别是模型 A、模型 B 与各自的占比，拖动时跟着变 */
    private fun editWeight() {
        val s = current() ?: return
        val ta = titleOf(s.a)
        val tb = titleOf(s.b)
        val start = ((s.weightA * 100).roundToInt() / 5 * 5).coerceIn(0, 100)
        val left = TextView(ctx).apply { setTextAppearance(com.google.android.material.R.style.TextAppearance_Material3_TitleMedium) }
        val right = TextView(ctx).apply {
            setTextAppearance(com.google.android.material.R.style.TextAppearance_Material3_TitleMedium)
            gravity = Gravity.END
        }
        fun show(a: Int) {
            left.text = "$ta · $a%"
            right.text = "${100 - a}% · $tb"
        }
        show(start)
        val slider = Slider(ctx).apply {
            valueFrom = 0f
            valueTo = 100f
            stepSize = 5f
            value = start.toFloat()
            setLabelFormatter { "${it.roundToInt()}% : ${100 - it.roundToInt()}%" }
            addOnChangeListener { _, v, _ -> show(v.roundToInt()) }
        }
        val row = LinearLayout(ctx).apply {
            orientation = LinearLayout.HORIZONTAL
            addView(left, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
            addView(right, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
        }
        val body = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            addView(row)
            addView(slider)
        }
        ctx.settingsSheet(
            icon = "tune",
            title = ctx.getString(R.string.suzu_pleroma_weight),
            message = ctx.getString(R.string.suzu_pleroma_weight_message),
            body = body,
            cancel = ctx.getString(android.R.string.cancel),
            confirm = SheetButton(ctx.getString(android.R.string.ok)) {
                val w = slider.value.roundToInt() / 100.0
                if (applied) {
                    save { PleromaCore.setWeight(w) }
                } else {
                    draft = s.copy(weightA = w)
                    render()
                }
            },
        ).show()
    }

    /** 写选择；成功就重启推理服务，失败提示核心给的原因。返回是否成功（开关用它决定要不要变） */
    private fun save(write: () -> PleromaCore.Result): Boolean {
        val r = write()
        if (!r.ok) {
            Toast.makeText(ctx, ctx.getString(R.string.suzu_pleroma_save_failed, r.errorMessage() ?: r.body), Toast.LENGTH_LONG).show()
            render()
            return false
        }
        AiDaemonLauncher.reloadIfRunning(ctx.applicationContext)
        render()
        return true
    }
}

/** 和 MDI 图标同样大小（24dp） */
private fun android.content.Context.iconPx() = (24 * resources.displayMetrics.density).toInt()
