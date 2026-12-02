// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd.android.view

import android.annotation.SuppressLint
import android.content.Context
import android.content.res.Configuration
import android.content.res.Resources
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.ShapeDrawable
import android.graphics.drawable.shapes.RectShape
import android.os.Build
import android.view.View
import android.view.ViewGroup
import android.view.ViewOutlineProvider
import android.view.WindowInsets
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.ViewAnimator
import androidx.constraintlayout.widget.ConstraintLayout
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.updateLayoutParams
import androidx.recyclerview.widget.RecyclerView
import com.google.android.flexbox.FlexboxLayoutManager
import com.osfans.trime.R
import com.osfans.trime.core.CandidateProto
import com.osfans.trime.core.CompositionProto
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.theme.BuiltinTheme
import com.osfans.trime.data.theme.Theme
import com.osfans.trime.data.theme.ThemeManager
import com.osfans.trime.data.theme.ThemePrefs
import com.osfans.trime.data.theme.ThemeScope
import com.osfans.trime.ime.bar.ui.AlwaysUi
import com.osfans.trime.ime.bar.ui.CandidateUi
import com.osfans.trime.ime.candidates.compact.CompactCandidateMode
import com.osfans.trime.ime.candidates.compact.CompactCandidateViewAdapter
import com.osfans.trime.ime.candidates.unrolled.decoration.FlexboxVerticalDecoration
import com.osfans.trime.ime.composition.PreeditUi
import com.osfans.trime.ime.core.TouchEventReceiverWindow
import com.osfans.trime.ime.keyboard.KeyCommand
import com.osfans.trime.ime.keyboard.KeyPageView
import com.osfans.trime.ime.keyboard.KeyState
import com.osfans.trime.ime.keyboard.KeyboardPrefs.isLandscapeMode
import com.osfans.trime.ime.keyboard.Pages
import com.osfans.trime.suzu.kbd.BuiltinThemes
import com.osfans.trime.suzu.kbd.Candidate
import com.osfans.trime.suzu.kbd.Composition
import com.osfans.trime.suzu.kbd.HostColors
import com.osfans.trime.suzu.kbd.KeyboardActions
import com.osfans.trime.suzu.kbd.ThemeSelector
import kotlinx.coroutines.CoroutineScope
import splitties.dimensions.dp
import splitties.views.dsl.constraintlayout.above
import splitties.views.dsl.constraintlayout.below
import splitties.views.dsl.constraintlayout.bottomOfParent
import splitties.views.dsl.constraintlayout.centerHorizontally
import splitties.views.dsl.constraintlayout.centerInParent
import splitties.views.dsl.constraintlayout.constraintLayout
import splitties.views.dsl.constraintlayout.endOfParent
import splitties.views.dsl.constraintlayout.endToStartOf
import splitties.views.dsl.constraintlayout.lParams
import splitties.views.dsl.constraintlayout.startOfParent
import splitties.views.dsl.constraintlayout.startToEndOf
import splitties.views.dsl.constraintlayout.topOfParent
import splitties.views.dsl.core.add
import splitties.views.dsl.core.frameLayout
import splitties.views.dsl.core.imageView
import splitties.views.dsl.core.lParams
import splitties.views.dsl.core.matchParent
import splitties.views.dsl.core.view
import splitties.views.dsl.core.withTheme
import splitties.views.dsl.core.wrapContent
import splitties.views.dsl.recyclerview.recyclerView
import splitties.views.horizontalPadding
import splitties.views.imageDrawable
import timber.log.Timber
import kotlin.math.max

