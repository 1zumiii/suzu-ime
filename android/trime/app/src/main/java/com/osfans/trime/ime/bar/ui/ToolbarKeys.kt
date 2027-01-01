/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ime.bar.ui

import androidx.annotation.StringRes
import com.osfans.trime.R
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.ime.keyboard.KeyCommand
import com.osfans.trime.ime.keyboard.SymbolGroup

/** 候选栏上可以隐藏和换位置的功能键，按默认的从左到右排列。最左边的菜单键是进设置的入口，不在此列 */
enum class ToolbarKey(val id: String, val command: KeyCommand, val icon: String, @StringRes val title: Int) {
    Ascii("ascii", KeyCommand.ToggleAscii, "translate", R.string.toolbar_keys_ascii),
    Voice("voice", KeyCommand.OpenVoice, "microphone_outline", R.string.suzu_voice_title),
    Editor("editor", KeyCommand.OpenEditor, "cursor_text", R.string.toolbar_keys_editor),
    Clipboard("clipboard", KeyCommand.OpenClipboard, "clipboard_text_outline", R.string.clipboard),
    Emoji("emoji", KeyCommand.OpenSymbols(SymbolGroup.Emoji), "emoticon_outline", R.string.toolbar_keys_emoji),
    Hide("hide", KeyCommand.Hide, "keyboard_close", R.string.toolbar_keys_hide),
}

/** 功能键的顺序和显示与否，存成 "ascii,-voice,editor" 这样的一串，前面带减号的是隐藏的 */
object ToolbarKeys {
    data class Item(val key: ToolbarKey, val visible: Boolean)

    val pref get() = AppPrefs.defaultInstance().keyboard.toolbarKeys

    fun load(): List<Item> = parse(pref.getValue())

    fun isVisible(key: ToolbarKey): Boolean = load().any { it.key == key && it.visible }

    fun save(items: List<Item>) = pref.setValue(format(items))

    fun format(items: List<Item>): String = items.joinToString(",") { if (it.visible) it.key.id else "-" + it.key.id }

    /** 不认识的跳过。没写到的是后来新增的键，照默认位置补上 */
    fun parse(text: String): List<Item> {
        val items = text.split(',').mapNotNull { word ->
            val id = word.trim().removePrefix("-")
            ToolbarKey.entries.find { it.id == id }?.let { Item(it, !word.trim().startsWith("-")) }
        }.distinctBy { it.key }.toMutableList()
        ToolbarKey.entries.forEachIndexed { i, key ->
            if (items.none { it.key == key }) items.add(minOf(i, items.size), Item(key, true))
        }
        return items
    }
}
