// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd.android.view

import android.content.Context
import com.osfans.trime.data.theme.ThemeScope
import com.osfans.trime.suzu.FixChoicesUi
import com.osfans.trime.suzu.SuzuFix
import com.osfans.trime.suzu.SuzuPredict
import com.osfans.trime.suzu.kbd.KeyboardActions

/**
 * 候选栏上的两种选项条，样式相同（FixChoicesUi）：光标换词的同音替换，与上屏后的联想。
 * 状态变化时调用 [onChange]，由输入视图决定候选栏显示哪一条。
 */
class ChoiceBars(
    ctx: Context,
    scope: ThemeScope,
    private val actions: () -> KeyboardActions,
    private val onChange: () -> Unit,
) {
    val fix = FixChoicesUi(ctx, scope).apply {
        onChoose = { i -> SuzuFix.choose(i) { before, after, text -> actions().replaceAroundCursor(before, after, text) } }
        dismiss.setOnClickListener { SuzuFix.dismiss() }
    }

    // 联想：点按即上屏
    val predict = FixChoicesUi(ctx, scope).apply {
        onChoose = { i -> SuzuPredict.choose(i) { actions().commitText(it) } }
        dismiss.setOnClickListener { SuzuPredict.dismiss() }
    }

    var hasFix = false
        private set
    var hasPredict = false
        private set

    private val fixListener: (SuzuFix.Choices?) -> Unit = { choices ->
        hasFix = !choices?.options.isNullOrEmpty()
        if (choices != null) fix.show(choices.options)
        onChange()
    }

    private val predictListener: (List<String>?) -> Unit = { words ->
        hasPredict = !words.isNullOrEmpty()
        if (words != null) predict.show(words)
        onChange()
    }

    fun attach() {
        SuzuFix.choicesListener = fixListener
        SuzuPredict.listener = predictListener
        predictListener(SuzuPredict.options)
        fixListener(SuzuFix.choices)
    }

    fun detach() {
        if (SuzuFix.choicesListener === fixListener) SuzuFix.choicesListener = null
        if (SuzuPredict.listener === predictListener) SuzuPredict.listener = null
    }

    fun refreshColors() {
        fix.refreshColors()
        predict.refreshColors()
    }
}
