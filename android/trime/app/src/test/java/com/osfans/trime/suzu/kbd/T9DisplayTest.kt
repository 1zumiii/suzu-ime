// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import io.kotest.core.spec.style.BehaviorSpec
import io.kotest.matchers.shouldBe

class T9DisplayTest : BehaviorSpec({
    Given("九键的引擎快照") {
        val snap = EngineSnapshot(
            rawInput = "64426",
            candidates = listOf(Candidate("你好", "ni hao"), Candidate("米糕", "mi gao"), Candidate("😊", "〔表情〕")),
            composition = Composition(text = "64 426", cursor = 6, selStart = 6, selEnd = 6),
        )
        val out = T9Display.apply(snap)
        Then("编码栏按首选的拼音显示，光标在末尾") {
            out.composition.text shouldBe "ni hao"
            out.composition.cursor shouldBe 6
        }
        Then("候选栏去掉拼音注释，其他注释保留，文字与输入码不变") {
            out.candidates.map { it.comment } shouldBe listOf(null, null, "〔表情〕")
            out.candidates.map { it.text } shouldBe listOf("你好", "米糕", "😊")
            out.rawInput shouldBe "64426"
        }
        Then("高亮第二个候选时按它的拼音显示") {
            T9Display.apply(snap.copy(highlighted = 1)).composition.text shouldBe "mi gao"
        }
        Then("拼音栏定了 ni、首选读音对不上时照常显示 Rime 的编码") {
            val picked = snap.copy(rawInput = "ni426", candidates = listOf(Candidate("米好", "mi hao")),
                composition = Composition(text = "ni 426"))
            T9Display.apply(picked).composition.text shouldBe "ni 426"
        }
        Then("部分选词后选好的字原样保留，后面按拼音显示（审查 R2）") {
            val partial = snap.copy(candidates = listOf(Candidate("好", "hao"), Candidate("号", "hao")),
                composition = Composition(text = "你426", cursor = 4, selStart = 1, selEnd = 4))
            T9Display.apply(partial).composition.text shouldBe "你hao"
            // 高亮 Suzu 候选时核心把选择起点改成 0；核心先上屏一段时输入码只剩后面
            T9Display.apply(partial.copy(composition = partial.composition.copy(selStart = 0))).composition.text shouldBe "你hao"
            T9Display.apply(partial.copy(rawInput = "426")).composition.text shouldBe "你hao"
        }
        Then("组字时切英文上屏拼音，不上屏数字串（审查 M5）") {
            T9Display.asciiText(snap) shouldBe "nihao"
            val partial = snap.copy(candidates = listOf(Candidate("好", "hao")), composition = Composition(text = "你426", selStart = 1))
            T9Display.asciiText(partial) shouldBe "你hao"
            T9Display.asciiText(snap.copy(candidates = listOf(Candidate("你好")))) shouldBe null
        }
        Then("没有拼音注释时原样返回") {
            val plain = snap.copy(candidates = listOf(Candidate("你好")))
            T9Display.apply(plain) shouldBe plain
        }
    }
})
