/*
 * SPDX-FileCopyrightText: 2015 - 2024 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ime.composition

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.util.AttributeSet
import android.view.GestureDetector
import android.view.MotionEvent
import android.widget.TextView

@SuppressLint("AppCompatCustomView")
class PreeditTextView
@JvmOverloads
constructor(
    context: Context,
    attributeSet: AttributeSet? = null,
) : TextView(context, attributeSet) {
    var onMoveCursor: ((Int) -> Unit)? = null

    /** 光标在第几个字前面。在末尾时不画，为 -1 */
    var caret = -1
        set(value) {
            field = value
            invalidate()
        }
    private val caretPaint = Paint()

    // 编码栏紧挨着候选，想点首选时容易点到这里，所以轻点不管，长按才移动光标
    private val gestures = GestureDetector(
        context,
        object : GestureDetector.SimpleOnGestureListener() {
            override fun onDown(e: MotionEvent) = true

            override fun onLongPress(e: MotionEvent) {
                onMoveCursor?.invoke(getOffsetForPosition(e.x, e.y))
            }
        },
    )

    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(event: MotionEvent): Boolean = gestures.onTouchEvent(event) || super.onTouchEvent(event)

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val layout = layout ?: return
        if (caret !in 0 until text.length) return
        val x = totalPaddingLeft + layout.getPrimaryHorizontal(caret)
        caretPaint.color = currentTextColor
        caretPaint.strokeWidth = 1.5f * resources.displayMetrics.density
        canvas.drawLine(x, totalPaddingTop + layout.getLineTop(0).toFloat(), x, totalPaddingTop + layout.getLineBottom(0).toFloat(), caretPaint)
    }
}
