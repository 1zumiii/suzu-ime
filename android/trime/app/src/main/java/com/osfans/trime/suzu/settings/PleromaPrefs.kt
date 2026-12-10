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
import com.osfans.trime.suzu.AiDaemonLauncher
import com.osfans.trime.suzu.ai.PleromaCore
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
    private var library: PleromaCore.Library? = PleromaCore.library()
    private var sel: PleromaCore.Selection? = PleromaCore.selection()

    /** 模型库里有模型时才显示切换 */
    val hasLibrary get() = library?.models.orEmpty().isNotEmpty()

    val enabled get() = hasLibrary && sel?.enabled == true

    fun addMode(screen: PreferenceScreen) {
        if (!hasLibrary) return
        mode = InferenceModePreference(
            ctx,
            listOf(ctx.getString(R.string.suzu_pleroma_mode_single), ctx.getString(R.string.suzu_pleroma_mode_fused)),
        ) { which -> switchMode(which == 1) }.also(screen::addPreference)
    }

    fun addCard(screen: PreferenceScreen) {
        card = PleromaCardPreference(ctx) { pickPreset() }.also(screen::addPreference)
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

    fun render() {
        library = PleromaCore.library()
        sel = PleromaCore.selection()
        val s = sel ?: PleromaCore.Selection()
        mode?.apply {
            selected = if (s.enabled) 1 else 0
            update()
        }
        val a = (s.weight_a * 100).roundToInt().coerceIn(0, 100)
        val ta = titleOf(s.id_a)
        val tb = titleOf(s.id_b)
        card?.apply {
            label = ctx.getString(R.string.suzu_pleroma_card_label)
            name = s.preset.ifBlank { ctx.getString(R.string.suzu_pleroma_custom) }
            status = statusText(s)   // 已加载时不写：权重条两端已经写了两个模型
            left = "$ta · $a%"
            right = "${100 - a}% · $tb"
            weightA = a
            action = ctx.getString(R.string.suzu_pleroma_pick_preset)
            update()
        }
        modelA?.summary = ta
        modelB?.summary = tb
        weight?.summary = ctx.getString(R.string.suzu_pleroma_weight_summary, a, 100 - a)
    }

    /** 切到 Syzygy：之前没选过两个模型时用第一个推荐组合 */
    private fun switchMode(fused: Boolean) {
        val s = sel
        val first = library?.presets?.firstOrNull()
        val ok = when {
            !fused -> save { PleromaCore.setEnabled(false) }
            (s == null || s.id_a.isEmpty() || s.id_b.isEmpty()) && first != null ->
                save { PleromaCore.setPair(first.a, first.b, first.weight_a) }.also { if (it) save { PleromaCore.setEnabled(true) } }
            else -> save { PleromaCore.setEnabled(true) }
        }
        if (!ok) return render()
        onModeChanged()
        // 切到联合推理时换上 Pleroma 主题（只这一次），切回单模型时还原；界面由 MainActivity 重建
        PleromaTheme.onInferenceModeChanged(fused)
    }

    private fun titleOf(id: String): String =
        library?.models?.firstOrNull { it.id == id }?.title ?: ctx.getString(R.string.suzu_pleroma_unset)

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

    private fun pickModel(slot: String) {
        val models = library?.models.orEmpty()
        // A 是通才，B 可以是通才或专家
        val list = if (slot == "id_a") models.filter { !it.expert } else models
        val current = if (slot == "id_a") sel?.id_a else sel?.id_b
        ctx.radioSheet(
            icon = "layers_outline",
            title = ctx.getString(if (slot == "id_a") R.string.suzu_pleroma_model_a else R.string.suzu_pleroma_model_b),
            options = list.map { m ->
                SheetOption(m.title, if (m.available) m.note else ctx.getString(R.string.suzu_pleroma_missing_file))
            },
            selected = list.indexOfFirst { it.id == current },
        ) { which -> save { PleromaCore.setModel(slot, list[which].id) } }
    }

    private fun pickPreset() {
        val list = library?.presets.orEmpty()
        val s = sel
        ctx.radioSheet(
            icon = "star_outline",
            title = ctx.getString(R.string.suzu_pleroma_presets),
            options = list.map { p ->
                val a = (p.weight_a * 100).roundToInt()
                SheetOption(p.name.ifBlank { p.title }, "${titleOf(p.a)} $a% + ${titleOf(p.b)} ${100 - a}%")
            },
            selected = list.indexOfFirst { s != null && it.a == s.id_a && it.b == s.id_b && it.weight_a == s.weight_a },
        ) { which -> list[which].let { p -> save { PleromaCore.setPair(p.a, p.b, p.weight_a) } } }
    }

    /** 滑杆上方左右两端分别是模型 A、模型 B 与各自的占比，拖动时跟着变 */
    private fun editWeight() {
        val s = sel ?: return
        val ta = titleOf(s.id_a)
        val tb = titleOf(s.id_b)
        val start = ((s.weight_a * 100).roundToInt() / 5 * 5).coerceIn(0, 100)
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
                save { PleromaCore.setWeight(slider.value.roundToInt() / 100.0) }
            },
        ).show()
    }

    /** 写选择；成功就重启推理服务，失败提示核心给的原因。返回是否成功（开关用它决定要不要变） */
    private fun save(write: () -> PleromaCore.Result): Boolean {
        val r = write()
        if (!r.ok) {
            Toast.makeText(ctx, ctx.getString(R.string.suzu_pleroma_save_failed, r.body), Toast.LENGTH_LONG).show()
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
