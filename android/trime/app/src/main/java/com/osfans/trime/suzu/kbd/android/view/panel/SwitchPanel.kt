// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-2.0-or-later

package com.osfans.trime.suzu.kbd.android.view.panel

import android.content.Context
import android.content.Intent
import android.view.Gravity
import android.view.View
import android.widget.FrameLayout
import android.widget.PopupMenu
import androidx.recyclerview.widget.GridLayoutManager
import androidx.recyclerview.widget.RecyclerView
import com.osfans.trime.R
import com.osfans.trime.core.RimeSchema
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.theme.ThemeScope
import com.osfans.trime.ime.bar.ui.ToolButton
import com.osfans.trime.ime.keyboard.KeyCommand
import com.osfans.trime.ime.keyboard.KeyState
import com.osfans.trime.ime.keyboard.SymbolGroup
import com.osfans.trime.ime.switches.SwitchOptionAdapter
import com.osfans.trime.ime.switches.SwitchOptionEntry
import com.osfans.trime.ime.switches.SwitchOptionEntry.Static
import com.osfans.trime.suzu.ModuleStatusActivity
import com.osfans.trime.suzu.SuzuFeatures
import com.osfans.trime.suzu.kbd.KeyboardActions
import com.osfans.trime.suzu.kbd.SchemaSwitch
import com.osfans.trime.suzu.kbd.switchEntryLabel
import com.osfans.trime.util.AppUtils
import splitties.dimensions.dp

internal class SwitchPanel(
    private val context: Context,
    private val themeScope: ThemeScope,
    private val host: PanelHost,
    private val actions: () -> KeyboardActions,
    state: KeyState,
    options: Map<String, Boolean>,
) : KeyboardPanel {
    override val title = "菜单"
    private val prefs = AppPrefs.defaultInstance().keyboard
    private var keys = state
    private var values = options
    private var switches = emptyList<SchemaSwitch>()
    private var popup: PopupMenu? = null
    private var open = false
    private var loadVersion = 0

    private val adapter = object : SwitchOptionAdapter() {
        override val scope = themeScope

        override fun onItemClick(view: View, entry: SwitchOptionEntry) {
            when (entry) {
                is Static -> handleStatic(entry.type)
                is SwitchOptionEntry.Custom -> handleSwitch(view, entry.switch)
            }
        }
    }

    override val view = RecyclerView(context).apply {
        layoutManager = GridLayoutManager(context, 4)
        adapter = this@SwitchPanel.adapter
    }

    private val settingsButton = ToolButton(context, R.drawable.ic_baseline_settings_24, themeScope).apply {
        setOnClickListener { AppUtils.launchMainActivity(context) }
    }

    override val barView = FrameLayout(context).apply {
        val size = dp(themeScope.theme.style.run { candidateViewHeight + commentHeight })
        addView(settingsButton, FrameLayout.LayoutParams(size, size, Gravity.END or Gravity.CENTER_VERTICAL))
    }

    override fun onOpen() {
        open = true
        render()
        reload()
    }

    override fun onClose() {
        open = false
        popup?.dismiss()
        popup = null
    }

    override fun applyKeys(state: KeyState) {
        if (keys.asciiMode == state.asciiMode) return
        keys = state
        render()
    }

    fun applyOptions(options: Map<String, Boolean>) {
        values = options
        render()
        reload()
    }

    fun refreshPreferences() = render()

    override fun refreshColors() {
        adapter.refreshColors()
        settingsButton.refreshColors()
    }

    private fun reload() {
        val request = ++loadVersion
        actions().loadSwitches { entries, current ->
            if (open && request == loadVersion) {
                switches = entries
                values = values + current
                render()
            }
        }
    }

    private fun render() {
        val ascii = keys.asciiMode
        val hints = !prefs.hideKeySymbol.getValue()
        val ai = values["ai_rerank"] == true
        adapter.submitList(buildList {
            add(Static(if (ascii) "英文 → 中文" else "中文 → 英文", 0, Static.Type.AsciiMode, if (ascii) "En" else "中"))
            if (SuzuFeatures.aiMaster) add(Static(if (ai) "AI 重排：开" else "AI 重排：关", 0, Static.Type.AiRerank, "AI"))
            add(Static(if (hints) "键帽提示：开" else "键帽提示：关", 0, Static.Type.KeyHints, "¹a"))
            add(Static("符号", 0, Static.Type.Symbols, "#"))
            add(Static("表情", 0, Static.Type.Emoji, "☺"))
            add(Static("颜文字", 0, Static.Type.Kaomoji, "^_^"))
            val color = context.getString(prefs.colorMode.getValue().stringRes)
            add(Static(context.getString(R.string.suzu_current_color, color), R.drawable.ic_baseline_color_lens_24, Static.Type.ColorMode))
            add(Static(context.getString(R.string.dict_packs), R.drawable.ic_round_view_list_24, Static.Type.DictPacks))
            add(Static(context.getString(R.string.update_config), R.drawable.ic_baseline_sync_24, Static.Type.UpdateConfig))
            add(Static(context.getString(R.string.suzu_module_status), R.drawable.ic_baseline_list_alt_24, Static.Type.ModuleStatus))
            add(Static(context.getString(R.string.virtual_keyboard), R.drawable.ic_baseline_keyboard_24, Static.Type.Keyboard))
            for (entry in switches) {
                val label = switchEntryLabel(entry, SuzuFeatures.settingsOnlySwitches) { values[it] == true } ?: continue
                val model = RimeSchema.Switch(name = entry.name, options = entry.options, states = entry.states)
                add(SwitchOptionEntry.Custom(model, label, 0))
            }
        })
    }

    private fun handleStatic(type: Static.Type) {
        when (type) {
            Static.Type.AsciiMode -> actions().onKey(KeyCommand.ToggleAscii)
            Static.Type.AiRerank -> actions().toggleAiRerank()
            Static.Type.KeyHints -> {
                actions().onKey(KeyCommand.ToggleKeyHints)
                render()
            }
            Static.Type.Symbols -> actions().onKey(KeyCommand.OpenSymbols(SymbolGroup.Symbols))
            Static.Type.Emoji -> actions().onKey(KeyCommand.OpenSymbols(SymbolGroup.Emoji))
            Static.Type.Kaomoji -> actions().onKey(KeyCommand.OpenSymbols(SymbolGroup.Kaomoji))
            Static.Type.DictPacks -> AppUtils.launchMainToDictPacks(context)
            Static.Type.UpdateConfig -> host.updateConfig()
            Static.Type.ModuleStatus -> host.startActivity(
                Intent(context, ModuleStatusActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK),
            )
            Static.Type.Keyboard -> AppUtils.launchMainToKeyboard(context)
            Static.Type.ColorMode -> {
                actions().cycleColorMode()
                render()
            }
        }
    }

    private fun handleSwitch(anchor: View, switch: RimeSchema.Switch) {
        if (switch.name.isNotEmpty()) {
            actions().applySwitch(mapOf(switch.name to (values[switch.name] != true)))
            return
        }
        popup?.dismiss()
        popup = PopupMenu(context, anchor).apply {
            switch.states.forEachIndexed { index, state ->
                menu.add(state).setOnMenuItemClickListener {
                    actions().applySwitch(switch.options.withIndex().associate { it.value to (it.index == index) })
                    true
                }
            }
            setOnDismissListener { if (popup === it) popup = null }
            show()
        }
    }
}
