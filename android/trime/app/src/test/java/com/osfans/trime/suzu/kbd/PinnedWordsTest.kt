package com.osfans.trime.suzu.kbd

import io.kotest.core.spec.style.StringSpec
import io.kotest.matchers.shouldBe
import java.io.File

class PinnedWordsTest : StringSpec({
    "pin 行按词和去空格的输入码匹配" {
        val f = File.createTempFile("cold_word_drop", ".tsv")
        try {
            f.writeText("hide\t校医\txiaoyi\npin\t小翼\txiaoyi\r\nreduce\t小姨\txiaoyi\n")
            isPinned(f, "小翼", "xiao yi") shouldBe true
            isPinned(f, "小翼", "xiaoyi") shouldBe true
            isPinned(f, "小翼", "xiao") shouldBe false
            isPinned(f, "校医", "xiaoyi") shouldBe false
            isPinned(f, "小姨", "xiaoyi") shouldBe false
            isPinned(f, "小翼", "") shouldBe false
        } finally {
            f.delete()
        }
    }

    "文件不存在时不算置顶" {
        isPinned(File("/nonexistent/suzu/cold_word_drop.tsv"), "小翼", "xiaoyi") shouldBe false
    }
})
