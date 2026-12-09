/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.dict

import android.content.Context
import android.util.TypedValue
import android.view.Gravity
import android.view.KeyEvent
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.EditorInfo
import android.widget.LinearLayout
import android.widget.TextView
import androidx.core.view.isVisible
import androidx.core.widget.TextViewCompat
import com.google.android.material.R as MR
import com.google.android.material.button.MaterialButton
import com.google.android.material.color.MaterialColors
import com.osfans.trime.R
import com.osfans.trime.ui.common.LabeledField
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.SheetOption
import com.osfans.trime.ui.common.fillRadioCards
import com.osfans.trime.ui.common.onTextChanged
import com.osfans.trime.ui.common.settingsSheet
import java.text.DateFormat
import java.text.NumberFormat
import java.util.Date

/*
 * 外部词库（ime-151）的几个弹窗，结构与文案按 Mac 定稿的词库页规范：
 * 导入只给统计和读音处理方式，不逐条列词；校对读音是导入后可选、可搜索、分批加载的单独入口。
 */

internal fun Context.count(n: Number): String = NumberFormat.getIntegerInstance().format(n)

internal fun Context.formatLabel(format: String) = when (format) {
    "rime_yaml" -> getString(R.string.suzu_udict_format_rime)
    "scel" -> getString(R.string.suzu_udict_format_scel)
    "txt" -> getString(R.string.suzu_udict_format_txt)
    else -> format
}

internal fun Context.modeLabel(mode: String) =
    getString(if (mode == "common") R.string.suzu_udict_mode_common else R.string.suzu_udict_mode_supplement)

/** 行副标题：“搜狗词库 · 3 条”，选了跳过且有待确认时加“ · N 条待确认” */
internal fun Context.dictSummary(d: DictCore.Dict): String =
    if (d.pendingReview > 0) {
        getString(R.string.suzu_udict_summary_pending, formatLabel(d.format), count(d.counts.total), count(d.pendingReview))
    } else {
        getString(R.string.suzu_udict_summary, formatLabel(d.format), count(d.counts.total))
    }

private fun Context.dp(v: Int) = (v * resources.displayMetrics.density).toInt()

private fun Context.label(s: CharSequence, appearance: Int, color: Int = MR.attr.colorOnSurface) = TextView(this).apply {
    text = s
    val tv = TypedValue()
    if (theme.resolveAttribute(appearance, tv, true)) TextViewCompat.setTextAppearance(this, tv.resourceId)
    setTextColor(MaterialColors.getColor(this@label, color, 0))
}

private fun Context.sectionTitle(s: CharSequence) = label(s, MR.attr.textAppearanceTitleSmall, androidx.appcompat.R.attr.colorPrimary).apply {
    setPadding(0, dp(20), 0, dp(4))
}

