/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import android.content.Context
import androidx.preference.PreferenceCategory
import androidx.preference.PreferenceScreen
import androidx.preference.SwitchPreferenceCompat
import com.osfans.trime.R
import com.osfans.trime.util.toast

/**
 * “输入工具”页：日期、农历、计算器、符号等，每个工具一个开关，摘要第一行是触发词。
 * 名称、说明和触发词都来自核心字段表，与桌面设置页相同；改了由核心热更新，不用重新部署。
 */
internal class InputTools(private val context: Context) {
    private val switches = mutableMapOf<RankSettings.Info, SwitchPreferenceCompat>()

    fun addTo(screen: PreferenceScreen) {
        val infos = RankSettings.fields.filter { it.group == GROUP }
        if (infos.isEmpty()) return
        // 页面标题就是分组名，不再写一遍
        PreferenceCategory(context).also(screen::addPreference).apply {
            for (info in infos) {
                val pref = SwitchPreferenceCompat(context).apply {
                    isPersistent = false
                    isIconSpaceReserved = false
                    isSingleLineTitle = false
                    title = info.label
                    summary = summaryOf(info)
                    setOnPreferenceChangeListener { _, on ->
                        runCatching { RankSettings.saveAll(mapOf(info.key to if (on == true) 1.0 else 0.0)) }
                            .onFailure { context.toast(context.getString(R.string.suzu_save_failed, it.message)) }
                        refresh()
                        false // 以写入后的实际值为准
                    }
                }
                switches[info] = pref
                addPreference(pref)
            }
        }
        refresh()
    }

    fun refresh() {
        val all = RankSettings.loadAll()
        for ((info, pref) in switches) pref.isChecked = (all[info.key] ?: info.meta.def) != 0.0
    }

    companion object {
        /** 核心字段表里的分组名 */
        const val GROUP = "输入工具"

        /** 开着几个、一共几个 */
        fun counts(): Pair<Int, Int> {
            val all = RankSettings.loadAll()
            val infos = RankSettings.fields.filter { it.group == GROUP }
            return infos.count { (all[it.key] ?: it.meta.def) != 0.0 } to infos.size
        }

        fun summaryOf(info: RankSettings.Info): String =
            listOf(info.keys.joinToString("  "), info.help).filter { it.isNotBlank() }.joinToString("\n")
    }
}
