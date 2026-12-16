/* SPDX-License-Identifier: GPL-3.0-or-later */

package com.osfans.trime.ui.common

import android.content.Context
import android.text.InputType
import android.view.Gravity
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.TextView
import androidx.core.widget.doAfterTextChanged
import com.google.android.material.slider.Slider
import com.osfans.trime.R

internal fun Context.showDiscreteSliderSheet(
    title: CharSequence,
    message: CharSequence?,
    progress: Int,
    maxProgress: Int,
    formatProgress: (Int) -> CharSequence,
    onConfirm: (Int) -> Unit,
    onDefault: () -> Unit,
    // 给出时数值显示成可输入的数字框：输入的文字换成滑块位置，不合法时返回 null（滑块不动）
    parseInput: ((String) -> Int?)? = null,
) {
    val reading: TextView =
        if (parseInput == null) {
            TextView(this).apply {
                text = formatProgress(progress)
                gravity = Gravity.CENTER
            }
        } else {
            EditText(this).apply {
                setText(formatProgress(progress))
                gravity = Gravity.CENTER
                inputType = InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_DECIMAL
                isSingleLine = true
            }
        }
    var syncing = false
    val slider = Slider(this).apply {
        valueTo = maxProgress.coerceAtLeast(1).toFloat()
        stepSize = 1f
        value = progress.toFloat()
        isEnabled = maxProgress > 0
        contentDescription = title
        setLabelFormatter { formatProgress(it.toInt()).toString() }
        addOnChangeListener { _, selected, _ ->
            if (syncing) return@addOnChangeListener
            syncing = true
            reading.text = formatProgress(selected.toInt())
            syncing = false
        }
    }
    if (parseInput != null) {
        reading.doAfterTextChanged { text ->
            if (syncing) return@doAfterTextChanged
            val p = parseInput(text?.toString().orEmpty())?.coerceIn(0, maxProgress) ?: return@doAfterTextChanged
            syncing = true
            slider.value = p.toFloat()
            syncing = false
        }
    }
    val body = LinearLayout(this).apply {
        orientation = LinearLayout.VERTICAL
        addView(reading)
        addView(slider, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT))
    }
    settingsSheet(
        icon = "tune",
        title = title,
        message = message,
        body = body,
        confirm = SheetButton(getString(android.R.string.ok)) { onConfirm(slider.value.toInt()) },
        extra = SheetButton(getString(R.string.default_), onDefault),
        cancel = getString(android.R.string.cancel),
    ).show()
}
