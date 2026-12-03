/*
 * SPDX-FileCopyrightText: 2015 - 2025 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ime.bar.ui

import android.content.Context
import android.os.Build
import android.graphics.Color
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.PixelFormat
import android.graphics.PorterDuff
import android.graphics.Rect
import android.graphics.Shader
import android.util.Size
import android.view.Surface
import android.view.SurfaceControl
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.widget.HorizontalScrollView
import android.widget.inline.InlineContentView
import androidx.annotation.RequiresApi
import androidx.core.view.updateLayoutParams
import com.google.android.flexbox.FlexWrap
import com.google.android.flexbox.FlexboxLayout
import com.google.android.flexbox.JustifyContent
import splitties.dimensions.dp
import splitties.views.dsl.constraintlayout.centerOn
import splitties.views.dsl.constraintlayout.centerVertically
import splitties.views.dsl.constraintlayout.constraintLayout
import splitties.views.dsl.constraintlayout.endOfParent
import splitties.views.dsl.constraintlayout.lParams
import splitties.views.dsl.constraintlayout.matchConstraints
import splitties.views.dsl.constraintlayout.startOfParent
import splitties.views.dsl.core.Ui
import splitties.views.dsl.core.add
import splitties.views.dsl.core.lParams
import splitties.views.dsl.core.matchParent
import splitties.views.dsl.core.view
import splitties.views.dsl.core.wrapContent

/**
 * 自动填充建议栏。建议卡片由自动填充服务渲染成独立的 Surface，挂到 [scrollSurfaceView] 下面，
 * 普通 View 盖不住它们，所以右侧渐隐另建一个子 Surface，层级放在卡片之上。
 */
