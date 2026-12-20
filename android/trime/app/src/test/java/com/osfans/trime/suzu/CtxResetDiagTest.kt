// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu

import io.kotest.core.spec.style.BehaviorSpec
import io.kotest.matchers.shouldBe

class CtxResetDiagTest : BehaviorSpec({
    Given("清空诊断的一行") {
        Then("按列写数字，以制表符分隔，不含文字") {
            CtxResetDiag.line(CtxResetDiag.JUMP, true, -3, 0, 820, 40, -1, 1000) shouldBe "1000\t5\t1\t-3\t0\t820\t40\t-1\n"
        }
    }
})
