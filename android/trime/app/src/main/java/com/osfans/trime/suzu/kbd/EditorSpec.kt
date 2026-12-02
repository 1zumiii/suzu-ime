// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import android.text.InputType
import android.view.inputmethod.EditorInfo
import com.osfans.trime.data.theme.model.GeneralStyle

/** 从 EditorInfo 转换的纯数据，测试里直接构造 */
data class EditorSpec(
    val packageName: String,
    val fieldId: Int,
    val inputType: Int, // EditorInfo.inputType 原值
    val imeOptions: Int, // EditorInfo.imeOptions 原值
    val selStart: Int = 0,
    val selEnd: Int = 0,
    val actionId: Int = 0,
    val actionLabel: String? = null,
) {
    val hasActionLabel: Boolean
        get() = !actionLabel.isNullOrEmpty()

    val isPassword: Boolean
        get() {
            val inputClass = inputType and InputType.TYPE_MASK_CLASS
            val inputVariation = inputType and InputType.TYPE_MASK_VARIATION
            return inputClass == InputType.TYPE_CLASS_TEXT &&
                (
                    inputVariation == InputType.TYPE_TEXT_VARIATION_PASSWORD ||
                        inputVariation == InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD ||
                        inputVariation == InputType.TYPE_TEXT_VARIATION_WEB_PASSWORD
                )
        }

    val isNumeric: Boolean
        get() {
            val inputClass = inputType and InputType.TYPE_MASK_CLASS
            return inputClass == InputType.TYPE_CLASS_NUMBER ||
                inputClass == InputType.TYPE_CLASS_PHONE ||
                inputClass == InputType.TYPE_CLASS_DATETIME
        }

    val isIncognito: Boolean
        get() = imeOptions and EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING != 0

    val isRestricted: Boolean
        get() = isPassword || isNumeric || isIncognito

    internal val isForcedAscii: Boolean
        get() {
            if (imeOptions and EditorInfo.IME_FLAG_FORCE_ASCII != 0) return true
            val inputClass = inputType and InputType.TYPE_MASK_CLASS
            if (inputClass != InputType.TYPE_CLASS_TEXT) return false
            return when (inputType and InputType.TYPE_MASK_VARIATION) {
                InputType.TYPE_TEXT_VARIATION_EMAIL_ADDRESS,
                InputType.TYPE_TEXT_VARIATION_PASSWORD,
                InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD,
                InputType.TYPE_TEXT_VARIATION_WEB_EMAIL_ADDRESS,
                InputType.TYPE_TEXT_VARIATION_WEB_PASSWORD,
                -> true
                else -> false
            }
        }

    internal fun resolveEnterLabel(labels: GeneralStyle.EnterLabel): String {
        if (imeOptions and EditorInfo.IME_FLAG_NO_ENTER_ACTION != 0) {
            return labels.default
        }
        return when (imeOptions and EditorInfo.IME_MASK_ACTION) {
            EditorInfo.IME_ACTION_DONE -> labels.done
            EditorInfo.IME_ACTION_GO -> labels.go
            EditorInfo.IME_ACTION_NEXT -> labels.next
            EditorInfo.IME_ACTION_PREVIOUS -> labels.pre
            EditorInfo.IME_ACTION_SEARCH -> labels.search
            EditorInfo.IME_ACTION_SEND -> labels.send
            else -> labels.default
        }
    }

    companion object
}
