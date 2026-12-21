// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu

import android.content.Context
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.ImageDecoder
import android.graphics.drawable.Animatable
import android.graphics.drawable.BitmapDrawable
import android.graphics.drawable.Drawable
import android.os.Build
import android.util.LruCache
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.ProgressBar
import android.widget.TextView
import com.google.android.material.R as MR
import com.osfans.trime.suzu.ReleaseNotes.Block
import com.osfans.trime.ui.common.themeColor
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.ByteArrayOutputStream
import java.net.HttpURLConnection
import java.net.URI
import java.net.URL
import java.nio.ByteBuffer

/**
 * 更新说明里的图片与 HTML（ime-227，规则与 Windows 的 ReleaseNotes.cs、macOS 的 ReleaseNotesImages.swift 相同）。
 * 独占一行的 Markdown 图片和整行 HTML 里的 img 标签成为图片块，只加载 GitHub 上的 https 图片，
 * 其他地址与加载失败时只留说明文字。其余 HTML 标签一律去掉、不执行。
 */
object ReleaseNotesHtml {
    /** 可以加载的图片域名：发布说明里的图都传在 GitHub 上（附件、仓库文件） */
    private val imageHosts = setOf(
        "github.com",
        "raw.githubusercontent.com",
        "user-images.githubusercontent.com",
        "private-user-images.githubusercontent.com",
    )

    // 只认常见的 HTML 标签名，避免把“<5 ms”之类的正文当成标签
    private const val TAG_NAMES = "p|div|span|img|br|hr|a|picture|source|center|details|summary|sub|sup|b|i|em|strong|kbd|video"
    private val htmlTag = Regex("""</?(?:$TAG_NAMES)\b[^<>]*/?>""", RegexOption.IGNORE_CASE)
    private val imgTag = Regex("""<img\b[^<>]*>""", RegexOption.IGNORE_CASE)
    private val attr = Regex("""\b([a-zA-Z-]+)\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s"'>]+))""")
    private val mdImage = Regex("""^\[?!\[([^\]]*)]\(\s*(\S+?)\s*(?:"[^"]*")?\)(?:]\([^)]*\))?$""")
    private val entity = Regex("""&(#[xX][0-9a-fA-F]+|#[0-9]+|[a-zA-Z]+);""")
    private val named = mapOf("amp" to "&", "lt" to "<", "gt" to ">", "quot" to "\"", "apos" to "'", "nbsp" to "\u00A0")

    /** 整行只有 HTML 标签（如 GitHub 上居中图片用的 <p align="center"><img …></p>） */
    fun isHtmlLine(t: String): Boolean = t.startsWith("<") && htmlTag.replace(t, "").isBlank()

    /** 整行 HTML 里的每个 img 成为图片块，其余标签丢弃 */
    fun imageBlocks(t: String): List<Block> = imgTag.findAll(t).flatMap { imageBlock(imageFromTag(it.value)) }.toList()

    /** 独占一行的 Markdown 图片（也认外面包一层链接的写法）。不是图片行时为 null */
    fun standaloneImage(t: String): List<Block>? {
        val m = mdImage.find(t) ?: return null
        return imageBlock(Block.Image(m.groupValues[2], m.groupValues[1]))
    }

    fun isAllowedImage(url: String): Boolean {
        val uri = runCatching { URI(url) }.getOrNull() ?: return false
        return uri.isAbsolute && uri.scheme.equals("https", ignoreCase = true) && uri.host?.lowercase() in imageHosts
    }

    /** 行内的 HTML 标签：img 换成说明文字，br 换行，其余去掉只留文字 */
    fun stripInline(s: String): String = htmlTag.replace(s) { m ->
        val tag = m.value.lowercase()
        when {
            tag.startsWith("<img") -> imageFromTag(m.value).alt
            tag.startsWith("<br") -> "\n"
            else -> ""
        }
    }

    private fun imageBlock(img: Block.Image): List<Block> = when {
        isAllowedImage(img.url) -> listOf(img)
        img.alt.isNotBlank() -> listOf(Block.Paragraph(img.alt.trim()))
        else -> emptyList()
    }

    /** img 标签的 src、alt 与 width：width 为“75%”时是占可用宽度的百分比，为“395”或“395px”时是像素上限 */
    private fun imageFromTag(tag: String): Block.Image {
        val attrs = mutableMapOf<String, String>()
        for (a in attr.findAll(tag)) {
            val v = a.groups[2]?.value ?: a.groups[3]?.value ?: a.groups[4]?.value ?: ""
            attrs.putIfAbsent(a.groupValues[1].lowercase(), decodeEntities(v))
        }
        var width: Double? = null
        var percent = false
        attrs["width"]?.trim()?.let { w ->
            percent = w.endsWith("%")
            val num = when {
                percent -> w.dropLast(1)
                w.endsWith("px", ignoreCase = true) -> w.dropLast(2)
                else -> w
            }.trim().toDoubleOrNull()
            if (num != null && num > 0) width = if (percent) minOf(num, 100.0) else num else percent = false
        }
        return Block.Image(attrs["src"] ?: "", attrs["alt"] ?: "", width, percent)
    }

    /** HTML 实体解码：命名实体只认常用的几个，数字实体全认 */
    fun decodeEntities(s: String): String = if ('&' !in s) s else entity.replace(s) { m ->
        val body = m.groupValues[1]
        if (body.startsWith("#")) {
            val hex = body.length > 1 && (body[1] == 'x' || body[1] == 'X')
            val code = body.drop(if (hex) 2 else 1).toIntOrNull(if (hex) 16 else 10)
            if (code != null && Character.isValidCodePoint(code)) String(Character.toChars(code)) else m.value
        } else {
            named[body.lowercase()] ?: m.value
        }
    }
}

