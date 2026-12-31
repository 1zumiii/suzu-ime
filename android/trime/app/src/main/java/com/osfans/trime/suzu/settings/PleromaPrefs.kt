/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import android.content.Context
import android.view.Gravity
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import androidx.preference.Preference
import androidx.preference.PreferenceScreen
import com.google.android.material.slider.Slider
import com.osfans.trime.R
import com.osfans.trime.suzu.ai.PleromaActivation
import com.osfans.trime.suzu.ai.AiBackends
import com.osfans.trime.suzu.ai.PleromaCore
import com.osfans.trime.suzu.ai.PleromaDownloads
import com.osfans.trime.ui.common.SheetAction
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.SheetOption
import com.osfans.trime.ui.common.mdiIcon
import com.osfans.trime.ui.common.themeColor
import com.osfans.trime.ui.common.radioSheet
import com.osfans.trime.ui.common.settingsSheet
import com.osfans.trime.util.addCategory
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.jsonPrimitive
import java.util.Locale
import kotlin.math.roundToInt

/** 联合推理里选中的两个模型与权重；模型没下载时只存在页面和 [PleromaActivation] 里，下载完才写入核心 */
private typealias Pair = PleromaActivation.Combination

/**
 * 模型页的推理模式部分：顶部的三档切换（原初、交织、汇流）、组合卡片、“组合配置”分组。
 * 交织可以调组合权重；汇流用默认配比，换成精排模型一行。还差 Ennoia 时先按两个模型运行，下载完再启用精排。
 * 模型库和选择都经核心读写（[PleromaCore]），改完重启推理服务生效。onModeChanged 在切换推理方式后调用，页面据此重建。
 */
