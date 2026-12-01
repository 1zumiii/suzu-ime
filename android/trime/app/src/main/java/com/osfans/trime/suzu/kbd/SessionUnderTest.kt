// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import com.osfans.trime.ime.keyboard.KeyCommand

/** 测试框架驱动的入口，阶段 3 的 InputSession 实现它。方法对应 InputMethodService 回调 */
interface SessionUnderTest {
    fun startInput(editor: EditorSpec, restarting: Boolean)
    fun startInputView(editor: EditorSpec, restarting: Boolean)
    fun updateSelection(
        oldStart: Int,
        oldEnd: Int,
        newStart: Int,
        newEnd: Int,
        composingStart: Int,
        composingEnd: Int,
    )
    fun onKey(command: KeyCommand)
    fun onNightModeChanged(night: Boolean)
    fun onPreferenceChanged(key: String)
    fun finishInputView()
    fun finishInput()
}
