// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import com.osfans.trime.ime.keyboard.T9

/**
 * 九键下引擎快照的显示处理：开了九键时方案保留候选的拼音注释（核心设置补丁写 translator/keep_comments），
 * 这里把它从候选栏拿掉，改用首选的拼音显示编码栏（64426 显示成 ni hao）。
 * 对不上输入码时编码栏照常显示 Rime 的编码。只改显示，输入码与候选文字不动
 */
object T9Display {
    /**
     * 九键组字时切到英文要上屏的文字：编码栏显示的拼音去掉空格（部分选词时带着选好的字）。
     * 数字串上屏没有用，拼音对不上输入码时返回 null，由调用方上屏首选
     */
    fun asciiText(snap: EngineSnapshot): String? =
        apply(snap).composition.text.filterNot { it == ' ' }.takeIf { it.isNotEmpty() && it.none(T9::isDigitKey) }

    fun apply(snap: EngineSnapshot): EngineSnapshot {
        if (snap.candidates.none { T9.isPinyin(it.comment) }) return snap
        val top = snap.candidates.getOrNull(snap.highlighted) ?: snap.candidates.firstOrNull()
        // 部分选词后：选好的字原样留着，只把后面没确认的那段按拼音显示
        val part = T9.partial(snap.rawInput, snap.composition.text)
        val shown = T9.display(snap.rawInput.substring(part?.inputLength ?: 0), top?.comment)?.let { (part?.text ?: "") + it }
        val composition = if (shown != null && snap.composition.text.isNotEmpty()) {
            Composition(text = shown, cursor = shown.length, selStart = shown.length, selEnd = shown.length)
        } else {
            snap.composition
        }
        return snap.copy(
            candidates = snap.candidates.map { if (T9.isPinyin(it.comment)) it.copy(comment = null) else it },
            composition = composition,
        )
    }
}
