// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu

import com.osfans.trime.suzu.ReleaseNotes.Block
import com.osfans.trime.suzu.ReleaseNotes.Span
import io.kotest.core.spec.style.StringSpec
import io.kotest.matchers.shouldBe

/** 与 macOS 设置自检 checkReleaseNotes 相同的断言，用 v1.8.0 的发布说明原文 */
class ReleaseNotesTest :
    StringSpec({
        val trimmed = ReleaseNotes.parse(ReleaseNotes.trimmedForApp(ReleaseNotes.SAMPLE))
        val full = ReleaseNotes.parse(ReleaseNotes.SAMPLE)

        "headings, lists and quote of the real notes" {
            trimmed.filterIsInstance<Block.Heading>().filter { it.level == 2 }.map { it.text } shouldBe listOf("新增", "性能优化", "改进", "修复", "使用与升级说明")
            val lists = trimmed.filterIsInstance<Block.Bullets>()
            lists.map { it.items.size } shouldBe listOf(6, 4, 9)
            lists[0].items[0].startsWith("**GPU 加速（实验性）**") shouldBe true
            val quote = ReleaseNotes.parse("> **提示**\n>\n> 内容").single() as Block.Quote
            quote.blocks.size shouldBe 2
        }

        "the download section is cut inside the app" {
            trimmed.none { it == Block.Rule } shouldBe true
            trimmed.filterIsInstance<Block.Table>().size shouldBe 1
            val tables = full.filterIsInstance<Block.Table>()
            tables.size shouldBe 2
            val table = tables.last()
            table.header shouldBe listOf("平台", "版本", "安装包")
            table.rows.size shouldBe 3
            table.rows.all { it.size == 3 } shouldBe true
            full.contains(Block.Rule) shouldBe true
        }

        "inline bold, code, links and images" {
            ReleaseNotes.inline("**粗体**与 `代码` 见 [README](https://github.com/x) 和 ![图](https://example.com/a.png)") shouldBe listOf(
                Span("粗体", bold = true),
                Span("与 "),
                Span("代码", code = true),
                Span(" 见 "),
                Span("README", link = "https://github.com/x"),
                Span(" 和 "),
                Span("图"),
            )
        }

        "ordered lists and code blocks" {
            ReleaseNotes.parse("1. 甲\n2. 乙\n\n```\nx = 1\n```") shouldBe listOf(Block.Bullets(true, listOf("甲", "乙")), Block.Code("x = 1"))
        }
    })
