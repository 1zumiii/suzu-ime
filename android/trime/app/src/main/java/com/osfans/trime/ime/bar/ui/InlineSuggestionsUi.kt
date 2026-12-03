/*
 * SPDX-FileCopyrightText: 2015 - 2025 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ime.bar.ui

import android.content.Context
import android.graphics.Color
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.PixelFormat
import android.graphics.PorterDuff
import android.graphics.Rect
import android.graphics.Shader
import android.os.Build
import android.util.Size
import android.view.Gravity
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.Surface
import android.view.SurfaceControl
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.widget.FrameLayout
import android.widget.HorizontalScrollView
import android.widget.LinearLayout
import android.widget.inline.InlineContentView
import androidx.annotation.RequiresApi
import androidx.core.view.children
import androidx.core.view.doOnPreDraw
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
import splitties.views.dsl.core.matchParent
import splitties.views.dsl.core.view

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

    private val rows = FrameLayout(ctx)
    private var currentRow: LinearLayout? = null
    private var pendingRow: LinearLayout? = null

    private val fadeWidth = ctx.dp(FADE_WIDTH_DP)
    private var fadeSurface: SurfaceControl? = null
    private var fadeDrawnSize = Size(0, 0)
    private var fadeDrawnColor = 0
    private var fadeRight = 0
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
            scrollView.addView(rows, FrameLayout.LayoutParams(WRAP_CONTENT, MATCH_PARENT))
            scrollSurfaceView.holder.addCallback(object : SurfaceHolder.Callback {
                override fun surfaceCreated(holder: SurfaceHolder) {
                    syncSurfaces()
                    updateFade()
                }

                override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) = updateFade()

                override fun surfaceDestroyed(holder: SurfaceHolder) = releaseFade()
            })
            scrollView.setOnScrollChangeListener { _, _, _, _, _ -> updateFade() }
            scrollView.addOnLayoutChangeListener { _, _, _, _, _, _, _, _, _ -> updateFade() }
            rows.addOnLayoutChangeListener { _, _, _, _, _, _, _, _, _ -> updateFade() }
        }
    }

    @RequiresApi(Build.VERSION_CODES.R)
    fun clear() {
        pendingRow = null
        currentRow = null
        rows.removeAllViews()
        scrollView.scrollTo(0, 0)
        updateFade()
    }

    /** 配色切换后重画渐隐 */
    fun refreshColors() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            updateFade()
        }
    }

    @RequiresApi(Build.VERSION_CODES.R)
    fun setScrollableViews(views: List<InlineContentView>) {
        pendingRow?.let(rows::removeView)
        val row = LinearLayout(ctx).apply {
            gravity = Gravity.CENTER
            addOnLayoutChangeListener { view, _, _, _, _, _, _, _, _ ->
                if (view === currentRow) updateFade()
            }
        }
        pendingRow = row
        views.forEach { card ->
            card.setSurfaceControlCallback(object : InlineContentView.SurfaceControlCallback {
                override fun onCreated(surfaceControl: SurfaceControl) = syncSurfaces()
                override fun onDestroyed(surfaceControl: SurfaceControl) = Unit
            })
            row.addView(card)
        }
        rows.addView(row, FrameLayout.LayoutParams(WRAP_CONTENT, MATCH_PARENT, Gravity.CENTER))
        rows.doOnPreDraw {
            if (row === pendingRow || row === currentRow) syncSurfaces()
        }
    }

    @RequiresApi(Build.VERSION_CODES.R)
    private fun syncSurfaces() {
        if (!scrollSurfaceView.holder.surface.isValid) return
        val parent = scrollSurfaceView.surfaceControl
        val next = pendingRow
        val incoming = cardSurfaces(next)
        val ready = next != null && incoming.size == next.childCount
        SurfaceControl.Transaction().use { tx ->
            cardSurfaces(currentRow).forEach { tx.reparent(it, parent).setLayer(it, 0).setVisibility(it, !ready) }
            incoming.forEach { tx.reparent(it, parent).setLayer(it, 0).setVisibility(it, ready) }
            // 卡片重挂时一并恢复渐隐层级，即使新旧两行的宽度和配色完全相同。
            fadeSurface?.let { tx.reparent(it, parent).setLayer(it, Int.MAX_VALUE) }
            tx.apply()
        }
        if (ready) {
            currentRow?.let(rows::removeView)
            currentRow = next
            pendingRow = null
            scrollView.scrollTo(0, 0)
            updateFade()
            rows.doOnPreDraw { if (currentRow === next) updateFade() }
        }
    }

    @RequiresApi(Build.VERSION_CODES.R)
    private fun cardSurfaces(row: LinearLayout?): List<SurfaceControl> {
        if (row == null) return emptyList()
        return row.children.filterIsInstance<InlineContentView>()
            .mapNotNull { it.surfaceControl }
            .filter { it.isValid }
            .toList()
    }

    /** 右侧还有没露出的卡片时显示渐隐，滚到头或放得下时隐藏 */
    @RequiresApi(Build.VERSION_CODES.R)
    private fun updateFade() {
        val holder = scrollSurfaceView.holder
        if (!holder.surface.isValid) return
        val width = scrollSurfaceView.width
        val height = scrollSurfaceView.height
        // 换行期间两行共用一个容器，居中的当前行可能有水平偏移。
        val contentRight = currentRow?.right ?: 0
        val show = width > fadeWidth && height > 0 && contentRight - scrollView.scrollX > width
        if (!show) {
            if (fadeShown) {
                fadeSurface?.let { sc -> SurfaceControl.Transaction().use { it.setVisibility(sc, false).apply() } }
                fadeShown = false
            }
            return
        }
        val color = fadeColor()
        if (fadeShown && width == fadeRight && height == fadeDrawnSize.height && color == fadeDrawnColor) return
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
        val resized = size != fadeDrawnSize
        if (resized) {
            SurfaceControl.Transaction().use { it.setBufferSize(sc, size.width, size.height).apply() }
        }
        if (resized || color != fadeDrawnColor) {
            drawFade(sc, size, color)
            fadeDrawnSize = size
            fadeDrawnColor = color
        }
        // 源区域必须给出缓冲区的实际大小，传 null 时系统按宽 0 算缩放，图层会被放大到盖满整个建议区
        if (!fadeShown || resized || width != fadeRight) {
            SurfaceControl.Transaction().use { tx ->
                @Suppress("DEPRECATION")
                tx.setGeometry(
                    sc,
                    Rect(0, 0, size.width, size.height),
                    Rect(width - size.width, 0, width, size.height),
                    Surface.ROTATION_0,
                ).setLayer(sc, Int.MAX_VALUE).setVisibility(sc, true).apply()
            }
            fadeRight = width
        }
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
