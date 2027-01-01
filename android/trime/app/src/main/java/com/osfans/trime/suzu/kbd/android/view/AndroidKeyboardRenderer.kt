// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd.android.view

import android.inputmethodservice.InputMethodService
import androidx.lifecycle.LifecycleOwner
import androidx.lifecycle.lifecycleScope
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.theme.ThemeScope
import com.osfans.trime.ime.keyboard.KeyState
import com.osfans.trime.suzu.kbd.Effect
import com.osfans.trime.suzu.kbd.EffectLog
import com.osfans.trime.suzu.kbd.KeyboardActions
import com.osfans.trime.suzu.kbd.KeyboardRenderer
import com.osfans.trime.suzu.kbd.Panel
import com.osfans.trime.suzu.kbd.RenderUpdate
import com.osfans.trime.suzu.kbd.android.view.panel.PanelHost
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob

class AndroidKeyboardRenderer(
    private val service: InputMethodService,
    private val actions: () -> KeyboardActions,
    private val prefs: AppPrefs,
    private val effects: EffectLog,
    private val onPalette: (ThemeScope) -> Unit,
    private val panelHost: PanelHost,
    private val keyStateProvider: () -> KeyState = { KeyState(false, false, false, "") },
    private val preeditProvider: () -> String = { "" },
    private val rawInputProvider: () -> String = { "" },
    private val onReadOptions: (Set<String>) -> Unit = {},
    private val onAttachPrefs: () -> Unit = {},
    private val onDetachPrefs: () -> Unit = {},
    private val scope: CoroutineScope =
        (service as? LifecycleOwner)?.lifecycleScope ?: CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate),
) : KeyboardRenderer {
    private var panel: Panel = Panel.None
    var inputView: SuzuInputView? = null
        private set

    override fun create() {
        if (inputView != null) return
        effects.record(Effect.VIEW_CREATE, "SuzuInputView")
        val view = SuzuInputView(
            context = service,
            editorPackage = { service.currentInputEditorInfo?.packageName.orEmpty() },
            actions = actions,
            prefs = prefs,
            scope = scope,
            keyStateProvider = keyStateProvider,
            preeditProvider = preeditProvider,
            panelHost = panelHost,
            onPalette = onPalette,
            rawInputProvider = rawInputProvider,
        )
        inputView = view
        service.setInputView(view)
    }

    override fun attach() {
        effects.record(Effect.VIEW_ATTACH, "attach")
        onAttachPrefs()
        inputView?.let {
            it.syncLayoutPreferences()
            it.showPanel(panel, animate = false)
            onReadOptions(it.toolbarOptionNames())
        }
    }

    override fun detach() {
        effects.record(Effect.VIEW_DETACH, "detach")
        inputView?.dismissPreviews()
        inputView?.showPanel(Panel.None, animate = false)
        inputView?.dismissCandidateActionMenu()
        inputView?.voiceBar?.close()
        // 切换输入框时也会走到这里，延迟清空，新建议到了就直接替换
        inputView?.scheduleClearInlineSuggestions()
        onDetachPrefs()
    }

    override fun apply(update: RenderUpdate) {
        if (update is RenderUpdate.PanelChanged) panel = update.panel
        val view = inputView ?: return
        when (update) {
            is RenderUpdate.Palette -> {
                effects.record(Effect.PALETTE_APPLY, "night=${update.night}")
                view.applyPalette(update.colors, update.night)
            }
            is RenderUpdate.Page -> {
                effects.record(Effect.PAGE_APPLY, "pageId=${update.pageId}")
                view.showPage(update.pageId)
            }
            is RenderUpdate.Keys -> {
                effects.record(Effect.KEYS_REDRAW, "state=${update.state}")
                view.repaintKeys()
            }
            RenderUpdate.Roots -> view.repaintKeys()
            is RenderUpdate.PanelChanged -> view.showPanel(update.panel)
            is RenderUpdate.Visual -> {
                effects.record(Effect.VISUAL_APPLY, "hints=${update.showHints},symbols=${update.showSymbols}")
                view.applyVisual(update.showHints, update.showSymbols)
            }
            is RenderUpdate.Preedit -> Unit
            is RenderUpdate.Composition -> {
                effects.record(Effect.COMPOSITION_APPLY, "len=${update.composition.text.length}")
                view.applyComposition(update.composition)
            }
            is RenderUpdate.Candidates -> {
                view.applyCandidates(update.items, update.total, update.isLastPage)
            }
            is RenderUpdate.Options -> {
                effects.record(Effect.OPTIONS_APPLY, "count=${update.options.size}")
                view.applyOptions(update.options)
            }
        }
    }

    fun onLayoutPreferenceChanged(key: String) {
        inputView?.onLayoutPreferenceChanged(key)
    }
}
