// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-2.0-or-later

package com.osfans.trime.suzu.kbd.android.view.panel

import android.content.Context
import android.content.Intent
import android.view.Gravity
import android.view.View
import android.widget.LinearLayout
import androidx.recyclerview.widget.GridLayoutManager
import androidx.recyclerview.widget.RecyclerView
import com.osfans.trime.R
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.theme.ThemeScope
import com.osfans.trime.ime.bar.ui.ToolButton
import com.osfans.trime.ime.keyboard.KeyCommand
import com.osfans.trime.ime.keyboard.KeyState
import com.osfans.trime.suzu.settings.ModuleStatusActivity
import com.osfans.trime.suzu.SuzuFeatures
import com.osfans.trime.suzu.SuzuPredict
import com.osfans.trime.suzu.kbd.KeyboardActions
import com.osfans.trime.suzu.kbd.SchemaSwitch
import com.osfans.trime.suzu.kbd.android.followHostColors
import com.osfans.trime.suzu.kbd.android.AppColorRules
import com.osfans.trime.suzu.kbd.android.view.KeyboardPopupMenu
import com.osfans.trime.suzu.kbd.switchEntryLabel
import com.osfans.trime.util.AppUtils
import com.osfans.trime.util.ColorUtils
import com.osfans.trime.util.toast
import splitties.dimensions.dp

