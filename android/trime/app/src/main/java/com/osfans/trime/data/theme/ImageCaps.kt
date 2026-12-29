// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.data.theme

import android.graphics.Bitmap
import android.graphics.BitmapShader
import android.graphics.Canvas
import android.graphics.Matrix
import android.graphics.Paint
import android.graphics.PorterDuff
import android.graphics.PorterDuffColorFilter
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.Shader
import android.view.View

/** 按键当蒙版：每个键帽画出背景图落在自己位置上的那一块，拼起来是铺满 [root] 的一张图 */
class ImageCaps(private val image: Bitmap, dimColor: Int, private val root: View) {
    private val shader = BitmapShader(image, Shader.TileMode.CLAMP, Shader.TileMode.CLAMP)
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG or Paint.FILTER_BITMAP_FLAG).apply {
        if (dimColor != 0) colorFilter = PorterDuffColorFilter(dimColor, PorterDuff.Mode.SRC_ATOP)
    }
    private val matrix = Matrix()
    private val rect = RectF()
    private val origin = IntArray(2)
    private val here = IntArray(2)

    fun draw(canvas: Canvas, view: View, bounds: Rect, radius: Float) {
        if (root.width == 0 || root.height == 0) return
        root.getLocationInWindow(origin)
        view.getLocationInWindow(here)
        place(matrix, image.width, image.height, root.width, root.height, here[0] - origin[0], here[1] - origin[1])
        shader.setLocalMatrix(matrix)
        paint.shader = shader
        rect.set(bounds)
        canvas.drawRoundRect(rect, radius, radius, paint)
    }

    companion object {
        /** 图片居中裁满整块键盘，再换算到位于 ([x], [y]) 的键帽自己的坐标 */
        internal fun place(out: Matrix, imageWidth: Int, imageHeight: Int, width: Int, height: Int, x: Int, y: Int) {
            val k = maxOf(width.toFloat() / imageWidth, height.toFloat() / imageHeight)
            out.setScale(k, k)
            out.postTranslate((width - imageWidth * k) / 2 - x, (height - imageHeight * k) / 2 - y)
        }
    }
}