/** 图片块的显示：居中、不超过可用宽度，GIF 自动播放（Android 9 起）；加载失败只留说明文字 */
internal object ReleaseNotesImage {
    private const val MAX_BYTES = 20 shl 20
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main)

    /** 同一张图在弹窗反复打开时不重下（只缓存原始字节，动图每次重新解码才能各自播放） */
    private val cache = object : LruCache<String, ByteArray>(24 shl 20) {
        override fun sizeOf(key: String, value: ByteArray) = value.size
    }

    fun view(context: Context, b: Block.Image): View = FrameLayout(context).apply {
        val loading = ProgressBar(context).apply { isIndeterminate = true }
        val dp = context.resources.displayMetrics.density
        addView(loading, FrameLayout.LayoutParams((24 * dp).toInt(), (24 * dp).toInt(), Gravity.CENTER))
        contentDescription = b.alt
        var job: Job? = null
        addOnAttachStateChangeListener(object : View.OnAttachStateChangeListener {
            override fun onViewAttachedToWindow(v: View) {
                if (job != null) return
                job = scope.launch {
                    val drawable = withContext(Dispatchers.IO) { runCatching { decode(context, fetch(b.url)) }.getOrNull() }
                    removeAllViews()
                    if (drawable != null && drawable.intrinsicWidth > 0) {
                        addView(ImageBox(context, drawable, b), FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
                        (drawable as? Animatable)?.start()
                    } else if (b.alt.isNotBlank()) {
                        addView(TextView(context).apply {
                            text = b.alt
                            gravity = Gravity.CENTER_HORIZONTAL
                            setTextColor(context.themeColor(MR.attr.colorOnSurfaceVariant))
                        })
                    } else {
                        visibility = View.GONE
                    }
                }
            }

            override fun onViewDetachedFromWindow(v: View) {
                job?.cancel()
                job = null
            }
        })
    }

    private fun fetch(url: String): ByteArray? {
        if (!ReleaseNotesHtml.isAllowedImage(url)) return null
        cache.get(url)?.let { return it }
        // user-attachments 会跳到 GitHub 的存储（同为 https），HttpURLConnection 默认跟随
        val conn = (URL(url).openConnection() as HttpURLConnection).apply {
            connectTimeout = 10_000
            readTimeout = 20_000
            instanceFollowRedirects = true
        }
        try {
            if (conn.responseCode != HttpURLConnection.HTTP_OK) return null
            val out = ByteArrayOutputStream()
            conn.inputStream.use { input ->
                val buf = ByteArray(64 * 1024)
                while (true) {
                    val n = input.read(buf)
                    if (n < 0) break
                    out.write(buf, 0, n)
                    if (out.size() > MAX_BYTES) return null
                }
            }
            return out.toByteArray().also { cache.put(url, it) }
        } finally {
            conn.disconnect()
        }
    }

    // 比屏幕宽的图解码时就缩到屏幕宽：原尺寸的大图（约 2500 万像素以上）画的时候会超出位图上限而崩溃，
    // 显示时也只会按可用宽度缩小，先缩不影响观感
    private fun decode(context: Context, bytes: ByteArray?): Drawable? {
        if (bytes == null) return null
        val maxWidth = context.resources.displayMetrics.widthPixels.coerceAtLeast(1)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            return ImageDecoder.decodeDrawable(ImageDecoder.createSource(ByteBuffer.wrap(bytes))) { decoder, info, _ ->
                val w = info.size.width
                val h = info.size.height
                if (w > maxWidth && h > 0) decoder.setTargetSize(maxWidth, (h.toLong() * maxWidth / w).toInt().coerceAtLeast(1))
            }
        }
        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeByteArray(bytes, 0, bytes.size, bounds)
        var sample = 1
        while (bounds.outWidth / (sample * 2) >= maxWidth) sample *= 2
        val opts = BitmapFactory.Options().apply { inSampleSize = sample }
        val bmp = BitmapFactory.decodeByteArray(bytes, 0, bytes.size, opts) ?: return null
        return BitmapDrawable(context.resources, bmp)
    }

    /** 按 width 规则排图：占满一行，图片居中；百分比按可用宽度算，像素（按 dp）是上限，都不超过可用宽度 */
    private class ImageBox(context: Context, private val drawable: Drawable, private val b: Block.Image) : View(context) {
        private val density = context.resources.displayMetrics.density
        private val aspect = drawable.intrinsicHeight.toFloat() / drawable.intrinsicWidth

        init {
            drawable.callback = this
        }

        private fun target(available: Int): Int {
            val want = when {
                b.width == null -> drawable.intrinsicWidth * density
                b.percent -> available * b.width.toFloat() / 100f
                else -> b.width.toFloat() * density
            }
            return want.coerceIn(1f, available.toFloat()).toInt()
        }

        override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
            val available = MeasureSpec.getSize(widthMeasureSpec).takeIf { it > 0 } ?: (drawable.intrinsicWidth * density).toInt()
            setMeasuredDimension(available, (target(available) * aspect).toInt())
        }

        override fun onDraw(canvas: Canvas) {
            val w = target(width)
            val left = (width - w) / 2
            drawable.setBounds(left, 0, left + w, (w * aspect).toInt())
            drawable.draw(canvas)
        }

        override fun verifyDrawable(who: Drawable) = who === drawable || super.verifyDrawable(who)

        override fun onDetachedFromWindow() {
            (drawable as? Animatable)?.stop()
            super.onDetachedFromWindow()
        }

        override fun onAttachedToWindow() {
            super.onAttachedToWindow()
            (drawable as? Animatable)?.start()
        }
    }
}
