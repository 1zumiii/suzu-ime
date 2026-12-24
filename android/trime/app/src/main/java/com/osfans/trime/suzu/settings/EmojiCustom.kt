/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import com.osfans.trime.R
import android.content.Context
import android.widget.LinearLayout
import androidx.preference.PreferenceScreen
import com.google.android.material.bottomsheet.BottomSheetDialog
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.ui.common.LabeledField
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.dialogActionRow
import com.osfans.trime.ui.common.mdiIcon
import com.osfans.trime.ui.common.onTextChanged
import com.osfans.trime.ui.common.settingsSheet
import com.osfans.trime.util.addCategory
import com.osfans.trime.util.addPreference
import com.osfans.trime.util.toast

/**
 * 候选映射：用户目录的 emoji_custom.txt（沿用旧文件名），每行“键<Tab>候选”，由原生管线读取，改完几秒内生效。
 * 候选可以是表情或任意文字，一个键可以映射多个，用空格隔开。
 * 键全是字母时按拼音处理（输入恰好是这串拼音时，排在首位候选后面）；含其他字符时按词处理（候选里出现这个词时，紧跟在它后面）。
 */
object EmojiCustom {
    data class Entry(val key: String, val emoji: String) {
        val isCode get() = CODE.matches(key)
    }

    private val CODE = Regex("[a-z]+")
    private const val HEADER =
        "# 候选映射：每行“键<Tab>候选”，候选可以是表情或任意文字，多个用空格隔开。键全是小写字母时按拼音匹配输入，否则按词匹配候选。\n"
    private val file get() = DataManager.userDataDir.resolve("emoji_custom.txt")

    fun load(): List<Entry> = runCatching {
        if (!file.exists()) return emptyList()
        file.readLines().mapNotNull { line ->
            if (line.isBlank() || line.startsWith("#")) return@mapNotNull null
            val parts = line.split('\t', limit = 2)
            if (parts.size == 2 && parts[0].isNotBlank() && parts[1].isNotBlank()) Entry(parts[0].trim(), parts[1].trim()) else null
        }
    }.getOrDefault(emptyList())

    /**
     * 在 [current] 上只改一条：old 为 null 表示新增，next 为 null 表示删除。
     * 先按键和候选找原条目；找不到说明页面打开期间同步改过这一行，再按键找，
     * 只撤掉页面上原有的候选，同步新加进来的候选留着。都找不到就新增。
     */
    fun merged(current: List<Entry>, old: Entry?, next: Entry?): List<Entry> {
        val list = current.toMutableList()
        val exact = if (old == null) -1 else list.indexOf(old)
        if (old == null || exact >= 0) {
            when {
                next == null -> if (exact >= 0) list.removeAt(exact)
                exact >= 0 -> list[exact] = next
                else -> list += next
            }
            return list
        }
        val i = list.indexOfFirst { it.key == old.key }
        if (i < 0) {
            if (next != null) list += next
            return list
        }
        fun split(s: String) = s.split(' ').filter { it.isNotEmpty() }
        val gone = split(old.emoji).toSet()
        val wanted = if (next != null && next.key == old.key) split(next.emoji) else emptyList()
        val merged = wanted + split(list[i].emoji).filter { it !in gone && it !in wanted }
        if (merged.isEmpty()) list.removeAt(i) else list[i] = Entry(old.key, merged.joinToString(" "))
        if (next != null && next.key != old.key) list += next
        return list
    }

    /**
     * 重新读文件，只把这一处改动应用上去再写回。不整份写回页面上的列表：
     * 页面打开期间可能来过同步，旧列表会覆盖掉同步进来的条目，下次同步时它们会被当成删除传到别的设备。
     */
    fun change(old: Entry?, next: Entry?) = save(merged(load(), old, next))

    fun save(list: List<Entry>) {
        val tmp = DataManager.userDataDir.resolve("emoji_custom.txt.tmp")
        tmp.writeText(HEADER + list.joinToString("") { "${it.key}\t${it.emoji}\n" })
        if (!tmp.renameTo(file)) {
            file.writeText(tmp.readText())
            tmp.delete()
        }
    }

