// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd.android

import android.os.SystemClock
import android.view.InputDevice
import android.view.KeyCharacterMap
import android.view.KeyEvent
import android.view.inputmethod.InputConnection
import com.osfans.trime.suzu.kbd.EditorPort
import com.osfans.trime.suzu.kbd.Effect
import com.osfans.trime.suzu.kbd.EffectLog

class ConnectionEditorPort(
    private val connection: () -> InputConnection?,
    private val effects: EffectLog,
) : EditorPort {
    override fun commitText(text: String) {
        connection()?.commitText(text, 1)
    }

    override fun setComposingText(text: String) {
        val ic = connection() ?: return
        ic.beginBatchEdit()
        try {
            if (ic.hasSelectedText()) {
                ic.deleteSurroundingText(1, 0)
            }
            ic.setComposingText(text, 1)
            if (text.isEmpty()) {
                ic.finishComposingText()
            }
        } finally {
            ic.endBatchEdit()
        }
    }

    override fun finishComposing() {
        connection()?.finishComposingText()
    }

    override fun hasSelection(): Boolean = connection()?.hasSelectedText() == true

    private fun InputConnection.hasSelectedText(): Boolean = !getSelectedText(0).isNullOrEmpty()

    override fun sendKey(keyCode: Int, metaState: Int) {
        val ic = connection() ?: return
        val eventTime = SystemClock.uptimeMillis()
        if (metaState and KeyEvent.META_ALT_ON != 0) {
            sendKeyEvent(ic, eventTime, KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_ALT_LEFT, 0)
        }
        if (metaState and KeyEvent.META_CTRL_ON != 0) {
            sendKeyEvent(ic, eventTime, KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_CTRL_LEFT, 0)
        }
        if (metaState and KeyEvent.META_SHIFT_ON != 0) {
            sendKeyEvent(ic, eventTime, KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_SHIFT_LEFT, 0)
        }
        if (metaState and KeyEvent.META_META_ON != 0) {
            sendKeyEvent(ic, eventTime, KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_META_LEFT, 0)
        }
        if (metaState and KeyEvent.META_SYM_ON != 0) {
            sendKeyEvent(ic, eventTime, KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_SYM, 0)
        }
        sendKeyEvent(ic, eventTime, KeyEvent.ACTION_DOWN, keyCode, metaState)
        sendKeyEvent(ic, eventTime, KeyEvent.ACTION_UP, keyCode, metaState)
        if (metaState and KeyEvent.META_SYM_ON != 0) {
            sendKeyEvent(ic, eventTime, KeyEvent.ACTION_UP, KeyEvent.KEYCODE_SYM, 0)
        }
        if (metaState and KeyEvent.META_META_ON != 0) {
            sendKeyEvent(ic, eventTime, KeyEvent.ACTION_UP, KeyEvent.KEYCODE_META_LEFT, 0)
        }
        if (metaState and KeyEvent.META_SHIFT_ON != 0) {
            sendKeyEvent(ic, eventTime, KeyEvent.ACTION_UP, KeyEvent.KEYCODE_SHIFT_LEFT, 0)
        }
        if (metaState and KeyEvent.META_CTRL_ON != 0) {
            sendKeyEvent(ic, eventTime, KeyEvent.ACTION_UP, KeyEvent.KEYCODE_CTRL_LEFT, 0)
        }
        if (metaState and KeyEvent.META_ALT_ON != 0) {
            sendKeyEvent(ic, eventTime, KeyEvent.ACTION_UP, KeyEvent.KEYCODE_ALT_LEFT, 0)
        }
    }

    override fun performEditorAction(action: Int) {
        connection()?.performEditorAction(action)
    }

    override fun performContextMenuAction(id: Int): Boolean =
        connection()?.performContextMenuAction(id) ?: false

    override fun replaceBeforeCursor(n: Int, text: String): Boolean =
        batchEdit { deleteSurroundingText(n, 0) && commitText(text, 1) }

    // 以光标为基准删除再写入：不依赖编辑器支持 setComposingRegion。编辑器忽略组字区域却回报成功时，
    // 原先的做法会把新词插在光标处而不是替换原词
    override fun replaceAroundCursor(before: Int, after: Int, text: String): Boolean {
        if (before < 0 || after < 0) return false
        return batchEdit { deleteSurroundingText(before, after) && commitText(text, 1) }
    }

    private inline fun batchEdit(edit: InputConnection.() -> Boolean): Boolean {
        val ic = connection() ?: return false
        ic.beginBatchEdit()
        return try {
            ic.edit()
        } finally {
            ic.endBatchEdit()
        }
    }

    override fun textBeforeCursor(maxChars: Int): String? {
        effects.record(Effect.HOST_TEXT_READ, "maxChars=$maxChars")
        return try {
            connection()?.getTextBeforeCursor(maxChars, 0)?.toString()
        } catch (_: Throwable) {
            null
        }
    }

    private fun sendKeyEvent(
        ic: InputConnection,
        downTime: Long,
        action: Int,
        keyCode: Int,
        metaState: Int,
    ) {
        ic.sendKeyEvent(
            KeyEvent(
                downTime,
                SystemClock.uptimeMillis(),
                action,
                keyCode,
                0,
                metaState,
                KeyCharacterMap.VIRTUAL_KEYBOARD,
                0,
                KeyEvent.FLAG_SOFT_KEYBOARD or KeyEvent.FLAG_KEEP_TOUCH_MODE,
                InputDevice.SOURCE_KEYBOARD,
            ),
        )
    }
}
