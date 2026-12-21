// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ime.keyboard

import io.kotest.core.spec.style.BehaviorSpec
import io.kotest.matchers.collections.shouldContainExactly
import io.kotest.matchers.collections.shouldStartWith
import io.kotest.matchers.shouldBe
import java.io.File

class T9Test : BehaviorSpec({
    Given("数字码") {
        Then("字母换成键上的数字，其他字符丢掉") {
            T9.code("ni'hao") shouldBe "64426"
            T9.code("ni426") shouldBe "64426"
            T9.code("lv") shouldBe "58"
            T9.digitOf('s') shouldBe '7'
            T9.digitOf('1') shouldBe null
        }
    }

    Given("音节表") {
        Then("与核心 shuangpin.cpp 的 kSyllables 是同一组音节") {
            val src = generateSequence(File("").absoluteFile) { it.parentFile }
                .map { File(it, "core/logic/shuangpin.cpp") }.firstOrNull { it.isFile }
            if (src != null) {
                val body = Regex("kSyllables =\\s*(.*?);", RegexOption.DOT_MATCHES_ALL).find(src.readText())!!.groupValues[1]
                val core = Regex("\"([^\"]*)\"").findAll(body).joinToString("") { it.groupValues[1] }.split(' ').filter(String::isNotEmpty)
                T9.SYLLABLES.sorted() shouldContainExactly core.sorted()
            }
            T9.SYLLABLES.size shouldBe 416
        }
    }

    Given("拼音栏") {
        Then("第一段数字开头的整音节，长的在前，同码常用的在前，最后是首键字母") {
            T9.options("64426").take(3) shouldContainExactly listOf("ni", "mi", "m")
            T9.options("64426") shouldStartWith listOf("ni", "mi")
            T9.options("94664").first() shouldBe "zhong"
            T9.options("9").shouldContainExactly(listOf("w", "x", "y", "z"))
        }
        Then("已经定下的字母跳过，只看后面的数字") {
            T9.options("ni426").first() shouldBe "hao"
            T9.options("nihao") shouldBe emptyList()
            T9.options("") shouldBe emptyList()
        }
        Then("选了音节：开头那几个数字换成字母，其余不动") {
            T9.pick("64426", "ni") shouldBe "ni426"
            T9.pick("ni426", "hao") shouldBe "nihao"
            T9.pick("64426", "m") shouldBe "m4426"
            T9.pick("64426", "hao") shouldBe null
            T9.pick("6", "ni") shouldBe null
        }
    }

    Given("部分选词（审查 R2）") {
        Then("编码栏开头是选好的字，后面的按键数从输入码末尾对") {
            T9.partial("64426", "你426") shouldBe T9.Partial("你", 2)
            T9.partial("6442669", "你4 26 69") shouldBe T9.Partial("你", 2)
            T9.partial("64'426", "你426") shouldBe T9.Partial("你", 3)
        }
        Then("核心先上屏一段、输入码只剩后面时，选好的字仍算部分选词") {
            T9.partial("426", "你426") shouldBe T9.Partial("你", 0)
            // 选好的词以英文或数字结尾：只有和输入码末尾对得上的才算按键
            T9.partial("525265426", "卡拉OK426") shouldBe T9.Partial("卡拉OK", 6)
            T9.partial("33426", "3D 426") shouldBe T9.Partial("3D", 2)
        }
        Then("没有选好的字、全是选好的字或对不上时为 null") {
            T9.partial("64426", "64 426") shouldBe null
            T9.partial("64426", "你好") shouldBe null
            T9.partial("26", "你好啊426") shouldBe null
        }
    }

    Given("编码栏") {
        Then("首选的拼音对上输入码时显示拼音，没对上的按键跟在后面") {
            T9.display("64426", "ni hao") shouldBe "ni hao"
            T9.display("748788", "shu ru") shouldBe "shu ru 8"
            T9.display("ni426", "ni hao") shouldBe "ni hao"
            T9.display("94'84", "zi ti") shouldBe "zi ti"
        }
        Then("对不上或没有拼音时照常显示 Rime 的编码") {
            T9.display("ni426", "mi hao") shouldBe null
            T9.display("64426", "li hao") shouldBe null
            // 模糊音（h=f、n=l）：给了 Rime 切好的音节就按音节对应
            T9.display("6442", "ni fa", "64 42") shouldBe "ni fa"
            T9.display("64426", "li hao", "64 426") shouldBe "li hao"
            T9.display("6442688", "ni fa", "64 426 88") shouldBe "ni fa 88"
            T9.display("644", "ni hao", "64 4") shouldBe null
            T9.display("ni426", "mi hao", "ni 426") shouldBe null
            T9.display("64426", null) shouldBe null
            T9.display("64426", "～") shouldBe null
            T9.display("nihao", "ni hao") shouldBe null
        }
    }
})
