// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd.android

import android.view.inputmethod.EditorInfo
import com.osfans.trime.suzu.kbd.EditorSpec

fun EditorSpec.Companion.from(info: EditorInfo): EditorSpec = EditorSpec(
    packageName = info.packageName ?: "",
    fieldId = info.fieldId,
    inputType = info.inputType,
    imeOptions = info.imeOptions,
    selStart = info.initialSelStart.coerceAtLeast(0),
    selEnd = info.initialSelEnd.coerceAtLeast(0),
    actionId = info.actionId,
    actionLabel = info.actionLabel?.toString(),
)
