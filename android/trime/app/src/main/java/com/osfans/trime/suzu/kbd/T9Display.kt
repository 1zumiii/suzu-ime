// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import com.osfans.trime.ime.composition.PreeditCaret
import com.osfans.trime.ime.keyboard.T9

/**
 * 九键下引擎快照的显示处理：开了九键时方案保留候选的拼音注释（核心设置补丁写 translator/keep_comments），
 * 这里把它从候选栏拿掉，改用首选的拼音显示编码栏（64426 显示成 ni hao）。
 * 对不上输入码时编码栏照常显示 Rime 的编码。只改显示，输入码与候选文字不动
 */
object T9Display {
    fun apply(snap: EngineSnapshot): EngineSnapshot {
        if (snap.candidates.none { T9.pinyinOf(it.comment) != null }) return snap
        val top = snap.candidates.getOrNull(snap.highlighted) ?: snap.candidates.firstOrNull()
        // 部分选词后：选好的字原样留着，只把后面没确认的那段按拼音显示
        val part = T9.partial(snap.rawInput, snap.composition.text)
        val preedit = snap.composition.text.removePrefix(part?.text ?: "")
        val shown = T9.display(snap.rawInput.substring(part?.inputLength ?: 0), T9.pinyinOf(top?.comment), preedit)?.let { (part?.text ?: "") + it }
        val composition = if (shown != null && snap.composition.text.isNotEmpty()) {
            val behind = PreeditCaret.behind(snap.composition.text, snap.composition.cursor)
            Composition(text = shown, cursor = PreeditCaret.offset(shown, behind), selStart = shown.length, selEnd = shown.length)
        } else {
            snap.composition
        }
        return snap.copy(
            candidates = snap.candidates.map { it.copy(comment = T9.hidePinyin(it.comment)) },
            composition = composition,
        )
    }
}
