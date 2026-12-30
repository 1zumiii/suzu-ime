// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.data.theme

import android.content.Context
import android.content.res.Resources
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.ImageDecoder
import android.graphics.Paint
import android.graphics.PorterDuff
import android.graphics.PorterDuffColorFilter
import android.graphics.drawable.BitmapDrawable
import android.graphics.drawable.Drawable
import android.net.Uri
import android.os.Build
import android.view.View
import androidx.core.graphics.drawable.toDrawable
import androidx.core.graphics.scale
import androidx.core.graphics.createBitmap
import com.osfans.trime.data.prefs.AppPrefs.Keyboard.BackgroundMode
import com.osfans.trime.util.appContext
import timber.log.Timber
import java.io.File
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.roundToInt

/**
 * 键盘背景图。应用私有目录里存裁剪好的图和供再次编辑的原图，键盘只用前者；模糊在加载时处理一次并留在内存里，打字时只贴图。
 * 偏好里记的是标记“时间|深浅|取景”：换图或重新取景后标记变化，键盘据此刷新。
 */
object KeyboardImage {
    private const val MAX_IMPORT_PX = 2048
    const val BLUR_WIDTH = 360

    private const val MAX_WIDTH_PX = 1440

    private val file get() = File(appContext.filesDir, "keyboard/background.jpg")
    private val originalFile get() = File(appContext.filesDir, "keyboard/original.jpg")

    private var source: Pair<String, Bitmap>? = null
    private var blurred: Triple<String, Int, Bitmap>? = null

    fun exists(token: String): Boolean = token.isNotEmpty() && file.exists()

    fun isDark(token: String): Boolean = token.split("|").getOrNull(1) == "d"