class InlineSuggestionsUi(
    override val ctx: Context,
    private val fadeColor: () -> Int,
) : Ui {
    private val scrollView = ctx.view(::HorizontalScrollView) {
        isFillViewport = true
        scrollBarSize = dp(1)
    }

    private val scrollSurfaceView = ctx.view(::SurfaceView) {
        setZOrderOnTop(true)
    }

    private val scrollableContentViews = mutableListOf<InlineContentView>()

    private val fadeWidth = ctx.dp(FADE_WIDTH_DP)
    private var fadeSurface: SurfaceControl? = null
    private var fadeDrawnSize = Size(0, 0)
    private var fadeDrawnColor = 0
    private var fadeShown = false

    override val root = constraintLayout {
        add(
            scrollView,
            lParams(matchConstraints, matchParent) {
                startOfParent()
                endOfParent()
                centerVertically()
            },
        )
        add(
            scrollSurfaceView,
            lParams(matchConstraints, matchParent) {
                centerOn(scrollView)
            },
        )
    }

    init {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            scrollSurfaceView.holder.addCallback(object : SurfaceHolder.Callback {
                override fun surfaceCreated(holder: SurfaceHolder) = updateFade()

                override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) = updateFade()

                override fun surfaceDestroyed(holder: SurfaceHolder) = releaseFade()
            })
            scrollView.setOnScrollChangeListener { _, _, _, _, _ -> updateFade() }
            scrollView.addOnLayoutChangeListener { _, _, _, _, _, _, _, _, _ -> updateFade() }
        }
    }

    @RequiresApi(Build.VERSION_CODES.R)
    private fun clearScrollView() {
        scrollView.scrollTo(0, 0)
        scrollView.removeAllViews()
        scrollableContentViews.forEach { v ->
            v.surfaceControl?.let { sc ->
                SurfaceControl.Transaction().reparent(sc, null).apply()
            }
        }
        scrollableContentViews.clear()
    }

    @RequiresApi(Build.VERSION_CODES.R)
    fun clear() {
        clearScrollView()
        updateFade()
    }

    /** 配色切换后重画渐隐 */
    fun refreshColors() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) updateFade()
    }

    @RequiresApi(Build.VERSION_CODES.R)
    fun setScrollableViews(views: List<InlineContentView?>) {
        val flexbox = view(::FlexboxLayout) {
            flexWrap = FlexWrap.NOWRAP
            justifyContent = JustifyContent.CENTER
            // 卡片是异步填充的，排好版后才知道右边是否还有内容
            addOnLayoutChangeListener { _, _, _, _, _, _, _, _, _ -> updateFade() }
        }
        val parentSurfaceControl = scrollSurfaceView.surfaceControl
        views.forEach {
            if (it == null) return@forEach
            scrollableContentViews.add(it)
            it.setSurfaceControlCallback(object : InlineContentView.SurfaceControlCallback {
                override fun onCreated(surfaceControl: SurfaceControl) {
                    // 卡片的 SurfaceView 自带相对层级，会排到渐隐层上面；setLayer 会清掉相对层级
                    SurfaceControl.Transaction()
                        .reparent(surfaceControl, parentSurfaceControl)
                        .setLayer(surfaceControl, 0)
                        .apply()
                    updateFade()
                }

                override fun onDestroyed(surfaceControl: SurfaceControl) {}
            })
            flexbox.addView(it)
            it.updateLayoutParams<FlexboxLayout.LayoutParams> {
                flexShrink = 0f
            }
        }
        scrollView.apply {
            scrollTo(0, 0)
            removeAllViews()
            add(flexbox, lParams(wrapContent, matchParent))
        }
        updateFade()
    }

    /** 右侧还有没露出的卡片时显示渐隐，滚到头或放得下时隐藏 */
    @RequiresApi(Build.VERSION_CODES.R)
    private fun updateFade() {
        val holder = scrollSurfaceView.holder
        if (!holder.surface.isValid) return
        val width = scrollSurfaceView.width
        val height = scrollSurfaceView.height
        val show = width > fadeWidth && height > 0 && scrollView.canScrollHorizontally(1)
        if (!show) {
            if (fadeShown) {
                fadeSurface?.let { SurfaceControl.Transaction().setVisibility(it, false).apply() }
                fadeShown = false
            }
            return
        }
        val color = fadeColor()
        val size = Size(fadeWidth, height)
        val sc = fadeSurface ?: SurfaceControl.Builder()
            .setName("suzu-inline-fade")
            .setParent(scrollSurfaceView.surfaceControl)
            .setFormat(PixelFormat.TRANSLUCENT)
            .setBufferSize(size.width, size.height)
            .build()
            .also {
                fadeSurface = it
                fadeDrawnSize = Size(0, 0)
            }
        val tx = SurfaceControl.Transaction()
        scrollableContentViews.forEach { v -> v.surfaceControl?.let { tx.setLayer(it, 0) } }
        if (size != fadeDrawnSize || color != fadeDrawnColor) {
            tx.setBufferSize(sc, size.width, size.height).apply()
            drawFade(sc, size, color)
            fadeDrawnSize = size
            fadeDrawnColor = color
        }
        // 源区域必须给出缓冲区的实际大小，传 null 时系统按宽 0 算缩放，图层会被放大到盖满整个建议区
        @Suppress("DEPRECATION")
        tx.setGeometry(
            sc,
            Rect(0, 0, size.width, size.height),
            Rect(width - size.width, 0, width, size.height),
            Surface.ROTATION_0,
        )
            .setLayer(sc, Int.MAX_VALUE)
            .setVisibility(sc, true)
            .apply()
        fadeShown = true
    }

    @RequiresApi(Build.VERSION_CODES.R)
    private fun drawFade(sc: SurfaceControl, size: Size, color: Int) {
        val surface = Surface(sc)
        try {
            val canvas = surface.lockCanvas(null)
            canvas.drawColor(Color.TRANSPARENT, PorterDuff.Mode.CLEAR)
            val paint = Paint().apply {
                shader = LinearGradient(
                    0f, 0f, size.width.toFloat(), 0f,
                    color and 0x00FFFFFF, color,
                    Shader.TileMode.CLAMP,
                )
            }
            canvas.drawRect(0f, 0f, size.width.toFloat(), size.height.toFloat(), paint)
            surface.unlockCanvasAndPost(canvas)
        } finally {
            surface.release()
        }
    }

    @RequiresApi(Build.VERSION_CODES.R)
    private fun releaseFade() {
        fadeSurface?.let {
            SurfaceControl.Transaction().reparent(it, null).apply()
            it.release()
        }
        fadeSurface = null
        fadeShown = false
        fadeDrawnSize = Size(0, 0)
    }

    private companion object {
        const val FADE_WIDTH_DP = 32
    }
}
