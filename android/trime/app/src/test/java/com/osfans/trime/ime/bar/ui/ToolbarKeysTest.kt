/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ime.bar.ui

import io.kotest.core.spec.style.StringSpec
import io.kotest.matchers.shouldBe

class ToolbarKeysTest : StringSpec({
    val default = ToolbarKey.entries.map { ToolbarKeys.Item(it, true) }

    "没设置过时按默认顺序全部显示" {
        ToolbarKeys.parse("") shouldBe default
    }

    "顺序和隐藏状态存取一致" {
        val items = default.reversed().mapIndexed { i, item -> item.copy(visible = i % 2 == 0) }
        ToolbarKeys.parse(ToolbarKeys.format(items)) shouldBe items
    }

    "不认识的和重复的跳过，缺的按默认位置补上" {
        ToolbarKeys.parse("-emoji,unknown,ascii,emoji").map { it.key } shouldBe
            listOf(ToolbarKey.Emoji, ToolbarKey.Voice, ToolbarKey.Editor, ToolbarKey.Clipboard, ToolbarKey.Ascii, ToolbarKey.Hide)
        ToolbarKeys.parse("-emoji").first { it.key == ToolbarKey.Emoji }.visible shouldBe false
    }
})
