// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu

import android.content.Context
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.text.SpannableStringBuilder
import android.text.Spanned
import android.text.method.LinkMovementMethod
import android.text.style.BackgroundColorSpan
import android.text.style.StyleSpan
import android.text.style.TypefaceSpan
import android.text.style.URLSpan
import android.util.TypedValue
import android.view.View
import android.view.ViewGroup
import android.widget.HorizontalScrollView
import android.widget.LinearLayout
import android.widget.TableLayout
import android.widget.TableRow
import android.widget.TextView
import androidx.core.widget.NestedScrollView
import com.google.android.material.R as MR
import com.osfans.trime.ui.common.themeColor

/**
 * 更新说明（GitHub Release 的 Markdown）。与 macOS 设置的 ReleaseNotes.swift 同一套块结构与截断规则：
 * 只处理发布说明实际用到的标题、段落、列表、引用、分隔线、表格和代码块；行内处理粗体、斜体、代码与链接。
 * 不加载远程图片（只留说明文字），不执行 HTML，不用 WebView。
 */
object ReleaseNotes {
    sealed interface Block {
        data class Heading(val level: Int, val text: String) : Block
        data class Paragraph(val text: String) : Block
        data class Bullets(val ordered: Boolean, val items: List<String>) : Block
        data class Quote(val blocks: List<Block>) : Block
        data class Code(val text: String) : Block
        data object Rule : Block
        data class Table(val header: List<String>, val rows: List<List<String>>) : Block
    }

    /** 应用内不显示末尾的“下载”一节：三端安装包的表格在这里没有意义，应用自己会下载对应的 APK */
    fun trimmedForApp(markdown: String): String {
        val lines = markdown.replace("\r\n", "\n").split("\n").toMutableList()
        val cut = lines.indexOfFirst { line ->
            val t = line.trim()
            t.startsWith("#") && t.trimStart('#').trim() == "下载"
        }
        if (cut >= 0) lines.subList(cut, lines.size).clear()
        while (lines.isNotEmpty() && (isRule(lines.last()) || lines.last().isBlank())) lines.removeAt(lines.lastIndex)
        return lines.joinToString("\n")
    }

    fun parse(markdown: String): List<Block> = parseLines(markdown.replace("\r\n", "\n").split("\n"))

    private fun parseLines(lines: List<String>): List<Block> {
        val blocks = mutableListOf<Block>()
        val para = mutableListOf<String>()
        fun flush() {
            if (para.isNotEmpty()) blocks += Block.Paragraph(para.joinToString("\n"))
            para.clear()
        }
        var i = 0
        while (i < lines.size) {
            val raw = lines[i]
            val t = raw.trim()
            when {
                t.isEmpty() -> { flush(); i++ }
                t.startsWith("```") -> {
                    flush()
                    val body = mutableListOf<String>()
                    i++
                    while (i < lines.size && !lines[i].trim().startsWith("```")) body += lines[i++]
                    i++
                    blocks += Block.Code(body.joinToString("\n"))
                }
                heading(t) != null -> { flush(); blocks += heading(t)!!; i++ }
                isRule(t) -> { flush(); blocks += Block.Rule; i++ }
                t.startsWith(">") -> {
                    flush()
                    val inner = mutableListOf<String>()
                    while (i < lines.size && lines[i].trim().startsWith(">")) {
                        inner += lines[i].trim().removePrefix(">").removePrefix(" ")
                        i++
                    }
                    blocks += Block.Quote(parseLines(inner))
                }
                t.startsWith("|") && i + 1 < lines.size && isTableSeparator(lines[i + 1]) -> {
                    flush()
                    val header = cells(t)
                    val rows = mutableListOf<List<String>>()
                    i += 2
                    while (i < lines.size && lines[i].trim().startsWith("|")) {
                        val c = cells(lines[i].trim())
                        rows += (c + List(maxOf(0, header.size - c.size)) { "" }).take(header.size)
                        i++
                    }
                    blocks += Block.Table(header, rows)
                }
                listItem(t) != null -> {
                    flush()
                    val (ordered, first) = listItem(t)!!
                    val items = mutableListOf(first)
                    i++
                    while (i < lines.size) {
                        val l = lines[i]
                        val lt = l.trim()
                        if (lt.isEmpty()) {
                            // 空行后紧跟同类列表项时仍算同一个列表
                            val next = lines.getOrNull(i + 1)?.trim()?.let(::listItem)
                            if (next != null && next.first == ordered) { i++; continue }
                            break
                        }
                        val item = listItem(lt)
                        if (item != null && item.first == ordered) { items += item.second; i++; continue }
                        // 缩进的续行并入上一项
                        if (l.startsWith("  ") || l.startsWith("\t")) { items[items.lastIndex] = items.last() + " " + lt; i++; continue }
                        break
                    }
                    blocks += Block.Bullets(ordered, items)
                }
                else -> { para += t; i++ }
            }
        }
        flush()
        return blocks
    }

