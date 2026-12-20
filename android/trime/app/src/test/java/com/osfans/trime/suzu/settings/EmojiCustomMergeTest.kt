// SPDX-FileCopyrightText: 2026 Rime community
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.settings

import io.kotest.core.spec.style.StringSpec
import io.kotest.matchers.shouldBe

class EmojiCustomMergeTest :
    StringSpec({
        fun e(k: String, v: String) = EmojiCustom.Entry(k, v)

        "editing keeps entries synced in while the page was open" {
            val onDisk = listOf(e("haha", "😄"), e("hehe", "😁"), e("xixi", "🤭"))
            EmojiCustom.merged(onDisk, e("haha", "😄"), e("haha", "😄 😆")) shouldBe
                listOf(e("haha", "😄 😆"), e("hehe", "😁"), e("xixi", "🤭"))
        }

        "deleting does not bring back entries removed by sync" {
            val onDisk = listOf(e("haha", "😄"), e("xixi", "🤭"))
            EmojiCustom.merged(onDisk, e("haha", "😄"), null) shouldBe listOf(e("xixi", "🤭"))
        }

        "matches by key when sync changed the candidates, and appends new entries" {
            val onDisk = listOf(e("haha", "😂"))
            EmojiCustom.merged(onDisk, e("haha", "😁"), e("haha", "😄")) shouldBe listOf(e("haha", "😄"))
            EmojiCustom.merged(onDisk, e("haha", "😁"), null) shouldBe emptyList()
            EmojiCustom.merged(onDisk, null, e("xixi", "🤭")) shouldBe listOf(e("haha", "😂"), e("xixi", "🤭"))
        }
    })