class PleromaPrefs(
    private val ctx: Context,
    private val onModeChanged: () -> Unit,
) {
    private var mode: InferenceModePreference? = null
    private var card: InferenceCardPreference? = null
    private var refinerRow: Preference? = null
    private var builtTier: InferenceTier? = null
    private var modelA: Preference? = null
    private var modelB: Preference? = null
    private var weight: Preference? = null
    private var applyRow: AssetPreference? = null
    private var library: PleromaCore.Library? = PleromaCore.library()
    private var sel: PleromaCore.Selection? = PleromaCore.selection()
    private val activation get() = PleromaActivation.shared

    companion object {
        /** 用户切到了联合推理，但组合的模型还没下载完，选择还没写入核心。页面重建时保持联合推理的界面 */
        private var viewFused = false

        /** 用户切到了汇流，但 Ennoia 还没启用 */
        private var viewHenosis = false
        private var draft: Pair? = null

        /** 从新功能介绍过来：缺 Ennoia 时先把页面停在汇流，只是展示，下载才生效 */
        fun previewHenosis() {
            val refiner = PleromaCore.library()?.refiner ?: return
            if (refiner.available) return
            viewFused = true
            viewHenosis = true
        }
    }

    /** 模型库里有模型时才显示切换 */
    val hasLibrary get() = library?.models.orEmpty().isNotEmpty()

    private val applied get() = sel?.enabled == true

    /** 页面按联合推理排版：已启用，或已切过去、等着下载 */
    val enabled get() = hasLibrary && (applied || viewFused)

    private val refiner get() = library?.refiner

    private val tier: InferenceTier
        get() = when {
            !enabled -> InferenceTier.SINGLE
            refiner != null && (viewHenosis || applied && sel?.refine == true) -> InferenceTier.HENOSIS
            else -> InferenceTier.SYZYGY
        }

    fun addMode(screen: PreferenceScreen) {
        if (!hasLibrary) return
        mode = InferenceModePreference(ctx, ctx.inferenceTierLabels(refiner != null)) { which ->
            switchMode(InferenceTier.entries[which])
        }.also(screen::addPreference)
    }

    fun addCard(screen: PreferenceScreen) {
        builtTier = tier
        card = InferenceCardPreference(ctx, tier) { pickPreset() }.also(screen::addPreference)
        applyRow = AssetPreference(ctx).apply {
            title = ctx.getString(R.string.suzu_download_and_use)
            isVisible = false
            setOnPreferenceClickListener {
                // 下载中点按停止
                if (PleromaDownloads.state.value?.id == PleromaDownloads.COMBINATION) PleromaDownloads.stop() else confirmDownload(current())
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
            weight = null
            refinerRow = null
            if (tier == InferenceTier.HENOSIS) {
                refinerRow = Preference(ctx).apply {
                    title = ctx.getString(R.string.suzu_pleroma_refiner)
                    icon = RingsIconDrawable(InferenceTier.GOLD, ctx.iconPx())
                    setOnPreferenceClickListener { confirmDownload(current()); true }
                }.also(::addPreference)
            } else {
                weight = Preference(ctx).apply {
                    title = ctx.getString(R.string.suzu_pleroma_weight)
                    mdiIcon("tune")
                    setOnPreferenceClickListener { editWeight(); true }
                }.also(::addPreference)
            }
        }
    }

    /** “存储”里列出的联合推理模型：已下载、不与“模型”页共用文件的。正在用的不能删 */
    fun storageActions(onChanged: () -> Unit): List<SheetAction> =
        stored.map { model ->
            val inUse = uses(model.id)
            SheetAction(
                title = model.shortTitle,
                subtitle = if (inUse) ctx.getString(R.string.suzu_in_use)
                           else ctx.getString(R.string.suzu_downloaded_size, "${(model.size + 500_000) / 1_000_000} MB"),
                leadingIcon = "chip",
                trailingIcon = if (inUse) null else "delete_outline",
                trailingOnly = true,
            ) { if (!inUse) confirmRemove(model, onChanged) }
        }

    /** 模型库目录里已下载的模型，含精排模型 */
    private val stored
        get() = library?.models.orEmpty().filter { it.available && it.owned } + library?.refiners.orEmpty().filter { it.available }

    val storageCount get() = stored.size

    fun renderDownloads() {
        val download = PleromaDownloads.state.value
        // 缺模型：卡片盖上蒙版，下载和进度都在上面，不再另外显示一行
        val masked = tier != InferenceTier.SINGLE && missingOf(current()).isNotEmpty()
        card?.apply {
            mask = if (masked) maskOf(download) else null
            update()
        }
        applyRow?.apply {
            val combining = download?.takeIf { it.id == PleromaDownloads.COMBINATION }
            val missing = missingOf(current())
            // 已启用时换成要下载的组合，也在这里显示进度
            isVisible = !masked && (combining != null || (!applied && missing.isNotEmpty()))
            percent = combining?.percent
            summary = if (combining != null) {
                ctx.getString(R.string.suzu_pleroma_download_tap_stop, combining.percent)
            } else {
                ctx.getString(R.string.suzu_pleroma_needs, missing.joinToString("、") { it.shortTitle }, mb(missing))
            }
            isEnabled = download == null || combining?.stopping == false
        }
    }

    private fun maskOf(download: PleromaDownloads.State?): InferenceCardPreference.Mask {
        val p = current()
        val missing = missingOf(p)
        val combining = download?.takeIf { it.id == PleromaDownloads.COMBINATION }
        val size = String.format(Locale.ROOT, "%.1f MB", missing.sumOf { it.size + it.vocab_size } / 1e6)
        val enabled = if (download == null) missing.all { it.canDownload } else combining?.stopping == false
        val henosis = tier == InferenceTier.HENOSIS
        val title = if (henosis && missing.any { it.refiner }) ctx.getString(R.string.suzu_ennoia_invite)
                    else ctx.getString(
                        R.string.suzu_pleroma_invite,
                        missing.joinToString("、") { it.shortTitle },
                        if (henosis) "Henosis" else "Syzygy",
                    )
        // 只缺 Ennoia 时不用换组合
        val other = usablePresets.size > 1 && missing.any { !it.refiner }
        return InferenceCardPreference.Mask(title, size, combining?.percent, enabled, other) {
            if (combining != null) PleromaDownloads.stop() else if (p != null) startDownload(p)
        }
    }

    private fun confirmRemove(model: PleromaCore.Model, onChanged: () -> Unit) {
        ctx.settingsSheet(
            icon = "delete_outline",
            title = ctx.getString(R.string.suzu_delete_title, model.shortTitle),
            message = ctx.getString(R.string.suzu_redownload_needed),
            cancel = ctx.getString(android.R.string.cancel),
            destructive = true,
            confirm = SheetButton(ctx.getString(R.string.suzu_delete)) {
                val result = PleromaCore.remove(model.id)
                if (!result.ok) Toast.makeText(ctx, result.errorMessage() ?: ctx.getString(R.string.suzu_file_save_failed), Toast.LENGTH_LONG).show()
                render()
                onChanged()
            },
        ).show()
    }

    private fun uses(id: String): Boolean {
        val selected = sel?.takeIf { it.enabled } ?: return false
        if (id == refiner?.id) return selected.mode != "single" && selected.refine
        return if (selected.mode == "single") id == selected.id_single else id == selected.id_a || id == selected.id_b
    }

    private fun model(id: String) = library?.models?.firstOrNull { it.id == id }

    /** 能用或能下载的模型 */
    private fun usable(m: PleromaCore.Model) = m.available || m.canDownload

    private fun missingOf(p: Pair?): List<PleromaCore.Model> =
        if (p == null) emptyList()
        else listOf(p.a, p.b).mapNotNull { id -> model(id)?.takeIf { !it.available } } +
            listOfNotNull(refiner?.takeIf { p.henosis && !it.available })

    /** 启用结果的提示：失败时显示核心给的原因，返回是否已启用 */
    private fun report(outcome: PleromaActivation.Outcome, context: Context = ctx): Boolean = when (outcome) {
        is PleromaActivation.Outcome.Applied -> true
        is PleromaActivation.Outcome.Failed -> {
            val r = outcome.result
            Toast.makeText(context, context.getString(R.string.suzu_pleroma_save_failed, r.errorMessage() ?: r.body), Toast.LENGTH_LONG).show()
            false
        }
        else -> false
    }

    private fun mb(models: List<PleromaCore.Model>) = (models.sumOf { it.size + it.vocab_size } + 500_000) / 1_000_000

    /** 预设里两个模型都能用或能下载的 */
    private val usablePresets
        get(): List<PleromaCore.Preset> =
            library?.presets.orEmpty().filter { p -> listOf(p.a, p.b).all { id -> model(id)?.let(::usable) == true } }

    /** 卡片上显示的组合：已启用时是核心里的选择，否则是待下载的组合，再否则是上次的选择或“综合增强” */
    private fun current(): Pair? = currentPair()?.copy(henosis = tier == InferenceTier.HENOSIS)

    private fun currentPair(): Pair? {
        val s = sel
        if (s != null && s.enabled) return Pair(s.id_a, s.id_b, s.weight_a)
        draft?.let { return it }
        if (s != null && model(s.id_a) != null && model(s.id_b) != null && s.id_a != s.id_b) return Pair(s.id_a, s.id_b, s.weight_a)
        val p = usablePresets.firstOrNull { it.id == "general" } ?: usablePresets.firstOrNull() ?: return null
        return Pair(p.a, p.b, p.weight_a)
    }

    private fun presetOf(p: Pair?) =
        library?.presets.orEmpty().firstOrNull { p != null && it.a == p.a && it.b == p.b && kotlin.math.abs(it.weight_a - p.weightA) < 0.005 }

    /** 汇流不能调配比：有预设的按预设，没有的保持原样 */
    private fun tuned(p: Pair): Pair {
        val preset = library?.presets.orEmpty().firstOrNull { it.a == p.a && it.b == p.b } ?: return p
        return p.copy(weightA = preset.weight_a)
    }

    /** 交给 [PleromaActivation] 启用。只差 Ennoia 时先启用两个模型，页面仍停在汇流 */
    private fun activate(p: Pair): PleromaActivation.Outcome {
        val outcome = activation.choose(p)
        if (!p.henosis || outcome !is PleromaActivation.Outcome.NeedsDownload || outcome.missing.any { !it.refiner }) return outcome
        val s = sel
        val base = p.copy(henosis = false)
        if (s != null && applied && s.mode != "single" && Pair(s.id_a, s.id_b, s.weight_a) == base) {
            activation.cancel()
            return PleromaActivation.Outcome.Applied(base)
        }
        return activation.choose(base)
    }

    /** 选了一个组合：模型都在就直接用，否则留在页面上并提示下载。下载中的旧组合随之作废 */
    private fun choose(p: Pair, prompt: Boolean = true) {
        val outcome = activate(p)
        if (outcome !is PleromaActivation.Outcome.NeedsDownload) {
            draft = null
            report(outcome)
            render()
            return
        }
        draft = p
        viewFused = true
        render()
        // 还没启用时蒙版上就有下载按钮，不再弹窗
        if (prompt && applied) confirmDownload(p)
    }

    private fun confirmDownload(p: Pair?) {
        p ?: return
        val missing = missingOf(p)
        if (missing.isEmpty() || missing.any { !it.canDownload }) return
        ctx.settingsSheet(
            icon = "download",
            title = ctx.getString(R.string.suzu_pleroma_confirm_title),
            message = ctx.getString(R.string.suzu_pleroma_confirm_message, missing.joinToString("、") { it.shortTitle }, mb(missing)),
            cancel = ctx.getString(android.R.string.cancel),
            confirm = SheetButton(ctx.getString(R.string.suzu_download_and_use)) { startDownload(p) },
        ).show()
    }

    /** 下载完成时由 [PleromaActivation] 决定是否写入：期间改了选择或切回单模型就不写 */
    private fun startDownload(p: Pair) {
        val app = ctx.applicationContext
        activation.downloadAndUse(p) { outcome ->
            if (outcome is PleromaActivation.Outcome.Applied && draft == outcome.combination) draft = null
            report(outcome, app)
        }
        renderDownloads()
    }

    fun render() {
        library = PleromaCore.library()
        sel = PleromaCore.selection()
        if (applied) viewFused = false
        if (applied && sel?.refine == true) viewHenosis = false
        // 停在汇流、组合已在用，而 Ennoia 已下载：启用精排。写不进去就退回交织，不反复尝试
        if (viewHenosis && applied && refiner?.available == true) {
            current()?.let { report(activation.choose(it)) }
            viewHenosis = false
            sel = PleromaCore.selection()
        }
        // 模式变了（如精排没启用成功），卡片和分组要换一套，由页面重建
        if (builtTier != null && builtTier != tier) return onModeChanged()
        val s = sel ?: PleromaCore.Selection()
        mode?.apply {
            selected = tier.ordinal
            update()
        }
        val p = current()
        val a = ((p?.weightA ?: s.weight_a) * 100).roundToInt().coerceIn(0, 100)
        val ta = titleOf(p?.a ?: s.id_a)
        val tb = titleOf(p?.b ?: s.id_b)
        val missing = missingOf(p)
        card?.apply {
            name = if (applied) s.preset.ifBlank { ctx.getString(R.string.suzu_pleroma_custom) }
                   else presetOf(p)?.let { it.name.ifBlank { it.title } } ?: ctx.getString(R.string.suzu_pleroma_custom)
            // 已加载时不写：权重条两端已经写了两个模型
            status = if (applied) statusText(s) else if (missing.isNotEmpty()) ctx.getString(R.string.suzu_pleroma_needs_download) else null
            weights = InferenceCardPreference.Weights("$ta · $a%", "${100 - a}% · $tb", a)
            ennoia = refiner?.takeIf { p?.henosis == true }?.let { ennoiaOf(it, s) }
            action = ctx.getString(R.string.suzu_pleroma_pick_preset)
            update()
        }
        modelA?.summary = ta
        modelB?.summary = tb
        weight?.summary = ctx.getString(R.string.suzu_pleroma_weight_summary, a, 100 - a)
        refinerRow?.apply {
            val downloaded = refiner?.available == true
            summary = if (downloaded) refiner?.shortTitle else ctx.getString(R.string.suzu_ennoia_missing)
            isSelectable = !downloaded
        }
        renderDownloads()
    }

    private fun ennoiaOf(refiner: PleromaCore.Model, s: PleromaCore.Selection): InferenceCardPreference.Ennoia {
        val active = s.refine && (s.status?.get("loaded") as? JsonObject)?.containsKey("refiner") == true
        val state = when {
            !refiner.available -> R.string.suzu_ennoia_missing
            active -> R.string.suzu_ennoia_ready
            else -> R.string.suzu_ennoia_idle
        }
        return InferenceCardPreference.Ennoia(ctx.getString(state), String.format(Locale.ROOT, "%.1f MB", refiner.size / 1e6), active)
    }

    /** 切换推理模式。组合沿用上次的，没有就用“综合增强”。模型没下载也切过去，再提示下载 */
    private fun switchMode(next: InferenceTier) {
        viewHenosis = next == InferenceTier.HENOSIS
        if (next == InferenceTier.SINGLE) {
            viewFused = false
            draft = null
            activation.cancel()
            if (applied && !save { PleromaCore.setEnabled(false) }) return
        } else {
            val base = currentPair()?.copy(henosis = viewHenosis) ?: return render()
            val p = if (viewHenosis) tuned(base) else base
            val outcome = activate(p)
            if (outcome is PleromaActivation.Outcome.NeedsDownload) {
                draft = p
                viewFused = true
            } else {
                draft = null
                if (!report(outcome)) return render()
            }
        }
        onModeChanged()
    }

    private fun titleOf(id: String): String =
        library?.models?.firstOrNull { it.id == id }?.shortTitle ?: ctx.getString(R.string.suzu_pleroma_unset)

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
            options = list.map { SheetOption(it.shortTitle, it.note, badgeIf(!it.available)) },
            selected = list.indexOfFirst { it.id == now },
        ) { which ->
            val id = list[which].id
            // 选了另一边正在用的模型时两边互换，同 Mac
            val next = if (slot == "id_a") p.copy(a = id, b = if (id == p.b) p.a else p.b)
                       else p.copy(a = if (id == p.a) p.b else p.a, b = id)
            choose(if (p.henosis) tuned(next) else next)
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
        ) { which -> list[which].let { preset -> choose(Pair(preset.a, preset.b, preset.weight_a, henosis = p?.henosis == true)) } }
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
                    draft = s.copy(weightA = w).also(activation::revise)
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
        AiBackends.reloadIfRunning(ctx.applicationContext)
        render()
        return true
    }
}

/** 切换条上的名字，顺序同 [InferenceTier]；名录里没有精排模型时不列汇流 */
fun Context.inferenceTierLabels(henosis: Boolean): List<CharSequence> =
    listOfNotNull(
        getString(R.string.suzu_pleroma_mode_single),
        getString(R.string.suzu_pleroma_mode_fused),
        if (henosis) getString(R.string.suzu_pleroma_mode_henosis) else null,
    )

/** 和 MDI 图标同样大小（24dp） */
private fun android.content.Context.iconPx() = (24 * resources.displayMetrics.density).toInt()
