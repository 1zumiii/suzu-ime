/* SPDX-License-Identifier: GPL-3.0-or-later */

package com.osfans.trime.ui.common

import android.content.Context
import android.view.Gravity
import android.widget.LinearLayout
import android.widget.TextView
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
) {
    val reading = TextView(this).apply {
        text = formatProgress(progress)
        gravity = Gravity.CENTER
    }
    val slider = Slider(this).apply {
        valueTo = maxProgress.coerceAtLeast(1).toFloat()
        stepSize = 1f
        value = progress.toFloat()
        isEnabled = maxProgress > 0
        contentDescription = title
        setLabelFormatter { formatProgress(it.toInt()).toString() }
        addOnChangeListener { _, selected, _ -> reading.text = formatProgress(selected.toInt()) }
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
