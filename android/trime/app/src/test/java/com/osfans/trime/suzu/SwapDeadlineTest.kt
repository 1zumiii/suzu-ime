package com.osfans.trime.suzu

import io.kotest.core.spec.style.StringSpec
import io.kotest.matchers.shouldBe

class SwapDeadlineTest : StringSpec({
    "每次请求只用剩余时间，过期后为 0" {
        var t = 1_000L
        val d = SwapDeadline(1500) { t }
        d.budget(300) shouldBe 300
        d.expired() shouldBe false
        t += 1_300
        d.budget(300) shouldBe 200
        d.budget(500) shouldBe 200
        t += 200
        d.expired() shouldBe true
        d.budget(300) shouldBe 0
        t += 50
        d.budget(300) shouldBe 0
    }
})
