// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import android.view.KeyEvent
import com.osfans.trime.core.RimeKeyMapping
import com.osfans.trime.ime.keyboard.Nav

/** 纯 Kotlin 的 Nav / 键名到 Rime X11 keysym 与 Android 键码映射，不依赖 JNI */
object Keysyms {
    /** Rime 的 Shift 修饰位 */
    const val SHIFT_MASK: Int = 1

    /** Rime 的 Control 修饰位 */
    const val CONTROL_MASK: Int = 4

    fun of(nav: Nav): Int = when (nav) {
        Nav.Backspace -> 0xff08
        Nav.Tab -> 0xff09
        Nav.Return -> 0xff0d
        Nav.Escape -> 0xff1b
        Nav.Space -> 0x0020
        Nav.Home -> 0xff50
        Nav.Left -> 0xff51
        Nav.Up -> 0xff52
        Nav.Right -> 0xff53
        Nav.Down -> 0xff54
        Nav.PageUp -> 0xff55
        Nav.PageDown -> 0xff56
        Nav.End -> 0xff57
    }

    fun ofName(name: String): Int {
        if (name.length == 1) return name[0].code
        val nav = Nav.entries.firstOrNull { it.rimeName == name }
        if (nav != null) return of(nav)
        throw IllegalArgumentException("Unknown keysym name: $name")
    }

    /** 可打印字符对应的 Android 键码，没有时为 KEYCODE_UNKNOWN。与 0.7.1 的 KeyValue.keyCode 同一张表 */
    fun charKeyCode(c: Char): Int = RimeKeyMapping.valToKeyCode(c.code)

    fun androidKeyCode(name: String): Int {
        if (name.length == 1) {
            return when (val c = name[0].lowercaseChar()) {
                in 'a'..'z' -> KeyEvent.KEYCODE_A + (c - 'a')
                in '0'..'9' -> KeyEvent.KEYCODE_0 + (c - '0')
                else -> KeyEvent.KEYCODE_UNKNOWN
            }
        }
        return when (Nav.entries.firstOrNull { it.rimeName == name }) {
            Nav.Backspace -> KeyEvent.KEYCODE_DEL
            Nav.Tab -> KeyEvent.KEYCODE_TAB
            Nav.Return -> KeyEvent.KEYCODE_ENTER
            Nav.Escape -> KeyEvent.KEYCODE_ESCAPE
            Nav.Space -> KeyEvent.KEYCODE_SPACE
            Nav.Home -> KeyEvent.KEYCODE_MOVE_HOME
            Nav.Left -> KeyEvent.KEYCODE_DPAD_LEFT
            Nav.Up -> KeyEvent.KEYCODE_DPAD_UP
            Nav.Right -> KeyEvent.KEYCODE_DPAD_RIGHT
            Nav.Down -> KeyEvent.KEYCODE_DPAD_DOWN
            Nav.PageUp -> KeyEvent.KEYCODE_PAGE_UP
            Nav.PageDown -> KeyEvent.KEYCODE_PAGE_DOWN
            Nav.End -> KeyEvent.KEYCODE_MOVE_END
            null -> KeyEvent.KEYCODE_UNKNOWN
        }
    }
}
