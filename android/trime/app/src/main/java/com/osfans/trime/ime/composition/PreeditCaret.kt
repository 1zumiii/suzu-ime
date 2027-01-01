/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ime.composition

/** 编码栏里的位置与输入码里的位置互换。编码栏按音节插了空格，前面还可能有选好的字，所以都从末尾数 */
object PreeditCaret {
    /** [text] 里 [offset] 之后还有几个编码 */
    fun behind(text: String, offset: Int): Int = text.substring(offset.coerceIn(0, text.length)).count { it != ' ' }

    /** [text] 里后面正好剩 [behind] 个编码的位置 */
    fun offset(text: String, behind: Int): Int {
        var left = behind
        var i = text.length
        while (i > 0 && left > 0) if (text[--i] != ' ') left--
        return i
    }

    /** 点在 [text] 的 [offset] 处时，光标在长 [rawLength] 的输入码里的位置 */
    fun raw(text: String, offset: Int, rawLength: Int): Int = (rawLength - behind(text, offset)).coerceAtLeast(0)
}