    private fun heading(t: String): Block.Heading? {
        val hashes = t.takeWhile { it == '#' }.length
        if (hashes !in 1..6 || t.length <= hashes || t[hashes] != ' ') return null
        return Block.Heading(hashes, t.drop(hashes).trim())
    }

    private fun isRule(line: String): Boolean {
        val t = line.replace(" ", "")
        if (t.length < 3) return false
        val c = t[0]
        return c in "-*_" && t.all { it == c }
    }

    private fun isTableSeparator(line: String): Boolean {
        val t = line.trim()
        return t.startsWith("|") && '-' in t && t.all { it in "|-: " }
    }

    private fun cells(row: String): List<String> =
        row.trim().removePrefix("|").removeSuffix("|").split("|").map { it.trim() }

    private fun listItem(t: String): Pair<Boolean, String>? {
        for (m in listOf("- ", "* ", "+ ")) if (t.startsWith(m)) return false to t.drop(2)
        val digits = t.takeWhile { it.isDigit() }
        if (digits.isNotEmpty() && t.drop(digits.length).startsWith(". ")) return true to t.drop(digits.length + 2)
        return null
    }

    /** 行内片段：纯文本，或带格式与链接 */
    data class Span(val text: String, val bold: Boolean = false, val italic: Boolean = false, val code: Boolean = false, val link: String? = null)

    private val inlineToken = Regex("""!\[([^\]]*)]\([^)]*\)|\[([^\]]+)]\(([^)\s]+)\)|`([^`]+)`|\*\*(.+?)\*\*|__(.+?)__|\*([^*\s][^*]*?)\*""")

    /** 行内格式。图片只留说明文字，不加载 */
    fun inline(s: String): List<Span> {
        val out = mutableListOf<Span>()
        var pos = 0
        for (m in inlineToken.findAll(s)) {
            if (m.range.first > pos) out += Span(s.substring(pos, m.range.first))
            val g = m.groups
            when {
                g[1] != null -> out += Span(g[1]!!.value)
                g[2] != null -> out += Span(g[2]!!.value, link = g[3]!!.value)
                g[4] != null -> out += Span(g[4]!!.value, code = true)
                g[5] != null -> out += inline(g[5]!!.value).map { it.copy(bold = true) }
                g[6] != null -> out += inline(g[6]!!.value).map { it.copy(bold = true) }
                g[7] != null -> out += inline(g[7]!!.value).map { it.copy(italic = true) }
            }
            pos = m.range.last + 1
        }
        if (pos < s.length) out += Span(s.substring(pos))
        return out
    }

