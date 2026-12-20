// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu

import io.kotest.core.spec.style.BehaviorSpec
import io.kotest.matchers.shouldBe

class SuzuAppContextTest : BehaviorSpec({
    Given("光标变化后上文是否作废") {
        Then("输入法自己上屏引起的移动不作废") {
            SuzuAppContext.cursorJumped(3, 5, 10) shouldBe false
        }
        Then("用户点击移动光标作废") {
            SuzuAppContext.cursorJumped(5, 2, 2000) shouldBe true
        }
        Then("回车发出消息后输入框被清空，即使紧跟在自己的按键之后也作废") {
            SuzuAppContext.cursorJumped(12, 0, 30) shouldBe true
        }
        Then("光标没动不作废") {
            SuzuAppContext.cursorJumped(0, 0, 30) shouldBe false
        }
    }
    Given("截取上文末尾") {
        Then("不超过上限时原样保留") {
            SuzuAppContext.tail("上文", 160) shouldBe "上文"
        }
        Then("起点切在代理对中间时丢掉孤立的后半") {
            val s = "a\uD83D\uDE00" + "字".repeat(4)
            SuzuAppContext.tail(s, 5) shouldBe "字字字字"
            SuzuAppContext.tail(s, 6) shouldBe "\uD83D\uDE00字字字字"
        }
    }
    Given("宿主里出现选区") {
        Then("用户选字作废") {
            SuzuAppContext.selectionOpened(5, 5, 2, 5, 2000) shouldBe true
        }
        Then("输入法自己的编辑带来的不作废") {
            SuzuAppContext.selectionOpened(5, 5, 2, 5, 30) shouldBe false
        }
        Then("空选区不算") {
            SuzuAppContext.selectionOpened(5, 5, 4, 4, 2000) shouldBe false
        }
        Then("重复报告同一选区不算") {
            SuzuAppContext.selectionOpened(2, 5, 2, 5, 2000) shouldBe false
        }
    }
})
