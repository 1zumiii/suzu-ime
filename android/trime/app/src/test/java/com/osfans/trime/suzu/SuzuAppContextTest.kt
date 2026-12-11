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
    Given("自己发出的退格落地") {
        Then("空选区向前一个字") {
            SuzuAppContext.ownDeleteLanded(5, 5, 4, 4, 30) shouldBe true
        }
        Then("代理对占两个单元") {
            SuzuAppContext.ownDeleteLanded(6, 6, 4, 4, 30) shouldBe true
        }
        Then("删的是选区，不算尾部删除") {
            SuzuAppContext.ownDeleteLanded(3, 6, 3, 3, 30) shouldBe false
        }
        Then("一次删掉多码位的表情，对不上") {
            SuzuAppContext.ownDeleteLanded(8, 8, 4, 4, 30) shouldBe false
        }
        Then("光标没动或向后移，对不上") {
            SuzuAppContext.ownDeleteLanded(5, 5, 5, 5, 30) shouldBe false
            SuzuAppContext.ownDeleteLanded(5, 5, 6, 6, 30) shouldBe false
        }
        Then("隔太久的光标变化不算这次退格") {
            SuzuAppContext.ownDeleteLanded(5, 5, 4, 4, 2000) shouldBe false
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