/** 统计一行：左边名称，右边数字 */
private fun Context.statRow(name: CharSequence, value: CharSequence) = LinearLayout(this).apply {
    orientation = LinearLayout.HORIZONTAL
    setPadding(0, dp(6), 0, dp(6))
    addView(label(name, MR.attr.textAppearanceBodyLarge), LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
    addView(label(value, MR.attr.textAppearanceBodyLarge, MR.attr.colorOnSurfaceVariant))
}

private fun column(ctx: Context) = LinearLayout(ctx).apply { orientation = LinearLayout.VERTICAL }

/** 导入窗口。onImport(名称, 排序策略 supplement/common, 读音处理 skip/include/review) */
internal fun Context.importDictSheet(
    fileName: String,
    preview: DictCore.Preview,
    onImport: (String, String, String) -> Unit,
) {
    val c = preview.counts
    val body = column(this)
    val name = LabeledField(this, getString(R.string.suzu_udict_name), preview.name.ifBlank { fileName })
    body.addView(name.view)

    body.addView(sectionTitle(getString(R.string.suzu_udict_mode)))
    val modes = listOf("supplement", "common")
    var mode = 0
    val modeCards = column(this)
    val modeOptions = listOf(
        SheetOption(getString(R.string.suzu_udict_mode_supplement), getString(R.string.suzu_udict_mode_supplement_desc)),
        SheetOption(getString(R.string.suzu_udict_mode_common), getString(R.string.suzu_udict_mode_common_desc)),
    )
    fun renderModes() {
        fillRadioCards(modeCards, modeOptions, mode, true) {
            mode = it
            renderModes()
        }
    }
    renderModes()
    body.addView(modeCards)

    body.addView(sectionTitle(getString(R.string.suzu_udict_analysis)))
    body.addView(statRow(getString(R.string.suzu_udict_total), count(c.total)))
    body.addView(statRow(getString(R.string.suzu_udict_certain), count(c.certain)))
    if (c.low_confidence > 0) body.addView(statRow(getString(R.string.suzu_udict_low), count(c.low_confidence)))
    if (c.no_reading > 0) body.addView(statRow(getString(R.string.suzu_udict_no_reading), count(c.no_reading)))

    val pendings = listOf("skip", "include", "review")
    var pending = 0
    var importCount = 0
    var confirmButton: MaterialButton? = null
    fun updateConfirm() {
        confirmButton?.isEnabled = importCount > 0 && !name.input.text.isNullOrBlank()
    }
    val willImport = label("", MR.attr.textAppearanceBodyMedium, MR.attr.colorOnSurfaceVariant).apply { setPadding(0, dp(16), 0, 0) }
    fun renderCount() {
        val n = if (pendings[pending] == "include") c.certain + c.low_confidence else c.certain
        importCount = n
        willImport.text = getString(R.string.suzu_udict_will_import, count(n))
        updateConfirm()
    }
    if (c.low_confidence > 0) {
        body.addView(sectionTitle(getString(R.string.suzu_udict_pending)))
        val cards = column(this)
        val options = listOf(
            SheetOption(getString(R.string.suzu_udict_pending_skip), getString(R.string.suzu_udict_pending_skip_desc)),
            SheetOption(getString(R.string.suzu_udict_pending_include), getString(R.string.suzu_udict_pending_include_desc)),
            SheetOption(getString(R.string.suzu_udict_pending_review), getString(R.string.suzu_udict_pending_review_desc)),
        )
        fun render() {
            fillRadioCards(cards, options, pending, true) {
                pending = it
                render()
                renderCount()
            }
        }
        render()
        body.addView(cards)
    }
    renderCount()
    body.addView(willImport)

    settingsSheet(
        icon = "book_plus_outline",
        title = getString(R.string.suzu_udict_import_title),
        message = fileName,
        body = body,
        cancel = getString(android.R.string.cancel),
        confirm = SheetButton(getString(R.string.suzu_udict_import_confirm)) {
            onImport(name.input.text?.toString()?.trim().orEmpty(), modes[mode], pendings[pending])
        },
        configureConfirm = { b ->
            confirmButton = b
            updateConfirm()
            name.input.onTextChanged { updateConfirm() }
        },
    ).show()
}

internal fun Context.renameDictSheet(dict: DictCore.Dict, onRename: (String) -> Unit) {
    val field = LabeledField(this, getString(R.string.suzu_udict_name), dict.name)
    settingsSheet(
        icon = "rename_box",
        title = getString(R.string.suzu_udict_rename_title),
        body = field.view,
        cancel = getString(android.R.string.cancel),
        confirm = SheetButton(getString(R.string.suzu_udict_rename_confirm)) {
            val name = field.input.text?.toString()?.trim().orEmpty()
            if (name.isNotEmpty() && name != dict.name) onRename(name)
        },
        configureConfirm = { b -> field.input.onTextChanged { b.isEnabled = !field.input.text.isNullOrBlank() } },
    ).show()
}

internal fun Context.dictDetailsSheet(dict: DictCore.Dict) {
    val c = dict.counts
    val body = column(this)
    fun line(name: Int, value: String) = statRow(getString(name), value)
    body.addView(line(R.string.suzu_udict_detail_format, formatLabel(dict.format)))
    if (dict.source.isNotBlank()) body.addView(line(R.string.suzu_udict_detail_source, dict.source))
    if (dict.imported_at > 0) {
        body.addView(line(R.string.suzu_udict_detail_time, DateFormat.getDateTimeInstance(DateFormat.MEDIUM, DateFormat.SHORT).format(Date(dict.imported_at * 1000))))
    }
    body.addView(line(R.string.suzu_udict_mode, modeLabel(dict.mode)))
    body.addView(sectionTitle(getString(R.string.suzu_udict_analysis)))
    body.addView(line(R.string.suzu_udict_total, count(c.total)))
    body.addView(line(R.string.suzu_udict_certain, count(c.certain)))
    if (c.low_confidence > 0) {
        val v = count(c.low_confidence)
        body.addView(line(R.string.suzu_udict_low, getString(if (dict.pending == "skip") R.string.suzu_udict_low_not_imported else R.string.suzu_udict_low_inferred, v)))
    }
    if (c.no_reading > 0) body.addView(line(R.string.suzu_udict_no_reading, count(c.no_reading)))
    settingsSheet(
        icon = "information_outline",
        title = getString(R.string.suzu_udict_details_title),
        message = dict.name,
        body = body,
        confirm = SheetButton(getString(R.string.suzu_done)),
    ).show()
}

private fun Context.sourceLabel(source: String) = getString(
    when (source) {
        "file" -> R.string.suzu_udict_src_file
        "word" -> R.string.suzu_udict_src_word
        "user" -> R.string.suzu_udict_src_user
        "none" -> R.string.suzu_udict_src_none
        else -> R.string.suzu_udict_src_guess
    },
)

private const val REVIEW_PAGE = 100

/**
 * 校对读音：待确认的词条，每次加载 100 条，可搜索。改一条按回车提交给核心。
 * 关闭时 onFinish(是否改过)；“全部使用推断读音”时 onAcceptAll。
 */
internal fun Context.reviewReadingsSheet(dict: DictCore.Dict, onFinish: (Boolean) -> Unit, onAcceptAll: () -> Unit) {
    var edited = false
    var finished = false
    val body = column(this)
    val search = LabeledField(this, getString(R.string.suzu_udict_review_search), "")
    body.addView(search.view)
    val error = label("", MR.attr.textAppearanceBodyMedium, androidx.appcompat.R.attr.colorError).apply {
        isVisible = false
        setPadding(0, dp(8), 0, 0)
    }
    body.addView(error)
    val rows = column(this)
    body.addView(rows)
    val empty = label(getString(R.string.suzu_udict_review_empty), MR.attr.textAppearanceBodyLarge, MR.attr.colorOnSurfaceVariant).apply {
        setPadding(0, dp(16), 0, dp(8))
        isVisible = false
    }
    body.addView(empty)
    val more = MaterialButton(this, null, androidx.appcompat.R.attr.borderlessButtonStyle).apply {
        text = getString(R.string.suzu_udict_review_more)
    }
    body.addView(more, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply { gravity = Gravity.CENTER_HORIZONTAL })
    body.addView(label(getString(R.string.suzu_udict_review_hint), MR.attr.textAppearanceBodySmall, MR.attr.colorOnSurfaceVariant).apply { setPadding(0, dp(8), 0, 0) })

    var loaded = 0
    var matched = 0
    fun row(e: DictCore.Entry): View {
        val line = column(this).apply { setPadding(0, dp(8), 0, dp(8)) }
        val head = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        head.addView(label(e.word, MR.attr.textAppearanceTitleMedium), LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        head.addView(label(sourceLabel(e.source), MR.attr.textAppearanceBodySmall, MR.attr.colorOnSurfaceVariant))
        line.addView(head)
        val field = LabeledField(this, "", e.reading)
        field.input.imeOptions = EditorInfo.IME_ACTION_DONE
        field.input.setOnEditorActionListener { v, actionId, event ->
            val done = actionId == EditorInfo.IME_ACTION_DONE || (event?.keyCode == KeyEvent.KEYCODE_ENTER && event.action == KeyEvent.ACTION_DOWN)
            if (!done) return@setOnEditorActionListener false
            val reading = v.text?.toString()?.trim().orEmpty()
            if (reading.isEmpty() || reading == e.reading) return@setOnEditorActionListener true
            val r = DictCore.setReading(dict.id, e.word, e.reading, reading)
            if (r.ok) {
                edited = true
                error.isVisible = false
                rows.removeView(line)
                matched = maxOf(0, matched - 1)
                loaded = maxOf(0, loaded - 1)
                empty.isVisible = rows.childCount == 0
            } else {
                error.text = UserDicts.describe(DictCore.errorOf(r)) ?: getString(R.string.suzu_udict_reading_failed)
                error.isVisible = true
            }
            true
        }
        line.addView(field.view)
        return line
    }
    fun load(append: Boolean) {
        val q = search.input.text?.toString()?.trim().orEmpty()
        val offset = if (append) loaded else 0
        val res = DictCore.parseEntries(DictCore.entries(dict.id, "low", q, offset, REVIEW_PAGE)) ?: return
        if (!append) {
            rows.removeAllViews()
            loaded = 0
        }
        res.entries.forEach { rows.addView(row(it)) }
        loaded += res.entries.size
        matched = res.matched
        more.isVisible = loaded < matched
        empty.isVisible = rows.childCount == 0
    }
    more.setOnClickListener { load(true) }
    search.input.onTextChanged { load(false) }
    load(false)

    val dialog = settingsSheet(
        icon = "spellcheck",
        title = getString(R.string.suzu_udict_review_title),
        message = getString(R.string.suzu_udict_review_subtitle, dict.name, count(dict.counts.low_confidence)),
        body = body,
        extra = SheetButton(getString(R.string.suzu_udict_review_accept_all)) {
            finished = true
            onAcceptAll()
        },
        confirm = SheetButton(getString(R.string.suzu_done)),
    )
    dialog.setOnDismissListener { if (!finished) onFinish(edited) }
    dialog.show()
}
