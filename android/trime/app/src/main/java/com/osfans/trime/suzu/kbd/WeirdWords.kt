// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import java.io.File

internal fun readWeirdWords(file: File): List<String> =
    runCatching {
        file.readLines().map { it.substringBefore('\t') }.filter { it.isNotEmpty() }
    }.getOrDefault(emptyList())

internal fun setWeirdWord(file: File, text: String, marked: Boolean, timestamp: Long): Boolean =
    runCatching {
        val old = if (file.exists()) file.readLines() else emptyList()
        val remaining = old.filterNot { it.substringBefore('\t') == text }.toMutableList()
        if (marked) remaining += "$text\t$timestamp"
        file.writeText(remaining.joinToString("\n", postfix = if (remaining.isEmpty()) "" else "\n"))
    }.isSuccess
