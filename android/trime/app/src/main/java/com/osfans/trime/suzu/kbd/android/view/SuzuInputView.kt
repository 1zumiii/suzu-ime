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
import android.util.Size
import android.view.View
import android.view.ViewGroup
import android.view.Gravity
import android.view.ViewOutlineProvider
import android.view.WindowInsets
import android.view.inputmethod.InlineSuggestion
import android.view.inputmethod.InlineSuggestionsResponse
import android.widget.FrameLayout
import android.content.res.ColorStateList
import android.graphics.Color
import android.widget.ProgressBar
import android.widget.ImageView
import android.widget.ViewAnimator
import android.widget.inline.InlineContentView
import androidx.annotation.RequiresApi
import androidx.constraintlayout.widget.ConstraintLayout
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.updateLayoutParams
import androidx.recyclerview.widget.RecyclerView
import androidx.transition.Slide
import androidx.transition.TransitionManager
import androidx.transition.TransitionSet
import com.google.android.flexbox.FlexboxLayoutManager
import com.osfans.trime.R
import com.osfans.trime.core.CandidateProto
import com.osfans.trime.core.CompositionProto
import com.osfans.trime.data.db.ClipboardHelper
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.theme.BuiltinTheme
import com.osfans.trime.data.theme.Theme
import com.osfans.trime.data.theme.ThemeManager
import com.osfans.trime.data.theme.ThemePrefs
import com.osfans.trime.data.theme.ThemeScope
import com.osfans.trime.ime.bar.ui.AlwaysUi
import com.osfans.trime.ime.bar.ui.CandidateUi
import com.osfans.trime.ime.bar.ui.TabUi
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
import com.osfans.trime.suzu.FixChoicesUi
import com.osfans.trime.suzu.SuzuFix
import com.osfans.trime.suzu.kbd.BuiltinThemes
import com.osfans.trime.suzu.kbd.Candidate
import com.osfans.trime.suzu.kbd.Composition
import com.osfans.trime.suzu.kbd.HostColors
import com.osfans.trime.suzu.kbd.KeyboardActions
import com.osfans.trime.suzu.kbd.Panel
import com.osfans.trime.suzu.kbd.ThemeSelector
import com.osfans.trime.suzu.kbd.android.view.panel.ClipboardPanel
import com.osfans.trime.suzu.kbd.android.view.panel.EditorPanel
import com.osfans.trime.suzu.kbd.android.view.panel.KeyboardPanel
import com.osfans.trime.suzu.kbd.android.view.panel.PanelHost
import com.osfans.trime.suzu.kbd.android.view.panel.SegmentsPanel
import com.osfans.trime.suzu.kbd.android.view.panel.SwitchPanel
import com.osfans.trime.suzu.kbd.android.view.panel.SymbolPanel
import com.osfans.trime.suzu.kbd.android.view.panel.UnrolledCandidatesPanel
import com.osfans.trime.ui.main.ClipEditActivity
import com.osfans.trime.util.AppUtils
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.suspendCancellableCoroutine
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
import java.util.concurrent.Executor
import kotlin.coroutines.resume
import kotlin.math.max

