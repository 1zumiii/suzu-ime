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
 * 只处理发布说明实际用到的标题、段落、列表、引用、分隔线、表格、代码块和图片；行内处理粗体、斜体、代码与链接。
 * 图片只加载 GitHub 上的 https 图片，其余 HTML 标签去掉、不执行（见 ReleaseNotesImages.kt），不用 WebView。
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

        /** 一张图（含 GIF）。width 为 img 的 width：percent 时是占可用宽度的百分比，否则是像素上限；为空时按原始大小 */
        data class Image(val url: String, val alt: String, val width: Double? = null, val percent: Boolean = false) : Block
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
                ReleaseNotesHtml.isHtmlLine(t) -> { flush(); blocks += ReleaseNotesHtml.imageBlocks(t); i++ }
                ReleaseNotesHtml.standaloneImage(t) != null -> { flush(); blocks += ReleaseNotesHtml.standaloneImage(t)!!; i++ }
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

    /** 行内格式。段落中间的图片只留说明文字，不加载；HTML 标签去掉 */
    fun inline(raw: String): List<Span> {
        val s = ReleaseNotesHtml.stripInline(raw)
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
        is Block.Image -> ReleaseNotesImage.view(context, b)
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

    /** Suzu IME v1.8.0 的发布说明原文，供预览与测试使用 */
    val SAMPLE = """
Suzu 1.8.0 迎来新一轮 AI 推理性能优化，在降低输入延迟的同时进一步减少内存占用。Windows 版新增实验性 GPU 加速，桌面端完善快捷键自定义与中英混输功能，三端同步改善误触纠错、隐私保护及设置体验。

本次更新同步覆盖 Android、macOS 与 Windows 三端。

## 新增

- **GPU 加速（实验性）**（Windows）：支持使用独立显卡加速 AI 推理，进一步降低输入延迟。需要至少 1 GB 显存的独立显卡，默认关闭，可在“AI 与排序”中开启。加速效果不佳时将自动切换至 CPU。
- **中英混输模式**（macOS、Windows）：提供关闭、仅大写开头及大小写三种识别模式，兼顾英文输入体验与拼音识别准确率。
- **模糊音排序调节**：支持单独调整模糊音候选的排序优先级，进一步适应个人发音与输入习惯。
- **快捷键自定义**（macOS、Windows）：新增中英标点、简繁切换、AI 排序开关及方案菜单的快捷键设置，支持快捷键冲突检测。
- **托盘快捷操作**（Windows）：可直接通过系统托盘切换中英文、简繁体、标点及 AI 排序状态。
- **应用内更新说明**：检查到新版本时，可直接在应用内查看完整的更新内容。

## 性能优化

进一步优化三端的 CPU 推理性能与内存占用，并为 Windows 版引入 GPU 加速。

以下为 Windows 版联合推理模式的实测结果：

| 优化项目 | 优化前 | 优化后 | 降幅 |
| --- | ---: | ---: | ---: |
| CPU 末键延迟（P50） | 14.1 ms | 9.4 ms | 33% |
| CPU 末键延迟（P99） | 63 ms | 36 ms | 43% |
| CPU 私有内存占用 | 218 MB | 103 MB | 53% |
| GPU 末键延迟（P50） | 13.5 ms | 6.3 ms | 53% |
| GPU 末键延迟（P99） | 63.3 ms | 16.8 ms | 73% |

测试设备：AMD Ryzen 7 9700X、NVIDIA GeForce RTX 5070。CPU 优化与 GPU 加速采用各自的对照基线，实际提升幅度因设备而异。

## 改进

- **隐私保护**：在密码框、无痕模式等受限输入场景中暂停学习个人输入习惯，避免影响其他输入场景的候选排序。
- **误触纠错**：优化纠错候选的生成与排序策略，减少输入过程中的错误纠正。
- **设置体验**：统一三端的功能名称、说明及排序参数行为，使跨平台使用体验更加一致。
- **AI 启动体验**：优化模型预热与纠错初始化流程，提升启动阶段的稳定性。

## 修复

- 修复 Windows 版部分输入法快捷键无法正常使用的问题。
- 修复 Windows 版简繁切换无法正常使用的问题。
- 修复桌面端未安装语法模型时反复产生错误日志的问题。
- 修复自定义模糊音排序参数被意外重置及 macOS 设置显示不同步的问题。
- 修复部分模糊音候选排序异常的问题。
- 修复部分场景下英文候选错误占据中文候选首位的问题。
- 修复部分选词后退格时，候选高亮位置及组字内容异常的问题。
- 修复 macOS 版取消更新下载后出现异常提示的问题。
- 修复 macOS 版候选栏的内存泄漏问题。

## 使用与升级说明

**桌面端混输模式**

新安装默认使用“仅大写开头”模式，已有用户升级后保留原有的大小写识别行为，可在设置中自行调整。

**模型缓存**

首次运行时将生成约 100 MB 的本地推理优化缓存，用于提升后续推理性能。缓存删除后会自动重建。

---

## 下载

| 平台 | 版本 | 安装包 |
| --- | --- | --- |
| Android | v1.8.0 | APK（arm64 / i8mm） |
| macOS | v0.5.0（预览版） | PKG（Apple Silicon） |
| Windows | v0.4.0（预览版） | EXE（x64） |

系统要求、版本选择及安装方法请参阅 [README](https://github.com/1zumiii/suzu-ime#快速开始)。
""".trimIndent()
}