internal class SwitchPanel(
    private val context: Context,
    private val themeScope: ThemeScope,
    private val host: PanelHost,
    private val actions: () -> KeyboardActions,
    state: KeyState,
    options: Map<String, Boolean>,
    private val editorPackage: () -> String,
) : KeyboardPanel {
    override val title = "菜单"
    private val prefs = AppPrefs.defaultInstance().keyboard
    private var values = options
    private var switches = emptyList<SchemaSwitch>()
    private val popup = KeyboardPopupMenu(context)
    private val rules = AppColorRules(context)
    private var open = false
    private var aiReady = false
    private var loadVersion = 0

    private val hiddenSwitches = setOf("ascii_mode", "ai_rerank", "search_single_char")

    private companion object {
        /** 有专门标题的方案开关，按菜单里的顺序排列 */
        val KNOWN_SWITCHES = listOf("emoji", "traditionalization", "full_shape", "ascii_punct")
    }

    private val adapter = MenuGridAdapter(themeScope)

    override val view = RecyclerView(context).apply {
        layoutManager = GridLayoutManager(context, MenuGridAdapter.SPAN_COUNT).apply {
            spanSizeLookup = this@SwitchPanel.adapter.spanSizeLookup
        }
        adapter = this@SwitchPanel.adapter
        val pad = dp(8)
        // 底部多留一些，避开屏幕圆角
        setPadding(pad, dp(4), pad, dp(16))
        clipToPadding = false
        addOnLayoutChangeListener { _, _, top, _, bottom, _, oldTop, _, oldBottom ->
            if (bottom - top != oldBottom - oldTop) post { fitRows() }
        }
    }

    /** 顶栏右侧的入口，从左往右：虚拟键盘、功能状态、词库、设置 */
    private val barButtons = listOf(
        R.drawable.ic_baseline_keyboard_24 to { AppUtils.launchMainToKeyboard(context) },
        R.drawable.ic_monitor_heart_24 to {
            host.startActivity(Intent(context, ModuleStatusActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        },
        R.drawable.ic_baseline_book_24 to { AppUtils.launchMainToDictPacks(context) },
        R.drawable.ic_baseline_settings_24 to { AppUtils.launchMainActivity(context) },
    ).map { (icon, action) ->
        ToolButton(context, icon, themeScope).apply { setOnClickListener { action() } }
    }

    override val barView = LinearLayout(context).apply {
        orientation = LinearLayout.HORIZONTAL
        gravity = Gravity.END or Gravity.CENTER_VERTICAL
        val size = dp(themeScope.theme.style.run { candidateViewHeight + commentHeight })
        barButtons.forEach { addView(it, LinearLayout.LayoutParams(size, size)) }
    }

    /** 按面板实际高度均分行高，放不下最小行高时改为滚动 */
    private fun fitRows() {
        val rows = adapter.rowCount()
        val available = view.height - view.paddingTop - view.paddingBottom
        if (rows == 0 || available <= 0) return
        adapter.updateRowHeight(available / rows - view.dp(MenuGridAdapter.ROW_MARGIN_DP))
    }

    override fun onOpen() {
        open = true
        aiReady = SuzuFeatures.aiMaster && SuzuFeatures.aiState().working
        render()
        reload()
    }

    override fun onClose() {
        open = false
        popup.dismiss()
    }

    override fun applyKeys(state: KeyState) = Unit

    fun applyOptions(options: Map<String, Boolean>) {
        values = options
        render()
        reload()
    }

    fun refreshPreferences() = render()

    override fun refreshColors() {
        adapter.refreshColors()
        barButtons.forEach { it.refreshColors() }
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
        val hints = !prefs.hideKeySymbol.getValue()
        val tiles = mutableListOf<MenuItem>()
        tiles += MenuItem.Tile("键帽提示", onOff(hints), "¹a", 0, hints) {
            actions().onKey(KeyCommand.ToggleKeyHints)
            render()
        }
        val known = switches.filter { it.name in KNOWN_SWITCHES && it.states.size == 2 }
        known.firstOrNull { it.name == "emoji" }?.let { tiles += switchTile(it) }
        val byTheme = prefs.themeDecidesColors
        tiles += MenuItem.Tile("键盘配色", if (byTheme) "随主题" else colorModeText(), null, R.drawable.ic_baseline_color_lens_24, false, dimmed = byTheme) {
            if (byTheme) {
                context.toast(context.getString(R.string.default_colors_only))
            } else {
                actions().cycleColorMode()
                render()
            }
        }
        val pkg = editorPackage()
        val global = prefs.colorMode.getValue() != AppPrefs.Keyboard.ColorMode.FOLLOW_SYSTEM
        val state = when {
            pkg.isBlank() -> "不可用"
            byTheme -> "随主题"
            global -> "全局固定"
            else -> when (rules.dark(pkg)) {
                true -> "深色"
                false -> "浅色"
                null -> "自动"
            }
        }
        tiles += MenuItem.Tile("当前应用", state, null, R.drawable.ic_baseline_color_lens_24, false, dimmed = byTheme) { anchor ->
            when {
                pkg.isBlank() -> android.widget.Toast.makeText(context, "无法识别当前应用", android.widget.Toast.LENGTH_SHORT).show()
                byTheme -> context.toast(context.getString(R.string.default_colors_only))
                global -> android.widget.Toast.makeText(context, "请先将键盘配色切回跟随系统", android.widget.Toast.LENGTH_SHORT).show()
                pkg == editorPackage() -> showColorOptions(anchor, pkg)
            }
        }
        for (name in KNOWN_SWITCHES) {
            if (name == "emoji") continue
            known.firstOrNull { it.name == name }?.let { tiles += switchTile(it) }
        }
        tiles += predictionTile()
        for (entry in switches) {
            if (entry.name in KNOWN_SWITCHES || entry.name in hiddenSwitches) continue
            val label = switchEntryLabel(entry, SuzuFeatures.settingsOnlySwitches) { values[it] == true } ?: continue
            val on = entry.name.isNotEmpty() && values[entry.name] == true
            val current = if (entry.name.isNotEmpty()) entry.states[if (on) 1 else 0] else label
            tiles += MenuItem.Tile(entry.states.joinToString("/"), current, current.take(1), 0, on) { handleSwitch(it, entry) }
        }
        adapter.submit(tiles)
        fitRows()
    }

    private fun predictionTile(): MenuItem.Tile {
        val feature = SuzuFeatures.Feature.Predict
        val on = aiReady && SuzuFeatures.isOn(feature)
        return MenuItem.Tile("联想推理", onOff(on), "联", 0, on) {
            aiReady = SuzuFeatures.aiMaster && SuzuFeatures.aiState().working
            if (!aiReady) {
                context.toast(context.getString(R.string.suzu_needs_ai_rerank))
            } else {
                val enable = !on
                runCatching { SuzuFeatures.set(feature, enable) }
                    .onSuccess { if (!enable) SuzuPredict.clear() }
                    .onFailure { context.toast(context.getString(R.string.suzu_save_failed, it.message)) }
            }
            render()
        }
    }

    private fun showColorOptions(anchor: View, pkg: String) {
        val selected = rules.dark(pkg)
        val choices = listOf(null to "自动", false to "固定浅色", true to "固定深色")
        popup.show(
            anchor = anchor,
            dark = ColorUtils.isContrastedDark(themeScope.colors.backColor),
            title = rules.label(pkg).take(24),
            entries = choices.map { (value, label) ->
                KeyboardPopupMenu.Entry(if (selected == value) "✓  $label" else label) {
                    if (open && pkg == editorPackage() && prefs.colorMode.getValue() == AppPrefs.Keyboard.ColorMode.FOLLOW_SYSTEM) {
                        rules.set(pkg, value)
                        render()
                    }
                }
            },
        )
    }

    private fun switchTile(switch: SchemaSwitch): MenuItem.Tile {
        val on = values[switch.name] == true
        val label = switch.states[if (on) 1 else 0]
        val (title, state, glyph) = when (switch.name) {
            "emoji" -> Triple("Emoji 候选", onOff(on), null)
            "traditionalization" -> Triple("简繁转换", if (on) "繁体" else "简体", label)
            "full_shape" -> Triple("字符宽度", label, label.take(1))
            "ascii_punct" -> Triple("中英标点", if (on) "英文" else "中文", label)
            else -> Triple(switch.name, label, label.take(1))
        }
        val icon = if (glyph == null) R.drawable.ic_baseline_emoji_emotions_24 else 0
        return MenuItem.Tile(title, state, glyph, icon, on) { handleSwitch(it, switch) }
    }

    private fun onOff(on: Boolean) = if (on) "已开启" else "已关闭"

    /** 跟随系统且开着“跟随应用深浅色”时，配色实际跟随的是当前应用 */
    private fun colorModeText(): String =
        if (followHostColors()) {
            context.getString(R.string.color_mode_follow_app)
        } else {
            context.getString(prefs.colorMode.getValue().stringRes)
        }

    private fun handleSwitch(anchor: View, switch: SchemaSwitch) {
        if (switch.name.isNotEmpty()) {
            actions().applySwitch(mapOf(switch.name to (values[switch.name] != true)))
            return
        }
        val entries = switch.states.mapIndexed { index, state ->
            KeyboardPopupMenu.Entry(state) {
                actions().applySwitch(switch.options.withIndex().associate { it.value to (it.index == index) })
            }
        }
        popup.show(anchor = anchor, dark = ColorUtils.isContrastedDark(themeScope.colors.backColor), entries = entries)
    }
}
