// SPDX-FileCopyrightText: 2026 1zumiii
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ui.setup

import android.view.View
import android.widget.LinearLayout
import com.google.android.material.button.MaterialButton
import com.osfans.trime.R
import com.osfans.trime.suzu.settings.PinyinPicker
import com.osfans.trime.suzu.settings.PinyinPicker.Mode
import com.osfans.trime.suzu.settings.RankSettings
import com.osfans.trime.suzu.settings.ShuangpinPrefs
import com.osfans.trime.ui.common.SheetOption
import com.osfans.trime.ui.common.fillRadioCards
import com.osfans.trime.util.toast
import kotlin.math.roundToInt

internal class SetupPinyin(
    private val cards: LinearLayout,
    private val deploy: () -> Unit,
    private val fields: () -> List<RankSettings.Info> = { RankSettings.fields },
    private val read: () -> Map<String, Double> = { RankSettings.loadAll() },
    private val save: (Map<String, Double>) -> Unit = { RankSettings.saveAll(it) },
) {
    private val context = cards.context

    fun render() {
        cards.visibility = View.VISIBLE
        cards.contentDescription = context.getString(R.string.setup_title_pinyin)
        val available = fields()
        val info = available.firstOrNull { it.key == ShuangpinPrefs.KEY }
        if (info == null || info.options.size < 2) {
            cards.removeAllViews()
            cards.addView(MaterialButton(context).apply {
                setText(R.string.setup_pinyin_retry)
                setOnClickListener { render() }
            })
            return
        }
        val t9 = available.firstOrNull { it.key == ShuangpinPrefs.KEY_T9 }
        val picker = PinyinPicker(context, info.options, t9 != null)
        val values = read()
        val current = (values[info.key] ?: info.meta.def).roundToInt().coerceIn(info.options.indices)
        val nine = t9 != null && (values[t9.key] ?: t9.meta.def) != 0.0
        val selected = picker.mode(current, nine)

        fun applyChoice(scheme: Int, useNine: Boolean) {
            // 九键不覆盖双拼选择。离开九键时一次写入两个字段，只部署一次。
            val changes = buildMap {
                if (scheme != current) put(info.key, scheme.toDouble())
                if (t9 != null && useNine != nine) put(t9.key, if (useNine) 1.0 else 0.0)
            }
            if (changes.isEmpty()) return
            runCatching { save(changes) }.onFailure {
                context.toast(context.getString(R.string.suzu_save_failed, it.message))
                return
            }
            picker.remember(if (scheme == 0) current else scheme)
            deploy()
            render()
        }

        val options = picker.modes.map { mode ->
            val subtitle = if (mode == Mode.DoublePinyin && selected == mode) info.options[current] else null
            SheetOption(context.getString(mode.title), subtitle)
        }
        context.fillRadioCards(cards, options, picker.modes.indexOf(selected), enabled = true) { index ->
            when (picker.modes[index]) {
                Mode.Full -> applyChoice(0, false)
                Mode.DoublePinyin -> picker.pickScheme(current) { applyChoice(it, false) }
                Mode.Nine -> applyChoice(current, true)
            }
        }
    }
}
