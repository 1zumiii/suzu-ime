/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ime.composition

import io.kotest.core.spec.style.StringSpec
import io.kotest.matchers.shouldBe

class PreeditCaretTest : StringSpec({
    "音节间的空格不算编码" {
        PreeditCaret.raw("ni hao", 2, 5) shouldBe 2
        PreeditCaret.raw("ni hao", 3, 5) shouldBe 2
        PreeditCaret.raw("ni hao", 4, 5) shouldBe 3
        PreeditCaret.raw("ni hao", 6, 5) shouldBe 5
    }

    "前面有选好的字" {
        PreeditCaret.raw("泥hao", 1, 5) shouldBe 2
        PreeditCaret.raw("泥hao", 2, 5) shouldBe 3
    }

    "换一种显示后光标还在同一个编码前" {
        PreeditCaret.offset("ni hao", PreeditCaret.behind("64426", 2)) shouldBe 3
        PreeditCaret.offset("ni hao", 0) shouldBe 6
        PreeditCaret.offset("ni hao", 5) shouldBe 0
    }
})