    /** 整理用户输入的键：纯字母（可带隔音符、空格）转成小写拼音，其余去掉首尾空白；不合法时返回 null */
    fun normalizeKey(raw: String): String? {
        val s = raw.trim()
        if (s.isEmpty() || s.contains('\t') || s.contains('\n')) return null
        val letters = s.replace("'", "").replace(" ", "")
        return if (letters.isNotEmpty() && letters.all { it in 'a'..'z' || it in 'A'..'Z' }) letters.lowercase() else s
    }

    fun normalizeEmoji(raw: String): String? {
        val s = raw.trim().replace(Regex("\\s+"), " ")
        return if (s.isEmpty() || s.contains('\t')) null else s
    }
}

/** “个人词汇系统”页的“候选映射”：列出已有的，点开编辑。改完调用 [rebuild] 重建页面 */
internal fun PreferenceScreen.addMappings(ctx: Context, rebuild: () -> Unit) {
    val list = EmojiCustom.load()
    addCategory(ctx.getString(R.string.suzu_cat_custom_candidates)) {
        for ((i, e) in list.withIndex()) {
            addPreference("${e.key} → ${e.emoji}") { ctx.editMapping(list, i, rebuild) }
        }
        addPreference(ctx.getString(R.string.suzu_add_mapping)) { ctx.editMapping(list, null, rebuild) }
        getPreference(preferenceCount - 1).mdiIcon("plus")
    }
}

private fun Context.editMapping(list: List<EmojiCustom.Entry>, index: Int?, rebuild: () -> Unit) {
    val ctx = this
    val old = index?.let { list[it] }
    fun change(from: EmojiCustom.Entry?, next: EmojiCustom.Entry?) {
        runCatching { EmojiCustom.change(from, next) }
            .onFailure { toast(getString(R.string.suzu_save_failed, it.message)) }
        rebuild()
    }
    val key = LabeledField(ctx, getString(R.string.suzu_mapping_key), old?.key.orEmpty(), getString(R.string.suzu_mapping_key_hint))
    val emoji = LabeledField(ctx, getString(R.string.suzu_mapping_value), old?.emoji.orEmpty(), helper = getString(R.string.suzu_mapping_value_helper))
    val pad = (24 * ctx.resources.displayMetrics.density).toInt()
    lateinit var dialog: BottomSheetDialog
    val box = LinearLayout(ctx).apply {
        orientation = LinearLayout.VERTICAL
        addView(key.view)
        addView(
            emoji.view,
            LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                topMargin = pad * 2 / 3
            },
        )
        if (index != null) {
            addView(
                ctx.dialogActionRow("delete_outline", getString(R.string.suzu_delete_mapping)) {
                    dialog.dismiss()
                    change(old, null)
                },
                LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                    topMargin = pad / 2
                },
            )
        }
    }
    fun keyValue() = EmojiCustom.normalizeKey(key.input.text.toString())
    fun candidateValue() = EmojiCustom.normalizeEmoji(emoji.input.text.toString())
    dialog = ctx.settingsSheet(
        icon = "emoticon_outline",
        title = getString(if (old == null) R.string.suzu_add_mapping else R.string.suzu_edit_mapping),
        message = getString(R.string.suzu_mapping_message),
        body = box,
        confirm = SheetButton(getString(R.string.suzu_save)) {
            val k = keyValue() ?: return@SheetButton
            val e = candidateValue() ?: return@SheetButton
            change(old, EmojiCustom.Entry(k, e))
        },
        cancel = getString(android.R.string.cancel),
        configureConfirm = { button ->
            fun refresh() {
                button.isEnabled = keyValue() != null && candidateValue() != null
            }
            key.input.onTextChanged(::refresh)
            emoji.input.onTextChanged(::refresh)
            refresh()
        },
    )
    dialog.show()
}