    private fun spanned(context: Context, s: String): CharSequence {
        val sb = SpannableStringBuilder()
        for (p in inline(s)) {
            val start = sb.length
            sb.append(p.text)
            val end = sb.length
            if (p.bold) sb.setSpan(StyleSpan(Typeface.BOLD), start, end, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
            if (p.italic) sb.setSpan(StyleSpan(Typeface.ITALIC), start, end, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
            if (p.code) {
                sb.setSpan(TypefaceSpan("monospace"), start, end, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
                sb.setSpan(BackgroundColorSpan(context.themeColor(MR.attr.colorSurfaceContainerHighest)), start, end, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
            }
            if (p.link != null && (p.link.startsWith("https://") || p.link.startsWith("http://"))) {
                sb.setSpan(URLSpan(p.link), start, end, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
            }
        }
        return sb
    }

    /** 渲染成原生视图。maxHeightPx > 0 时外面套一层限高的滚动区，让弹窗底部的按钮不跟着说明一起滚走 */
    fun view(context: Context, markdown: String, maxHeightPx: Int = 0): View {
        val column = column(context, parse(trimmedForApp(markdown)))
        if (maxHeightPx <= 0) return column
        return object : NestedScrollView(context) {
            override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
                super.onMeasure(widthMeasureSpec, View.MeasureSpec.makeMeasureSpec(maxHeightPx, View.MeasureSpec.AT_MOST))
            }
        }.apply {
            isFillViewport = false
            addView(column)
        }
    }

    private fun Context.dp(v: Int) = (v * resources.displayMetrics.density).toInt()

    private fun column(context: Context, blocks: List<Block>, secondary: Boolean = false): LinearLayout =
        LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            blocks.forEachIndexed { idx, b ->
                val v = blockView(context, b, secondary)
                addView(v, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                    if (idx > 0) topMargin = context.dp(if (b is Block.Heading) 16 else 8)
                })
            }
        }

    private fun text(context: Context, s: String, sizeSp: Float, bold: Boolean = false, secondary: Boolean = false) =
        TextView(context).apply {
            text = spanned(context, s)
            setTextSize(TypedValue.COMPLEX_UNIT_SP, sizeSp)
            setLineSpacing(0f, 1.15f)
            if (bold) setTypeface(typeface, Typeface.BOLD)
            setTextColor(context.themeColor(if (secondary) MR.attr.colorOnSurfaceVariant else MR.attr.colorOnSurface))
            setTextIsSelectable(true)
            movementMethod = LinkMovementMethod.getInstance()
            linksClickable = true
        }

    private fun blockView(context: Context, b: Block, secondary: Boolean): View = when (b) {
        is Block.Heading -> text(context, b.text, if (b.level <= 1) 20f else if (b.level == 2) 17f else 15f, bold = true, secondary = secondary)
        is Block.Paragraph -> text(context, b.text, 14f, secondary = secondary)
        is Block.Bullets -> LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            b.items.forEachIndexed { idx, item ->
                addView(LinearLayout(context).apply {
                    orientation = LinearLayout.HORIZONTAL
                    addView(text(context, if (b.ordered) "${idx + 1}." else "•", 14f, secondary = true), LinearLayout.LayoutParams(context.dp(18), ViewGroup.LayoutParams.WRAP_CONTENT))
                    addView(text(context, item, 14f, secondary = secondary), LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
                }, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                    if (idx > 0) topMargin = context.dp(6)
                })
            }
        }
        is Block.Quote -> LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            addView(View(context).apply { setBackgroundColor(context.themeColor(androidx.appcompat.R.attr.colorPrimary)) }, LinearLayout.LayoutParams(context.dp(3), ViewGroup.LayoutParams.MATCH_PARENT))
            addView(column(context, b.blocks, secondary = true), LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply { marginStart = context.dp(10) })
        }
        is Block.Code -> text(context, b.text, 13f, secondary = secondary).apply {
            typeface = Typeface.MONOSPACE
            setPadding(context.dp(10), context.dp(8), context.dp(10), context.dp(8))
            background = rounded(context, MR.attr.colorSurfaceContainerHighest)
        }
        Block.Rule -> View(context).apply {
            setBackgroundColor(context.themeColor(MR.attr.colorOutlineVariant))
            minimumHeight = 1
            layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 1)
        }
        is Block.Table -> HorizontalScrollView(context).apply {
            isHorizontalScrollBarEnabled = false
            addView(TableLayout(context).apply {
                setPadding(context.dp(12), context.dp(8), context.dp(12), context.dp(8))
                background = rounded(context, MR.attr.colorSurfaceContainerHigh)
                fun row(cells: List<String>, bold: Boolean) = TableRow(context).apply {
                    cells.forEach { c ->
                        addView(text(context, c, 14f, bold = bold, secondary = secondary).apply {
                            setPadding(0, context.dp(4), context.dp(16), context.dp(4))
                        })
                    }
                }
                addView(row(b.header, true))
                addView(View(context).apply { setBackgroundColor(context.themeColor(MR.attr.colorOutlineVariant)) }, TableLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 1))
                b.rows.forEach { addView(row(it, false)) }
            })
        }
    }

    private fun rounded(context: Context, attr: Int) = GradientDrawable().apply {
        cornerRadius = context.dp(8).toFloat()
        setColor(context.themeColor(attr))
    }

    /** Suzu IME v1.7.0 的发布说明原文，供预览与测试使用 */
    val SAMPLE = """
Suzu 1.7.0 带来全新的 AI 键盘误触纠错功能，即使误触相邻按键，也能结合上下文找到更符合语境的候选词。同时，桌面端新增白霜词库在线更新与设置迁移功能，并进一步降低 AI 推理的资源占用与模型切换耗时。

本次更新同步覆盖 Android、macOS 与 Windows 三端。

## 新增

- **AI 键盘误触纠错**：自动识别相邻按键误触，结合上下文提供纠错候选，减少因按错键而反复删除、重新输入的情况。支持长句后台补算，两项功能均默认开启，可在设置中调整。
- **白霜词库在线更新**（macOS、Windows）：支持在线检查与一键更新白霜词库，有新版本时自动显示更新提示。
- **设置导出与导入**（macOS、Windows）：支持备份和恢复个人设置、候选映射及外观配置，方便迁移至其他设备。
- **应用专属键盘外观**（Android）：支持为不同应用单独指定键盘的浅色或深色外观，优化深浅色配色设置入口。
- **选词习惯撤回时限**：支持自定义退格撤回选词记录的有效时限，可在 0～10 秒之间调整，默认 3 秒，设为 0 可关闭撤回功能。
- **设置快捷入口**（macOS）：可直接从系统 “应用程序” 目录打开 Suzu 设置。

## 改进与性能

- **纠错资源占用**：双模型模式下，纠错功能的额外内存占用由约 113 MiB 降至 35～37 MiB，减少约 68%，冷启动耗时缩短至约 30 ms。
- **模型切换性能**：优化不同词表模型之间的切换流程，词典处理耗时由约 450 ms 降至 8 ms，减少约 98%。
- **设置体验**（macOS、Windows）：完善高级排序参数的风险提示，优化版本更新提醒。
- 更新内置白霜词库名录。

## 修复

- 修复近期使用过的短词可能抢占整句候选首位的问题，避免个人选词习惯干扰整句输入。同时调整最近用词的排序提升范围为第 2～9 位，原有首位提升配置将自动调整为第 2 位。
- 修复 Windows 版滚动设置页面时，可能意外修改数值设置的问题（#8）。
- 修复 Windows 版组字内容包含汉字时，退格可能导致光标位置异常的问题（#8）。
- 修复白霜词库更新检查偶尔获取旧版本信息的问题。

> **Windows 用户升级提示**
>
> 由于旧版本存在滚动页面时可能意外修改设置的问题，建议升级后检查 “AI 与排序” 中的参数，或恢复默认设置。

---

## 下载

| 平台 | 版本 | 安装包 |
| --- | --- | --- |
| Android | v1.7.0 | APK（arm64 / i8mm） |
| macOS | v0.4.0（预览版） | PKG（Apple Silicon） |
| Windows | v0.3.0（预览版） | EXE（x64） |

系统要求、版本选择及安装方法请参阅 [README](https://github.com/1zumiii/suzu-ime#快速开始)。
""".trimIndent()
}
