// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ime.keyboard

import io.kotest.core.spec.style.BehaviorSpec
import io.kotest.matchers.floats.shouldBeGreaterThanOrEqual
import io.kotest.matchers.floats.shouldBeLessThanOrEqual
import io.kotest.matchers.ints.shouldBeGreaterThan
import io.kotest.matchers.shouldBe

/** 一个单位当 1dp。字母 24、长按符号 10，与内置样式相同 */
private fun cap(width: Float, height: Float, corner: Float = 10f) = CapMetrics(
    width = width, height = height, letterSize = 24f, ascent = 17.8f, descent = 5f, baseline = height / 2 + 8.2f,
    cornerWidth = corner, cornerBottom = if (corner > 0) 12f else 0f, minRoot = 7f, maxRoot = 11f, pad = 2f,
)

private const val EPS = 0.01f

private fun KeyRootsLayout.shouldFit(cap: CapMetrics) {
    val half = cap.letterSize * 0.9f * letterScale / 2
    val letterTop = baseline - cap.ascent * letterScale
    val letterBottom = baseline + cap.descent * letterScale
    letterX - half shouldBeGreaterThanOrEqual -EPS
    letterX + half shouldBeLessThanOrEqual cap.width + EPS
    letterTop shouldBeGreaterThanOrEqual -EPS
    letterBottom shouldBeLessThanOrEqual cap.height + EPS
    val cornerHalf = cap.cornerWidth * cornerScale / 2
    val cornerBottom = cap.cornerBottom * cornerScale
    if (cap.cornerWidth > 0 && cornerScale > 0) {
        cornerX - cornerHalf shouldBeGreaterThanOrEqual -EPS
        cornerX + cornerHalf shouldBeLessThanOrEqual cap.width + EPS
        // 长按符号在字母上面或旁边
        (letterScale == 0f || cornerBottom <= letterTop + EPS || cornerX - cornerHalf >= letterX + half - EPS) shouldBe true
    }
    if (grid.shown == 0) return
    grid.size shouldBeGreaterThanOrEqual cap.minRoot - EPS
    grid.left shouldBeGreaterThanOrEqual -EPS
    grid.top shouldBeGreaterThanOrEqual -EPS
    grid.left + grid.width shouldBeLessThanOrEqual cap.width + EPS
    grid.top + grid.height shouldBeLessThanOrEqual cap.height + EPS
    (letterScale == 0f || grid.top >= letterBottom - EPS || grid.left >= letterX + half - EPS) shouldBe true
    if (cap.cornerWidth > 0 && cornerScale > 0) (grid.top >= cornerBottom - EPS || grid.left >= cornerX + cornerHalf - EPS) shouldBe true
}

class KeyRootsLayoutTest : BehaviorSpec({
    Given("各种键帽尺寸、长按符号和字根个数") {
        Then("字母、长按符号、字根互不重叠，也不出键帽") {
            for (width in listOf(28f, 32f, 37f, 50f, 70f, 90f, 130f)) {
                for (height in listOf(21f, 27f, 33f, 40f, 49f, 61f, 80f)) {
                    for (corner in listOf(0f, 4f, 10f, 20f)) {
                        for (count in 0..14) {
                            val cap = cap(width, height, corner)
                            KeyRootsLayout.main(cap, count).shouldFit(cap)
                            KeyRootsLayout.all(cap, count).shouldFit(cap)
                            KeyRootsLayout.all(cap, count, most = 14).shouldFit(cap)
                        }
                    }
                }
            }
        }
    }

    Given("默认高度的竖屏键帽") {
        val cap = cap(37f, 49f)
        Then("代表字根在字母下面，字母不缩小") {
            val one = KeyRootsLayout.main(cap, 1)
            one.letterScale shouldBe 1f
            one.letterX shouldBe 18.5f
            one.grid.shown shouldBe 1
            one.grid.size shouldBe 11f
            KeyRootsLayout.main(cap, 0).baseline shouldBe one.baseline
        }
        Then("完整字根不画字母，十个都排得下，字根少的键也一样大") {
            val ten = KeyRootsLayout.all(cap, 10)
            ten.letterScale shouldBe 0f
            ten.grid.shown shouldBe 10
            KeyRootsLayout.all(cap, 2, most = 10).grid.size shouldBe ten.grid.size
        }
        Then("长按符号挤得字根排不全时不画") {
            KeyRootsLayout.all(cap, 10).cornerScale shouldBe 1f
            KeyRootsLayout.all(cap(37f, 27f), 10).cornerScale shouldBe 0f
        }
        Then("放不下时只排前面的") {
            val many = KeyRootsLayout.all(cap, 60)
            many.grid.size shouldBe 7f
            many.grid.shown shouldBeGreaterThan 10
        }
    }

    Given("横屏的宽键帽") {
        Then("代表字根在字母右边，完整字根都排得下") {
            val cap = cap(80f, 33f)
            val main = KeyRootsLayout.main(cap, 1)
            (main.grid.left > main.letterX) shouldBe true
            KeyRootsLayout.all(cap, 10).grid.shown shouldBe 10
        }
    }

    Given("核心给出的键帽字根") {
        Then("完整字根以代表字根开头；内容不对时当作没有") {
            val roots = KeyRoots.parse("""[{"key":"g","main":["王"],"more":["一","𠂇"]},{"key":";","main":[],"more":["心"]}]""")
            roots.getValue('g') shouldBe KeyRoots(listOf("王"), listOf("王", "一", "𠂇"))
            roots.getValue(';').main shouldBe emptyList()
            KeyRoots.parse("") shouldBe emptyMap()
            KeyRoots.parse("[]") shouldBe emptyMap()
        }
    }
})