    /** 读取用户选的图，长边不超过 [MAX_IMPORT_PX]，透明处垫白；读不了返回 null */
    fun decode(context: Context, uri: Uri): Bitmap? = runCatching {
        val bitmap = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            ImageDecoder.decodeBitmap(ImageDecoder.createSource(context.contentResolver, uri)) { decoder, info, _ ->
                decoder.allocator = ImageDecoder.ALLOCATOR_SOFTWARE
                val longest = max(info.size.width, info.size.height)
                if (longest > MAX_IMPORT_PX) {
                    val k = MAX_IMPORT_PX.toFloat() / longest
                    decoder.setTargetSize(max(1, (info.size.width * k).roundToInt()), max(1, (info.size.height * k).roundToInt()))
                }
            }
        } else {
            val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
            context.contentResolver.openInputStream(uri).use { BitmapFactory.decodeStream(it, null, bounds) }
            var sample = 1
            while (max(bounds.outWidth, bounds.outHeight) / sample > MAX_IMPORT_PX) sample *= 2
            val options = BitmapFactory.Options().apply { inSampleSize = sample }
            context.contentResolver.openInputStream(uri).use { BitmapFactory.decodeStream(it, null, options) }
        }
        bitmap?.let(::opaque)
    }.onFailure { Timber.w(it, "Cannot decode keyboard background") }.getOrNull()

    /** 存成 JPEG 时透明处会变黑，先垫白，编辑时看到的也就是存下来的样子 */
    internal fun opaque(bitmap: Bitmap): Bitmap {
        if (!bitmap.hasAlpha()) return bitmap
        val out = createBitmap(bitmap.width, bitmap.height)
        Canvas(out).apply {
            drawColor(-1)
            drawBitmap(bitmap, 0f, 0f, null)
        }
        return out
    }

    /** 重新编辑时用的原图；早先只存了裁剪后的图，就用那张 */
    fun originalSource(): File? = (if (originalFile.exists()) originalFile else file).takeIf { it.exists() }

    fun original(): Bitmap? = originalSource()?.let { BitmapFactory.decodeFile(it.path) }

    /** 按取景框裁出背景并存下，返回写进偏好的标记；存不下返回 null。[ratio] 是键盘的高宽比，[isNew] 时连原图一起存 */
    fun save(original: Bitmap, crop: ImageCrop, ratio: Float, isNew: Boolean): String? = runCatching {
        file.parentFile?.mkdirs()
        val cropped = render(original, crop, ratio, MAX_WIDTH_PX)
        if (isNew || !originalFile.exists()) write(original, originalFile)
        write(cropped, file)
        token(System.currentTimeMillis().toString(), isDark(cropped), crop)
    }.onFailure { Timber.w(it, "Cannot save keyboard background") }.getOrNull()

    /** 存下的图是不是按这个高宽比裁的；改过键盘高度后就不是了 */
    fun fits(ratio: Float): Boolean {
        val size = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeFile(file.path, size)
        return size.outWidth > 0 && abs(size.outHeight - size.outWidth * ratio) <= 1f
    }

    internal fun write(bitmap: Bitmap, target: File) {
        val temp = File(target.path + ".tmp")
        temp.outputStream().use { check(bitmap.compress(Bitmap.CompressFormat.JPEG, 92, it)) }
        check(temp.renameTo(target))
    }

    fun token(id: String, dark: Boolean, crop: ImageCrop): String = "$id|${if (dark) "d" else "l"}|${crop.x},${crop.y},${crop.zoom}"

    fun crop(token: String): ImageCrop {
        val v = token.split("|").getOrNull(2)?.split(",")?.mapNotNull(String::toFloatOrNull)?.takeIf { it.size == 3 } ?: return ImageCrop()
        return ImageCrop(v[0], v[1], v[2])
    }

    /** 取景框里的部分，宽不超过 [maxWidth]；透明处垫白 */
    fun render(original: Bitmap, crop: ImageCrop, ratio: Float, maxWidth: Int): Bitmap {
        val frame = crop.frame(original.width, original.height, ratio)
        val w = minOf(maxWidth.toFloat(), frame.width).roundToInt().coerceAtLeast(1)
        val h = (w * ratio).roundToInt().coerceAtLeast(1)
        val out = createBitmap(w, h)
        Canvas(out).apply {
            drawColor(-1)
            val k = w / frame.width
            scale(k, k)
            translate(-frame.left, -frame.top)
            drawBitmap(original, 0f, 0f, Paint(Paint.FILTER_BITMAP_FLAG))
        }
        return out
    }

    fun isDark(bitmap: Bitmap): Boolean {
        val pixels = IntArray(16 * 16).also { bitmap.scale(16, 16).getPixels(it, 0, 16, 0, 0, 16, 16) }
        return pixels.map(KeyboardStyle::luma).average() < 0.55
    }

    /** 只透过按键显示的背景图；[root] 是图片铺满的范围。不是这种样式或图片读不了时返回 null */
    fun caps(style: KeyboardStyle, root: View): ImageCaps? =
        if (style.masked) bitmap(style)?.let { ImageCaps(it, if (style.dim > 0) style.dimColor else 0, root) } else null

    /** 带遮罩和模糊的整块背景；[style] 不用图片、图片只在按键上或读不了时返回 null */
    fun drawable(style: KeyboardStyle): Drawable? {
        if (style.background != BackgroundMode.IMAGE || style.masked) return null
        return bitmap(style)?.toDrawable(Resources.getSystem())?.tinted(style)
    }

    private fun BitmapDrawable.tinted(style: KeyboardStyle) = apply {
        isFilterBitmap = true
        if (style.dim > 0) colorFilter = PorterDuffColorFilter(style.dimColor, PorterDuff.Mode.SRC_ATOP)
    }

    @Synchronized
    fun bitmap(style: KeyboardStyle): Bitmap? {
        val token = style.image
        if (!exists(token)) return null
        blurred?.takeIf { it.first == token && it.second == style.blur }?.let { return it.third }
        val original = source?.takeIf { it.first == token }?.second
            ?: BitmapFactory.decodeFile(file.path)?.also { source = token to it }
            ?: return null
        if (style.blur <= 0) return original
        return blur(original, style.blur).also { blurred = Triple(token, style.blur, it) }
    }

    /** 先缩小再模糊，放大显示时看不出差别，耗时也小。[radiusDp] 按键盘宽约 [BLUR_WIDTH] dp 计 */
    fun blur(original: Bitmap, radiusDp: Int): Bitmap {
        val w = minOf(BLUR_WIDTH, original.width)
        val h = max(1, original.height * w / original.width)
        val pixels = IntArray(w * h).also { original.scale(w, h).getPixels(it, 0, w, 0, 0, w, h) }
        repeat(3) { boxBlur(pixels, w, h, max(1, radiusDp / 2)) }
        return Bitmap.createBitmap(pixels, w, h, Bitmap.Config.ARGB_8888)
    }

    /** 横竖各一遍的均值模糊，边缘按边上的像素延伸；连做三遍接近高斯模糊 */
    internal fun boxBlur(pixels: IntArray, w: Int, h: Int, radius: Int) {
        val line = IntArray(max(w, h))
        fun pass(start: Int, step: Int, count: Int) {
            for (i in 0 until count) line[i] = pixels[start + i * step]
            var r = 0
            var g = 0
            var b = 0
            fun add(i: Int, sign: Int) {
                val c = line[i.coerceIn(0, count - 1)]
                r += sign * (c shr 16 and 0xFF)
                g += sign * (c shr 8 and 0xFF)
                b += sign * (c and 0xFF)
            }
            for (i in -radius..radius) add(i, 1)
            val n = radius * 2 + 1
            for (i in 0 until count) {
                pixels[start + i * step] = (0xFF shl 24) or (r / n shl 16) or (g / n shl 8) or (b / n)
                add(i + radius + 1, 1)
                add(i - radius, -1)
            }
        }
        for (y in 0 until h) pass(y * w, 1, w)
        for (x in 0 until w) pass(x, w, h)
    }
}
