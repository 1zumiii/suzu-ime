// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu

import com.osfans.trime.suzu.ReleaseNotes.Block
import com.osfans.trime.suzu.ReleaseNotes.Span
import io.kotest.core.spec.style.StringSpec
import io.kotest.matchers.shouldBe

/** 与 macOS 设置自检 checkReleaseNotes 相同的断言，用 v1.7.0 的发布说明原文 */
class ReleaseNotesTest :
    StringSpec({
        val trimmed = ReleaseNotes.parse(ReleaseNotes.trimmedForApp(ReleaseNotes.SAMPLE))
        val full = ReleaseNotes.parse(ReleaseNotes.SAMPLE)

        "headings, lists and quote of the real notes" {
            trimmed.filterIsInstance<Block.Heading>().filter { it.level == 2 }.map { it.text } shouldBe listOf("新增", "改进与性能", "修复")
            val lists = trimmed.filterIsInstance<Block.Bullets>()
            lists.map { it.items.size } shouldBe listOf(6, 4, 4)
            lists[0].items[0].startsWith("**AI 键盘误触纠错**") shouldBe true
            (trimmed.last() as Block.Quote).blocks.size shouldBe 2
        }

        "the download section is cut inside the app" {
            trimmed.none { it is Block.Table || it == Block.Rule } shouldBe true
            val table = full.filterIsInstance<Block.Table>().single()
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