@SuppressLint("ViewConstructor")
class SuzuInputView(
    context: Context,
    private val actions: () -> KeyboardActions,
    private val prefs: AppPrefs,
    private val scope: CoroutineScope,
    private val keyStateProvider: () -> KeyState,
    private val preeditProvider: () -> String,
    private val panelHost: PanelHost,
    private val rawInputProvider: () -> String = { "" },
    private val onPalette: (ThemeScope) -> Unit = {},
    private val editorPackage: () -> String = { "" },
) : ConstraintLayout(context) {
    val themedContext = context.withTheme(android.R.style.Theme_DeviceDefault_Settings)

    private var darkPalette = run {
        val initialDark = (context.resources.configuration.uiMode and Configuration.UI_MODE_NIGHT_MASK) ==
            Configuration.UI_MODE_NIGHT_YES
        ThemeSelector.isDark(prefs.keyboard.colorMode.getValue(), initialDark, null)
    }

    val themeScope = ThemeScope(BuiltinTheme.theme).apply {
        updateScheme(BuiltinThemes.scheme(dark = darkPalette, keyBackground = prefs.keyboard.keyBackground.getValue()))
    }

    private var hasInputCandidates = false
    private var hasFixChoices = false
    private var hasFixSuggestion = false
    private var hasClipboardSuggestion = false
    private var hasInlineSuggestions = false
    private var clipboardTimeoutJob: Job? = null
    private var inlineSuggestionsJob: Job? = null

    private val clipboardListener = ClipboardHelper.OnClipboardUpdateListener { bean ->
        scope.launch {
            if (!isAttachedToWindow || !prefs.clipboard.clipboardSuggestion.getValue()) return@launch
            val text = bean.text
            if (text.isNullOrEmpty()) {
                dismissClipboardSuggestion()
            } else {
                alwaysUi.clipboardUi.text.text = text.take(CLIPBOARD_PREVIEW_LENGTH)
                hasClipboardSuggestion = true
                startClipboardTimeout()
                updateToolbar()
            }
        }
    }

    private val fixSuggestionListener: (SuzuFix.Suggestion?) -> Unit = { suggestion ->
        hasFixSuggestion = suggestion != null
        if (suggestion != null) {
            alwaysUi.fixUi.text.text = "${suggestion.pick.word} → ${suggestion.best}"
        }
        updateToolbar()
    }

    private val fixChoicesListener: (SuzuFix.Choices?) -> Unit = { choices ->
        hasFixChoices = !choices?.options.isNullOrEmpty()
        if (choices != null) fixChoicesUi.show(choices.options)
        updateBar()
    }

    private val theme: Theme get() = themeScope.theme

    private val popupRoot: FrameLayout = themedContext.frameLayout {
        layoutDirection = View.LAYOUT_DIRECTION_LTR
        isClickable = false
        isFocusable = false
    }

    private val deployProgress = ProgressBar(themedContext, null, android.R.attr.progressBarStyleHorizontal).apply {
        isIndeterminate = true
    }

    /** 重新部署期间盖住顶栏和按键区，拦下所有触摸 */
    private val deployOverlay = FrameLayout(themedContext).apply {
        visibility = View.GONE
        isClickable = true
        isFocusable = false
        setBackgroundColor(Color.argb(0x99, 0x80, 0x80, 0x80))
        addView(deployProgress, FrameLayout.LayoutParams(dp(180), FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.CENTER))
    }

    fun setDeploying(deploying: Boolean) {
        if (deploying) {
            deployProgress.indeterminateTintList = ColorStateList.valueOf(themeScope.colors.keyTextColor)
            dismissCandidateActionMenu()
        }
        deployOverlay.visibility = if (deploying) View.VISIBLE else View.GONE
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
    private val boardFrame = FrameLayout(themedContext).apply {
        addView(keyboardContainer, FrameLayout.LayoutParams(matchParent, matchParent))
    }
    private var activePanel: KeyboardPanel? = null
    private var shownPanel: Panel = Panel.None
    private var symbolPanel: SymbolPanel? = null
    private var panelChange = 0
    private var compactCandidateCount = 0
    private var isLastCandidatePage = true
    private var currentOptions = emptyMap<String, Boolean>()
    internal val currentPanelView: View? get() = activePanel?.view
    private val pageCache = HashMap<String, KeyPageView>()
    var currentPageView: KeyPageView? = null
        private set

    // 候选栏部件（参见 c4acfb7 的 CompactCandidateDelegate.kt:81）
    private var layoutMinWidth = 0
    private var layoutFlexGrow = 0f
    private var secondLayoutPassNeeded = false
    private var secondLayoutPassDone = false

    private val candidateActionMenu = CandidateActionMenu(
        context,
        deleteCandidate = { index -> actions().deleteCandidate(index) },
        candidateAction = { index, action -> actions().candidateAction(index, action) },
        rawInput = rawInputProvider,
    )

    val candidateAdapter = CompactCandidateViewAdapter(themeScope).apply {
        setOnItemClickListener { _, _, position ->
            actions().selectCandidate(position)
        }
        setOnItemLongClickListener { _, anchor, position ->
            val item = items.getOrNull(position) ?: return@setOnItemLongClickListener false
            candidateActionMenu.show(position, item.text, item.comment.orEmpty(), anchor, darkPalette)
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
                if (cnt >= candidateAdapter.itemCount) {
                    secondLayoutPassNeeded = false
                } else if (!secondLayoutPassDone) {
                    secondLayoutPassDone = true
                    for (i in 0 until cnt) {
                        getChildAt(i)?.updateLayoutParams<LayoutParams> {
                            flexGrow = 1f
                        }
                    }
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
            if (shownPanel == Panel.Candidates) actions().closePanel() else actions().showPanel(Panel.Candidates)
        }
    }

    val alwaysUi = AlwaysUi(themedContext, themeScope) { command ->
        actions().onKey(command)
    }.apply {
        hideKeyboardButton.setOnClickListener { actions().onKey(KeyCommand.Hide) }
        onSetAiEnabled = { enabled -> actions().setAiRerankEnabled(enabled) }
        clipboardUi.suggestionView.setOnClickListener {
            ClipboardHelper.lastBean?.text?.let { actions().commitText(it) }
            dismissClipboardSuggestion()
        }
        clipboardUi.suggestionView.setOnLongClickListener {
            ClipboardHelper.lastBean?.let { AppUtils.launchClipEdit(themedContext, it.id, ClipEditActivity.FROM_CLIPBOARD) }
            true
        }
        clipboardUi.dismiss.setOnClickListener { dismissClipboardSuggestion() }
        fixUi.suggestionView.setOnClickListener {
            SuzuFix.accept { n, text -> actions().replaceBeforeCursor(n, text) }
        }
        fixUi.dismiss.setOnClickListener { SuzuFix.dismiss() }
    }

    private val fixChoicesUi = FixChoicesUi(themedContext, themeScope).apply {
        onChoose = { i -> SuzuFix.choose(i) { before, after, text -> actions().replaceAroundCursor(before, after, text) } }
        dismiss.setOnClickListener { SuzuFix.dismiss() }
    }

    private val tabUi = TabUi(themedContext, themeScope)
    private val emptyPanelBar = View(themedContext)

    val barAnimator = ViewAnimator(themedContext).apply {
        add(alwaysUi.root, lParams(matchParent, matchParent))
        add(candidateUi.root, lParams(matchParent, matchParent))
        add(tabUi.root, lParams(matchParent, matchParent))
        add(fixChoicesUi.root, lParams(matchParent, matchParent))
        visibility = if (prefs.keyboard.hideInputBar.getValue()) View.GONE else View.VISIBLE
        background = themeScope.decorDrawable(
            "candidate_background",
            "candidate_border_color",
            themedContext.dp(theme.style.candidateBorder),
            themedContext.dp(theme.style.candidateBorderRound),
        )
    }

    // 预编辑栏部件（参见 c4acfb7 的 PreeditDelegate.kt:76）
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
    private var currentPreedit: CompositionProto? = null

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
                boardFrame,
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
            add(
                deployOverlay,
                lParams(0, 0) {
                    topOfParent()
                    bottomOfParent()
                    startOfParent()
                    endOfParent()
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
        if (dark != darkPalette) {
            darkPalette = dark
            dismissCandidateActionMenu()
        }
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
        fixChoicesUi.refreshColors()
        candidateUi.refreshColors()
        tabUi.refreshColors()
        activePanel?.refreshColors()
        symbolPanel?.takeIf { it !== activePanel }?.refreshColors()
        (activePanel as? SwitchPanel)?.refreshPreferences()
        candidateSeparator.paint.color = themeScope.colors.candidateSeparatorColor
        candidateAdapter.notifyDataSetChanged()
        preeditUi.refreshColors()
        currentPreedit?.let(preeditUi::update)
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
        activePanel?.applyKeys(keyStateProvider())
    }

    fun applyVisual(showHints: Boolean, showSymbols: Boolean) {
        keyHost.updateVisual(showHints, showSymbols)
        currentPageView?.repaint()
        (activePanel as? SwitchPanel)?.refreshPreferences()
    }

    internal fun showPanel(panel: Panel, animate: Boolean = true) {
        if (panel == shownPanel) return
        val previous = activePanel
        shownPanel = panel
        if (panel is Panel.Symbols && previous is SymbolPanel) {
            previous.show(panel.group)
            return
        }
        if (panel is Panel.Clipboard && previous is ClipboardPanel) {
            previous.showTab(panel.tab)
            return
        }
        dismissPreviews()
        dismissCandidateActionMenu()
        val next = when (panel) {
            Panel.None -> null
            is Panel.Symbols -> (symbolPanel ?: SymbolPanel(themedContext, themeScope, actions).also { symbolPanel = it }).apply {
                show(panel.group)
            }
            is Panel.Clipboard -> ClipboardPanel(themedContext, themeScope, actions, panelHost, panel.tab)
            is Panel.Segments -> SegmentsPanel(themedContext, themeScope, actions, panelHost, panel.text)
            Panel.Switches -> SwitchPanel(themedContext, themeScope, panelHost, actions, keyStateProvider(), currentOptions, editorPackage)
            Panel.Editor -> EditorPanel(themedContext, themeScope, actions)
            Panel.Candidates -> UnrolledCandidatesPanel(themedContext, themeScope, panelHost.scope, actions) { index, text, comment, anchor ->
                candidateActionMenu.show(index, text, comment, anchor, darkPalette)
            }
        }
        val version = ++panelChange
        val canAnimate = animate && boardFrame.isLaidOut && isAttachedToWindow
        TransitionManager.endTransitions(boardFrame)
        if (canAnimate && (previous?.animated == true || next?.animated == true)) {
            val transition = TransitionSet().apply {
                duration = PANEL_TRANSITION_MS
                if (previous?.animated == true) addTransition(Slide(Gravity.TOP).addTarget(previous.view))
                if (next?.animated == true) addTransition(Slide(Gravity.TOP).addTarget(next.view))
            }
            TransitionManager.beginDelayedTransition(boardFrame, transition)
        }
        tabUi.removeExternal()
        tabUi.setTitle("")
        tabUi.setBackButtonOnClickListener {}
        previous?.onClose()
        previous?.let { boardFrame.removeView(it.view) }
        activePanel = next
        val deferKeyboard = canAnimate && previous?.animated == true && next == null
        keyboardContainer.visibility = if (next == null && !deferKeyboard) View.VISIBLE else View.INVISIBLE
        if (deferKeyboard) {
            boardFrame.postDelayed({
                if (version == panelChange) keyboardContainer.visibility = View.VISIBLE
            }, PANEL_TRANSITION_MS)
        }
        if (next != null) {
            boardFrame.addView(next.view, FrameLayout.LayoutParams(matchParent, matchParent))
            if (panel != Panel.Candidates) {
                tabUi.setTitle(next.title)
                tabUi.setBackButtonOnClickListener { actions().closePanel() }
                tabUi.addExternal(next.barView ?: emptyPanelBar, next.showTitle)
            }
            next.applyKeys(keyStateProvider())
            next.onOpen()
        }
        updateUnrollVisibility(compactCandidateCount)
        updateBar()
    }

    fun applyComposition(composition: Composition) {
        val proto = CompositionProto(
            length = composition.text.length,
            cursorPos = composition.cursor,
            selStart = composition.selStart,
            selEnd = composition.selEnd,
            preedit = composition.text.ifEmpty { null },
        )
        currentPreedit = proto.takeIf { it.length > 0 }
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

    fun applyCandidates(items: List<Candidate>, highlighted: Int, total: Int, isLastPage: Boolean = true) {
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
        val contentChanged = candidateAdapter.items != protos.toList()
        isLastCandidatePage = isLastPage
        candidateAdapter.updateCandidates(protos, total, highlighted)
        hasInputCandidates = protos.isNotEmpty()
        if (!hasInputCandidates) updateUnrollVisibility(0)
        if (hasInputCandidates && contentChanged) refreshUnrolledCandidates(candidatesChanged = true)
        updateBar()
    }

    private fun updateBar() {
        val child = when {
            shownPanel != Panel.None && shownPanel != Panel.Candidates -> BAR_INDEX_TABS
            hasInputCandidates -> BAR_INDEX_CANDIDATES
            hasFixChoices -> BAR_INDEX_FIX_CHOICES
            else -> BAR_INDEX_TOOLBAR
        }
        if (child != barAnimator.displayedChild) barAnimator.displayedChild = child
    }

    private fun updateToolbar() {
        val state = when {
            hasFixSuggestion -> AlwaysUi.State.FixSuggestion
            hasClipboardSuggestion -> AlwaysUi.State.Clipboard
            hasInlineSuggestions -> AlwaysUi.State.InlineSuggestion
            else -> AlwaysUi.State.Toolbar
        }
        if (state != alwaysUi.currentState) alwaysUi.updateState(state)
    }

    private fun startClipboardTimeout() {
        clipboardTimeoutJob?.cancel()
        val timeout = prefs.clipboard.clipboardSuggestionTimeout.getValue() * 1000L
        clipboardTimeoutJob = if (timeout >= 0L) {
            scope.launch {
                delay(timeout)
                hasClipboardSuggestion = false
                updateToolbar()
            }
        } else {
            null
        }
    }

    private fun dismissClipboardSuggestion() {
        clipboardTimeoutJob?.cancel()
        clipboardTimeoutJob = null
        hasClipboardSuggestion = false
        updateToolbar()
    }

    /**
     * 切换输入框时系统先结束旧输入框（会调 [scheduleClearInlineSuggestions]），再发新建议。
     * 旧建议先留着，新卡片填充好后原地替换，顶栏不经过工具栏状态，避免闪一下。
     */
    @RequiresApi(Build.VERSION_CODES.R)
    fun handleInlineSuggestions(response: InlineSuggestionsResponse): Boolean {
        // 固定项通常是服务商的应用图标，和列表里的“打开 xxx”重复，不显示
        val scrollable = response.inlineSuggestions.filterNot { it.info.isPinned }
        if (scrollable.isEmpty()) {
            scheduleClearInlineSuggestions()
            return true
        }
        inlineSuggestionsJob?.cancel()
        inlineSuggestionsJob = scope.launch {
            val views = scrollable.map { suggestion ->
                async { inflateInlineContentView(suggestion) }
            }.awaitAll().filterNotNull()
            if (views.isEmpty()) {
                clearInlineSuggestions()
                return@launch
            }
            alwaysUi.inlineSuggestionsUi.setScrollableViews(views)
            hasInlineSuggestions = true
            updateToolbar()
        }
        return true
    }

    /** 稍后清空建议；期间收到新建议就取消，用于切换输入框时不闪 */
    fun scheduleClearInlineSuggestions() {
        inlineSuggestionsJob?.cancel()
        if (!hasInlineSuggestions) return
        inlineSuggestionsJob = scope.launch {
            delay(INLINE_CLEAR_DELAY_MS)
            clearInlineSuggestions()
        }
    }

    @RequiresApi(Build.VERSION_CODES.R)
    private suspend fun inflateInlineContentView(suggestion: InlineSuggestion): InlineContentView? =
        suspendCancellableCoroutine { continuation ->
            val size = Size(ViewGroup.LayoutParams.WRAP_CONTENT, dp(themedBarHeightDp))
            suggestion.inflate(themedContext, size, Executor { it.run() }) { view -> continuation.resume(view) }
        }

    fun clearInlineSuggestions() {
        inlineSuggestionsJob?.cancel()
        inlineSuggestionsJob = null
        hasInlineSuggestions = false
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            alwaysUi.inlineSuggestionsUi.clear()
        }
        updateToolbar()
    }

    fun applyOptions(options: Map<String, Boolean>) {
        currentOptions = options
        for ((option, enabled) in options) {
            alwaysUi.updateButtonsStyle(option, enabled)
        }
        (activePanel as? SwitchPanel)?.applyOptions(options)
    }

    fun dismissPreviews() {
        keyPreview.dismissAll()
    }

    fun dismissCandidateActionMenu() = candidateActionMenu.dismiss()

    private var lastIgnoreGestureInsets = prefs.advanced.ignoreSystemGestureInsets.getValue()

    fun syncLayoutPreferences() {
        val targetHeight = computeKeyboardHeightPx()
        if (boardFrame.layoutParams?.height != targetHeight) {
            boardFrame.updateLayoutParams { height = targetHeight }
        }
        val targetGapPx = dp(prefs.keyboard.keyVerticalGap.getValue())
        if (keyHost.metrics.verticalGapPx != targetGapPx) {
            onLayoutPreferenceChanged(PREF_KEY_VERTICAL_GAP)
        }
        val targetBarVis = if (prefs.keyboard.hideInputBar.getValue()) View.GONE else View.VISIBLE
        if (barAnimator.visibility != targetBarVis) {
            barAnimator.visibility = targetBarVis
        }
        val ignoreGesture = prefs.advanced.ignoreSystemGestureInsets.getValue()
        if (lastIgnoreGestureInsets != ignoreGesture) {
            lastIgnoreGestureInsets = ignoreGesture
            requestApplyInsets()
        }
    }

    fun onLayoutPreferenceChanged(key: String) {
        when (key) {
            PREF_KEYBOARD_HEIGHT -> {
                boardFrame.updateLayoutParams {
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
                lastIgnoreGestureInsets = prefs.advanced.ignoreSystemGestureInsets.getValue()
                requestApplyInsets()
            }
        }
    }

    fun updateKeyboardSize() {
        boardFrame.updateLayoutParams {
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
            boardFrame.updateLayoutParams<LayoutParams> {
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
            boardFrame.updateLayoutParams<LayoutParams> {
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
        ClipboardHelper.addOnUpdateListener(clipboardListener)
        SuzuFix.listener = fixSuggestionListener
        SuzuFix.choicesListener = fixChoicesListener
        fixSuggestionListener(SuzuFix.current)
        fixChoicesListener(SuzuFix.choices)
        requestApplyInsets()
    }

    override fun onDetachedFromWindow() {
        showPanel(Panel.None, animate = false)
        dismissCandidateActionMenu()
        ClipboardHelper.removeOnUpdateListener(clipboardListener)
        if (SuzuFix.listener === fixSuggestionListener) SuzuFix.listener = null
        if (SuzuFix.choicesListener === fixChoicesListener) SuzuFix.choicesListener = null
        dismissClipboardSuggestion()
        clearInlineSuggestions()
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
        compactCandidateCount = displayedCount
        val total = candidateAdapter.total
        val hasMore = displayedCount > 0 && if (total >= 0) {
            total > displayedCount
        } else {
            candidateAdapter.itemCount > displayedCount || !isLastCandidatePage
        }
        val expanded = shownPanel == Panel.Candidates && hasInputCandidates
        candidateUi.unrollButton.setIcon(if (expanded) R.drawable.ic_baseline_expand_less_24 else R.drawable.ic_baseline_expand_more_24)
        candidateUi.unrollButton.visibility = if (expanded || hasMore) View.VISIBLE else View.INVISIBLE
        refreshUnrolledCandidates()
    }

    private fun refreshUnrolledCandidates(candidatesChanged: Boolean = false) {
        (activePanel as? UnrolledCandidatesPanel)?.refresh(
            compactCandidateCount, candidateAdapter.total, candidateAdapter.highlightedIdx, candidatesChanged,
        )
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
        private const val INLINE_CLEAR_DELAY_MS = 300L
        const val BAR_INDEX_TOOLBAR = 0
        const val BAR_INDEX_CANDIDATES = 1
        private const val BAR_INDEX_TABS = 2
        private const val PANEL_TRANSITION_MS = 60L
        private const val BAR_INDEX_FIX_CHOICES = 3
        private const val CLIPBOARD_PREVIEW_LENGTH = 42
        private const val FALLBACK_NAVBAR_HEIGHT = 16
        const val PREF_KEYBOARD_HEIGHT = "keyboard_height"
        const val PREF_KEY_VERTICAL_GAP = "key_vertical_gap"
        const val PREF_HIDE_INPUT_BAR = "hide_input_bar"
        const val PREF_IGNORE_SYSTEM_GESTURE_INSETS = "ignore_system_gesture_insets"
    }
}