@SuppressLint("ViewConstructor")
class SuzuInputView(
    context: Context,
    private val actions: () -> KeyboardActions,
    private val prefs: AppPrefs,
    private val scope: CoroutineScope,
    private val keyStateProvider: () -> KeyState,
    private val preeditProvider: () -> String,
    private val onPalette: (ThemeScope) -> Unit = {},
) : ConstraintLayout(context) {
    val themedContext = context.withTheme(android.R.style.Theme_DeviceDefault_Settings)

    val themeScope = ThemeScope(BuiltinTheme.theme).apply {
        val initialDark = (context.resources.configuration.uiMode and Configuration.UI_MODE_NIGHT_MASK) ==
            Configuration.UI_MODE_NIGHT_YES
        val dark = ThemeSelector.isDark(prefs.keyboard.colorMode.getValue(), initialDark, null)
        updateScheme(BuiltinThemes.scheme(dark = dark, keyBackground = prefs.keyboard.keyBackground.getValue()))
    }

    private val theme: Theme get() = themeScope.theme

    private val popupRoot: FrameLayout = themedContext.frameLayout {
        layoutDirection = View.LAYOUT_DIRECTION_LTR
        isClickable = false
        isFocusable = false
    }

    val keyPreview = KeyPreview(
        context = themedContext,
        themeScope = themeScope,
        root = popupRoot,
        scope = scope,
        popupOnKeyPress = { prefs.keyboard.popupOnKeyPress.getValue() },
    )

    val keyHost = ControllerKeyHost(
        context = themedContext,
        theme = theme,
        prefs = prefs,
        actions = actions,
        keyStateProvider = keyStateProvider,
        preeditProvider = preeditProvider,
        preview = keyPreview,
    ).apply {
        val initialDark = (context.resources.configuration.uiMode and Configuration.UI_MODE_NIGHT_MASK) ==
            Configuration.UI_MODE_NIGHT_YES
        val dark = ThemeSelector.isDark(prefs.keyboard.colorMode.getValue(), initialDark, null)
        updateTheme(BuiltinThemes.of(dark = dark, keyBackground = prefs.keyboard.keyBackground.getValue()))
    }

    // 键盘页面缓存（按 pageId）
    val keyboardContainer: FrameLayout = FrameLayout(themedContext)
    private val pageCache = HashMap<String, KeyPageView>()
    var currentPageView: KeyPageView? = null
        private set

    // 候选栏部件（照搬 CompactCandidateDelegate）
    private var layoutMinWidth = 0
    private var layoutFlexGrow = 0f
    private var secondLayoutPassNeeded = false
    private var secondLayoutPassDone = false

    val candidateAdapter = CompactCandidateViewAdapter(themeScope).apply {
        setOnItemClickListener { _, _, position ->
            actions().selectCandidate(position)
        }
        setOnItemLongClickListener { _, _, position ->
            Timber.d("SuzuInputView: candidate long click deferred to stage 5c (pos=$position)")
            true
        }
    }

    private val candidateSeparator = ShapeDrawable(RectShape()).apply {
        val spacing = theme.style.candidateSpacing
        val intrinsicSize = max(spacing, themedContext.dp(spacing)).toInt()
        intrinsicWidth = intrinsicSize
        intrinsicHeight = intrinsicSize
        paint.color = themeScope.colors.candidateSeparatorColor
    }

    private val candidateLayoutManager = object : FlexboxLayoutManager(themedContext) {
        override fun canScrollHorizontally(): Boolean = false
        override fun canScrollVertically(): Boolean = false
        override fun onLayoutCompleted(state: RecyclerView.State?) {
            super.onLayoutCompleted(state)
            val cnt = childCount
            if (secondLayoutPassNeeded) {
                if (cnt < candidateAdapter.itemCount) {
                    if (secondLayoutPassDone) return
                    secondLayoutPassDone = true
                    for (i in 0 until cnt) {
                        getChildAt(i)?.updateLayoutParams<LayoutParams> {
                            flexGrow = 1f
                        }
                    }
                } else {
                    secondLayoutPassNeeded = false
                }
            }
            updateUnrollVisibility(cnt)
        }
    }

    val candidateRecyclerView: RecyclerView = themedContext.recyclerView(R.id.candidate_view) {
        itemAnimator = null
        isFocusable = false
        isFocusableInTouchMode = false
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            defaultFocusHighlightEnabled = false
        }
        adapter = candidateAdapter
        layoutManager = candidateLayoutManager
        addItemDecoration(FlexboxVerticalDecoration(candidateSeparator))
    }

    val candidateUi = CandidateUi(themedContext, themeScope, candidateRecyclerView).apply {
        unrollButton.setOnClickListener {
            Timber.d("SuzuInputView: unrolled candidate window deferred to stage 6")
        }
    }

    val alwaysUi = AlwaysUi(themedContext, themeScope) { command ->
        actions().onKey(command)
    }.apply {
        hideKeyboardButton.setOnClickListener { actions().onKey(KeyCommand.Hide) }
        aiToggle = { actions().toggleAiRerank() }
        aiLoad = { actions().loadAi() }
    }

    val barAnimator = ViewAnimator(themedContext).apply {
        add(alwaysUi.root, lParams(matchParent, matchParent))
        add(candidateUi.root, lParams(matchParent, matchParent))
        visibility = if (prefs.keyboard.hideInputBar.getValue()) View.GONE else View.VISIBLE
        background = themeScope.decorDrawable(
            "candidate_background",
            "candidate_border_color",
            themedContext.dp(theme.style.candidateBorder),
            themedContext.dp(theme.style.candidateBorderRound),
        )
    }

    // 预编辑栏部件（照搬 PreeditDelegate）
    val preeditUi = PreeditUi(
        themedContext,
        themeScope,
        setupPreeditView = {
            setupPreeditBackground(this)
            horizontalPadding = dp(theme.preedit.horizontalPadding)
        },
        onMoveCursor = { pos -> actions().moveCompositionCursor(pos) },
    ).apply {
        root.alpha = theme.preedit.alpha
        root.visibility = View.INVISIBLE
    }

    private val touchEventReceiverWindow = TouchEventReceiverWindow(preeditUi.root)

    private val keyboardBackground = imageView {
        scaleType = ImageView.ScaleType.CENTER_CROP
    }

    private val placeholderListener = OnClickListener { }

    private val leftPaddingSpace = view(::View) {
        isFocusable = false
        setOnClickListener(placeholderListener)
    }

    private val rightPaddingSpace = view(::View) {
        isFocusable = false
        setOnClickListener(placeholderListener)
    }

    private val bottomPaddingSpace = view(::View) {
        isFocusable = false
        setOnClickListener(placeholderListener)
    }

    val keyboardView: View

    private val themedBarHeightDp: Int get() = theme.style.run { candidateViewHeight + commentHeight }

    private val keyboardSidePaddingPx: Int
        get() {
            val value = if (context.isLandscapeMode()) theme.style.keyboardPaddingLand else theme.style.keyboardPadding
            return dp(value)
        }

    private val keyboardBottomPaddingPx: Int
        get() {
            val value = if (context.isLandscapeMode()) theme.style.keyboardPaddingLandBottom else theme.style.keyboardPaddingBottom
            return dp(value)
        }

    private val navBarFrameHeight: Int
        get() {
            @SuppressLint("DiscouragedApi")
            val resId = resources.getIdentifier("navigation_bar_frame_height", "dimen", "android")
            return try {
                resources.getDimensionPixelSize(resId)
            } catch (_: Resources.NotFoundException) {
                dp(FALLBACK_NAVBAR_HEIGHT)
            }
        }

    init {
        keyboardBackground.imageDrawable = themeScope.drawable("keyboard_background")

        keyboardView = constraintLayout {
            isMotionEventSplittingEnabled = true
            add(
                keyboardBackground,
                lParams {
                    centerInParent()
                },
            )
            add(
                barAnimator,
                lParams(matchParent, dp(themedBarHeightDp)) {
                    topOfParent()
                    centerHorizontally()
                },
            )
            add(
                leftPaddingSpace,
                lParams {
                    below(barAnimator)
                    startOfParent()
                    bottomOfParent()
                },
            )
            add(
                rightPaddingSpace,
                lParams {
                    below(barAnimator)
                    endOfParent()
                    bottomOfParent()
                },
            )
            add(
                keyboardContainer,
                lParams(0, computeKeyboardHeightPx()) {
                    below(barAnimator)
                    above(bottomPaddingSpace)
                },
            )
            add(
                bottomPaddingSpace,
                lParams {
                    startToEndOf(leftPaddingSpace)
                    endToStartOf(rightPaddingSpace)
                    bottomOfParent()
                },
            )
        }

        updateKeyboardSize()
        showPage(Pages.DEFAULT)

        add(
            preeditUi.root,
            lParams(wrapContent, wrapContent) {
                above(keyboardView)
                startOfParent()
            },
        )
        add(
            keyboardView,
            lParams(matchParent, wrapContent) {
                centerHorizontally()
                bottomOfParent()
            },
        )
        add(
            popupRoot,
            lParams(matchParent, matchParent) {
                centerInParent()
            },
        )
    }

    fun toolbarOptionNames(): Set<String> = alwaysUi.toggleOptions() + "ai_rerank"

    fun applyPalette(colors: HostColors?, night: Boolean) {
        val mode = prefs.keyboard.colorMode.getValue()
        val keyBackground = prefs.keyboard.keyBackground.getValue()
        val dark = ThemeSelector.isDark(mode, night, colors)
        val scheme = BuiltinThemes.scheme(dark = dark, keyBackground = keyBackground)
        themeScope.updateScheme(scheme)
        keyHost.updateTheme(BuiltinThemes.of(dark = dark, keyBackground = keyBackground))

        keyboardBackground.imageDrawable = themeScope.drawable("keyboard_background")
        barAnimator.background = themeScope.decorDrawable(
            "candidate_background",
            "candidate_border_color",
            themedContext.dp(theme.style.candidateBorder),
            themedContext.dp(theme.style.candidateBorderRound),
        )
        keyPreview.refreshColors()
        alwaysUi.refreshColors()
        candidateUi.refreshColors()
        candidateSeparator.paint.color = themeScope.colors.candidateSeparatorColor
        candidateAdapter.notifyDataSetChanged()
        preeditUi.refreshColors()
        setupPreeditBackground(preeditUi.preedit)
        currentPageView?.repaint()
        onPalette(themeScope)
    }

    fun showPage(pageId: String) {
        if (currentPageView?.page?.id == pageId) return
        currentPageView?.let { keyboardContainer.removeView(it) }
        val pageView = pageCache.getOrPut(pageId) {
            KeyPageView(themedContext, Pages.get(pageId), keyHost)
        }
        (pageView.parent as? ViewGroup)?.removeView(pageView)
        keyboardContainer.addView(
            pageView,
            FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT),
        )
        currentPageView = pageView
        pageView.repaint()
    }

    fun repaintKeys() {
        currentPageView?.repaint()
    }

    fun applyVisual(showHints: Boolean, showSymbols: Boolean) {
        keyHost.updateVisual(showHints, showSymbols)
        currentPageView?.repaint()
    }

    fun applyComposition(composition: Composition) {
        val proto = CompositionProto(
            length = composition.text.length,
            cursorPos = composition.cursor,
            selStart = composition.selStart,
            selEnd = composition.selEnd,
            preedit = composition.text.ifEmpty { null },
        )
        preeditUi.update(proto)
        preeditUi.root.visibility = if (preeditUi.visible) View.VISIBLE else View.INVISIBLE
        if (composition.text.isNotEmpty()) {
            if (isAttachedToWindow && windowToken != null) {
                runCatching { touchEventReceiverWindow.show() }
            }
        } else {
            runCatching { touchEventReceiverWindow.dismiss() }
        }
    }

    fun applyCandidates(items: List<Candidate>, highlighted: Int, total: Int) {
        val protos = Array(items.size) { i ->
            val item = items[i]
            CandidateProto(text = item.text, comment = item.comment ?: "", label = "")
        }
        val maxSpanCount = if (context.resources.configuration.orientation == Configuration.ORIENTATION_PORTRAIT) {
            prefs.keyboard.maxSpanCount.getValue()
        } else {
            prefs.keyboard.maxSpanCountLandscape.getValue()
        }
        val fillStyle = prefs.keyboard.horizontalCandidateMode.getValue()
        when (fillStyle) {
            CompactCandidateMode.NEVER_FILL -> {
                layoutMinWidth = 0
                layoutFlexGrow = 0f
                secondLayoutPassNeeded = false
            }
            CompactCandidateMode.AUTO_FILL -> {
                layoutMinWidth = if (maxSpanCount > 0) {
                    candidateRecyclerView.width / maxSpanCount - candidateSeparator.intrinsicWidth
                } else {
                    0
                }
                layoutFlexGrow = if (protos.size < maxSpanCount) 0f else 1f
                secondLayoutPassNeeded = protos.size < maxSpanCount
                secondLayoutPassDone = false
            }
            CompactCandidateMode.ALWAYS_FILL -> {
                layoutMinWidth = 0
                layoutFlexGrow = 1f
                secondLayoutPassNeeded = false
            }
        }
        candidateAdapter.updateLayoutParams(layoutMinWidth, layoutFlexGrow)
        candidateAdapter.updateCandidates(protos, total, highlighted)
        if (protos.isEmpty()) {
            updateUnrollVisibility(0)
            barAnimator.displayedChild = BAR_INDEX_TOOLBAR
        } else {
            barAnimator.displayedChild = BAR_INDEX_CANDIDATES
        }
    }

    fun applyOptions(options: Map<String, Boolean>) {
        for ((option, enabled) in options) {
            alwaysUi.updateButtonsStyle(option, enabled)
        }
    }

    fun dismissPreviews() {
        keyPreview.dismissAll()
    }

    fun onLayoutPreferenceChanged(key: String) {
        when (key) {
            PREF_KEYBOARD_HEIGHT -> {
                keyboardContainer.updateLayoutParams {
                    height = computeKeyboardHeightPx()
                }
            }
            PREF_KEY_VERTICAL_GAP -> {
                keyHost.refreshMetrics()
                val activeId = currentPageView?.page?.id ?: Pages.DEFAULT
                currentPageView?.let { keyboardContainer.removeView(it) }
                currentPageView = null
                pageCache.clear()
                showPage(activeId)
            }
            PREF_HIDE_INPUT_BAR -> {
                barAnimator.visibility = if (prefs.keyboard.hideInputBar.getValue()) View.GONE else View.VISIBLE
            }
            PREF_IGNORE_SYSTEM_GESTURE_INSETS -> {
                requestApplyInsets()
            }
        }
    }

    fun updateKeyboardSize() {
        keyboardContainer.updateLayoutParams {
            height = computeKeyboardHeightPx()
        }
        bottomPaddingSpace.updateLayoutParams {
            height = keyboardBottomPaddingPx
        }
        val sidePadding = keyboardSidePaddingPx
        val unset = LayoutParams.UNSET
        if (sidePadding == 0) {
            leftPaddingSpace.visibility = View.GONE
            rightPaddingSpace.visibility = View.GONE
            keyboardContainer.updateLayoutParams<LayoutParams> {
                startToEnd = unset
                endToStart = unset
                startOfParent()
                endOfParent()
            }
        } else {
            leftPaddingSpace.visibility = View.VISIBLE
            rightPaddingSpace.visibility = View.VISIBLE
            leftPaddingSpace.updateLayoutParams { width = sidePadding }
            rightPaddingSpace.updateLayoutParams { width = sidePadding }
            keyboardContainer.updateLayoutParams<LayoutParams> {
                startToStart = unset
                endToEnd = unset
                startToEndOf(leftPaddingSpace)
                endToStartOf(rightPaddingSpace)
            }
        }
        preeditUi.root.setPadding(sidePadding, 0, sidePadding, 0)
        barAnimator.setPadding(sidePadding, 0, sidePadding, 0)
    }

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        requestApplyInsets()
    }

    override fun onDetachedFromWindow() {
        keyPreview.dismissAll()
        runCatching { touchEventReceiverWindow.dismiss() }
        super.onDetachedFromWindow()
    }

    override fun onApplyWindowInsets(insets: WindowInsets): WindowInsets {
        bottomPaddingSpace.updateLayoutParams<LayoutParams> {
            bottomMargin = getNavBarBottomInset(insets)
        }
        return insets
    }

    private fun computeKeyboardHeightPx(): Int {
        val style = theme.style
        val heightDp = if (context.isLandscapeMode() && style.keyboardHeightLand > 0) {
            style.keyboardHeightLand
        } else {
            prefs.keyboard.keyboardHeight.getValue()
        }
        return dp(heightDp)
    }

    private fun getNavBarBottomInset(windowInsets: WindowInsets): Int {
        if (ThemeManager.prefs.navbarBackground.getValue() != ThemePrefs.NavbarBackground.FULL) {
            return 0
        }
        val insets = WindowInsetsCompat.toWindowInsetsCompat(windowInsets)
        val navBars = WindowInsetsCompat.Type.navigationBars()
        val gestures = WindowInsetsCompat.Type.systemGestures() or
            WindowInsetsCompat.Type.mandatorySystemGestures()
        return if (prefs.advanced.ignoreSystemGestureInsets.getValue()) {
            val gesturesBottom = insets.getInsets(gestures).bottom
            val navBarsBottom = insets.getInsets(navBars).bottom
            if (gesturesBottom > 0) 0 else navBarsBottom
        } else {
            val insetsBottom = insets.getInsets(navBars or gestures).bottom
            if (insetsBottom > 0) max(insetsBottom, navBarFrameHeight) else insetsBottom
        }
    }

    private fun updateUnrollVisibility(displayedCount: Int) {
        val total = candidateAdapter.total
        val hasMore = total > displayedCount && displayedCount > 0
        candidateUi.unrollButton.visibility = if (hasMore) View.VISIBLE else View.INVISIBLE
    }

    private fun setupPreeditBackground(view: View) {
        val startRadius = view.dp(theme.preedit.topStartRadius)
        val endRadius = view.dp(theme.preedit.topEndRadius)
        val radii = if (view.layoutDirection == View.LAYOUT_DIRECTION_LTR) {
            floatArrayOf(startRadius, startRadius, endRadius, endRadius, 0f, 0f, 0f, 0f)
        } else {
            floatArrayOf(endRadius, endRadius, startRadius, startRadius, 0f, 0f, 0f, 0f)
        }
        view.background = GradientDrawable().apply {
            setColor(themeScope.colors.textBackColor)
            shape = GradientDrawable.RECTANGLE
            cornerRadii = radii
        }
        view.clipToOutline = true
        view.outlineProvider = ViewOutlineProvider.BACKGROUND
    }

    companion object {
        const val BAR_INDEX_TOOLBAR = 0
        const val BAR_INDEX_CANDIDATES = 1
        private const val FALLBACK_NAVBAR_HEIGHT = 16
        const val PREF_KEYBOARD_HEIGHT = "keyboard_height"
        const val PREF_KEY_VERTICAL_GAP = "key_vertical_gap"
        const val PREF_HIDE_INPUT_BAR = "hide_input_bar"
        const val PREF_IGNORE_SYSTEM_GESTURE_INSETS = "ignore_system_gesture_insets"
    }
}
