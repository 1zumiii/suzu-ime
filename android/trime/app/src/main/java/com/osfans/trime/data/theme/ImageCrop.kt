// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.data.theme

import kotlin.math.roundToInt

/** 背景图的取景：框中心在图上的位置（0 到 1）和放大倍数，1 倍是刚好铺满键盘。与屏幕和图片尺寸无关 */
data class ImageCrop(val x: Float = 0.5f, val y: Float = 0.5f, val zoom: Float = 1f) {
    /** 取景框，单位是图片像素 */
    class Frame(val left: Float, val top: Float, val width: Float, val height: Float)

    /** [ratio] 是键盘的高宽比。框始终落在图里 */
    fun frame(imageWidth: Int, imageHeight: Int, ratio: Float): Frame {
        val w = minOf(imageWidth.toFloat(), imageHeight / ratio) / zoom.coerceIn(1f, MAX_ZOOM)
        val h = w * ratio
        return Frame(
            (x * imageWidth - w / 2).coerceIn(0f, maxOf(0f, imageWidth - w)),
            (y * imageHeight - h / 2).coerceIn(0f, maxOf(0f, imageHeight - h)),
            w,
            h,
        )
    }

    /** 图跟着手指移动，[dx]、[dy] 以键盘宽度为 1 */
    fun moved(dx: Float, dy: Float, imageWidth: Int, imageHeight: Int, ratio: Float): ImageCrop {
        val f = frame(imageWidth, imageHeight, ratio)
        return at(f.left - dx * f.width, f.top - dy * f.width, zoom, imageWidth, imageHeight, ratio)
    }

    /** 框在图上的横、纵位置，0 到 100；这个方向刚好铺满、没有余地可移时为 null */
    fun position(imageWidth: Int, imageHeight: Int, ratio: Float): Pair<Int?, Int?> {
        val f = frame(imageWidth, imageHeight, ratio)
        fun percent(at: Float, room: Float) = if (room < 1f) null else (at / room * 100).roundToInt()
        return percent(f.left, imageWidth - f.width) to percent(f.top, imageHeight - f.height)
    }

    /** 把框移到指定位置，null 的方向不动 */
    fun placed(x: Int?, y: Int?, imageWidth: Int, imageHeight: Int, ratio: Float): ImageCrop {
        val f = frame(imageWidth, imageHeight, ratio)
        val left = x?.let { (imageWidth - f.width) * it / 100 } ?: f.left
        val top = y?.let { (imageHeight - f.height) * it / 100 } ?: f.top
        return at(left, top, zoom, imageWidth, imageHeight, ratio)
    }

    /** 以键盘上的一点为中心缩放，[fx]、[fy] 是该点在键盘里的位置（0 到 1） */
    fun zoomed(factor: Float, fx: Float, fy: Float, imageWidth: Int, imageHeight: Int, ratio: Float): ImageCrop {
        val f = frame(imageWidth, imageHeight, ratio)
        val z = (zoom * factor).coerceIn(1f, MAX_ZOOM)
        val w = minOf(imageWidth.toFloat(), imageHeight / ratio) / z
        return at(f.left + fx * (f.width - w), f.top + fy * (f.height - w * ratio), z, imageWidth, imageHeight, ratio)
    }

    private fun at(left: Float, top: Float, zoom: Float, imageWidth: Int, imageHeight: Int, ratio: Float): ImageCrop {
        val w = minOf(imageWidth.toFloat(), imageHeight / ratio) / zoom
        val f = ImageCrop((left + w / 2) / imageWidth, (top + w * ratio / 2) / imageHeight, zoom).frame(imageWidth, imageHeight, ratio)
        return ImageCrop((f.left + f.width / 2) / imageWidth, (f.top + f.height / 2) / imageHeight, zoom)
    }

    companion object {
        const val MAX_ZOOM = 5f
    }
}
