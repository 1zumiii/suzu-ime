// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import java.io.File

/**
 * 候选在当前输入码下是否已置顶。置顶记在用户目录 suzu/cold_word_drop.tsv 的 pin 行（pin、词、输入码，Tab 分隔），
 * 由核心的 cold_word_drop 读写；输入码是去掉空格的原始输入，与核心一致。
 */
internal fun isPinned(file: File, text: String, rawInput: String): Boolean {
    val code = rawInput.filterNot { it == ' ' }
    if (code.isEmpty() || text.isEmpty()) return false
    return runCatching {
        file.useLines { lines ->
            lines.any { line ->
                val f = line.trimEnd('\r').split('\t')
                f.size >= 3 && f[0] == "pin" && f[1] == text && f[2] == code
            }
        }
    }.getOrDefault(false)
}
