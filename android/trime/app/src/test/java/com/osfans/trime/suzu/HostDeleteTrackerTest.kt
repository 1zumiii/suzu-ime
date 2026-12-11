// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu

import com.osfans.trime.suzu.HostDeleteTracker.Result
import io.kotest.core.spec.style.BehaviorSpec
import io.kotest.matchers.shouldBe

class HostDeleteTrackerTest : BehaviorSpec({
    Given("退格交给宿主后核对落点") {
        Then("光标前是代理对：前移两个单元算落地") {
            val t = HostDeleteTracker()
            t.noteDelete(1, 3, 3, "好😀", 0) shouldBe true
            t.onSelection(1, 3, 3, 1, 1, 30) shouldBe Result.LANDED
        }
        Then("光标前是普通字却前移两个单元：对不上，清空待核对") {
            val t = HostDeleteTracker()
            t.noteDelete(1, 5, 5, "abcde", 0) shouldBe true
            t.onSelection(1, 5, 5, 3, 3, 30) shouldBe Result.MISMATCH
            t.pending shouldBe 0
        }
        Then("连按两次、宿主合并成一次更新：落在第二个落点算落地") {
            val t = HostDeleteTracker()
            t.noteDelete(1, 4, 4, "今天天气", 0) shouldBe true
            t.noteDelete(1, 4, 4, "今天天气", 10) shouldBe true
            t.onSelection(1, 4, 4, 2, 2, 40) shouldBe Result.LANDED
            t.pending shouldBe 0
        }
        Then("退格没改动、随后短距离移光标：对不上") {
            val t = HostDeleteTracker()
            t.noteDelete(1, 4, 4, "今天天气", 0) shouldBe true
            t.onSelection(1, 4, 4, 4, 4, 20) shouldBe Result.NONE
            t.onSelection(1, 4, 4, 2, 2, 60) shouldBe Result.MISMATCH
        }
        Then("光标更新不是从退格前的位置出发，即使终点撞中预计落点也对不上") {
            val t = HostDeleteTracker()
            t.noteDelete(1, 4, 4, "今天天气", 0) shouldBe true
            t.onSelection(1, 5, 5, 3, 3, 30) shouldBe Result.MISMATCH
            t.pending shouldBe 0
        }
        Then("连续落地时起点跟着上一次落地处走") {
            val t = HostDeleteTracker()
            t.noteDelete(1, 4, 4, "今天天气", 0) shouldBe true
            t.noteDelete(1, 4, 4, "今天天气", 10) shouldBe true
            t.onSelection(1, 4, 4, 3, 3, 30) shouldBe Result.LANDED
            t.onSelection(1, 3, 3, 2, 2, 50) shouldBe Result.LANDED
        }
        Then("选区未知、非空或光标前文字不知道：无法核对") {
            HostDeleteTracker().noteDelete(1, -1, -1, "今天", 0) shouldBe false
            HostDeleteTracker().noteDelete(1, 1, 4, "今天天气", 0) shouldBe false
            HostDeleteTracker().noteDelete(1, 4, 4, "", 0) shouldBe false
        }
        Then("换了输入框或隔太久才更新：对不上") {
            val t = HostDeleteTracker()
            t.noteDelete(1, 4, 4, "今天天气", 0) shouldBe true
            t.onSelection(2, 4, 4, 3, 3, 30) shouldBe Result.MISMATCH
            t.noteDelete(1, 4, 4, "今天天气", 100) shouldBe true
            t.onSelection(1, 4, 4, 3, 3, 900) shouldBe Result.MISMATCH
        }
    }
})
