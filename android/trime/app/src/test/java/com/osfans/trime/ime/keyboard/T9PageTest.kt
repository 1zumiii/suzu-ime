// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ime.keyboard

import io.kotest.core.spec.style.BehaviorSpec
import io.kotest.matchers.floats.plusOrMinus
import io.kotest.matchers.shouldBe

class T9PageTest : BehaviorSpec({
    afterSpec { Pages.setT9Enabled(false) }

    Given("没开九键") {
        Pages.setT9Enabled(false)
        Then("主页面是 26 键页，九键页也落到 26 键页，26 键页没有“九键”键") {
            Pages.resolve(Pages.HOME) shouldBe Pages.DEFAULT
            Pages.resolve(Pages.T9) shouldBe Pages.DEFAULT
            Pages.get(Pages.DEFAULT).rows.flatMap { it.keys }.any { it.command == KeyCommand.ShowPage(Pages.T9) } shouldBe false
        }
    }

    Given("开了九键") {
        Pages.setT9Enabled(true)
        val page = Pages.get(Pages.HOME)
        val keys = page.rows.flatMap { it.keys }
        val chinese = KeyState()
        fun find(pred: (KeySpec) -> Boolean) = keys.first(pred)

        Then("主页面是九键页，四行，每行宽度合计 100%") {
            page.id shouldBe Pages.T9
            page.ascii shouldBe AsciiPolicy.Chinese
            page.rows.size shouldBe 4
            page.rows.forEach { row -> row.keys.sumOf { it.width.toDouble() }.toFloat() shouldBe (100f plusOrMinus 0.01f) }
        }
        Then("数字键显示字母，英文状态显示数字，长按直接上屏数字") {
            val two = find { it.command == KeyCommand.Char('2') }
            two.displayLabel(chinese) shouldBe "ABC"
            two.displayLabel(KeyState(asciiMode = true)) shouldBe "2"
            two.long shouldBe KeyCommand.Commit("2")
            find { it.command == KeyCommand.Char('9') }.displayLabel(chinese) shouldBe "WXYZ"
        }
        Then("1 键打字时是分词，左列打字时是拼音栏，平时是标点") {
            val one = find { it.composing == KeyCommand.Insert("'") }
            one.displayLabel(chinese.copy(composing = true)) shouldBe "分词"
            val slot0 = find { it.composing == KeyCommand.T9Pick(0) }
            slot0.displayLabel(chinese) shouldBe "，"
            slot0.displayLabel(chinese.copy(composing = true, t9Options = listOf("ni", "mi"))) shouldBe "ni"
            find { it.composing == KeyCommand.T9Pick(2) }.displayLabel(chinese.copy(composing = true, t9Options = listOf("ni", "mi"))) shouldBe ""
        }
        Then("26 键页多一个回九键页的键，宽度仍合计 100%") {
            val qwerty = Pages.get(Pages.DEFAULT)
            qwerty.rows.last().keys.any { it.command == KeyCommand.ShowPage(Pages.T9) } shouldBe true
            qwerty.rows.last().keys.sumOf { it.width.toDouble() }.toFloat() shouldBe (100f plusOrMinus 0.01f)
            find { it.command == KeyCommand.ShowPage(Pages.DEFAULT) }.displayLabel(chinese) shouldBe "26键"
        }
    }
})
