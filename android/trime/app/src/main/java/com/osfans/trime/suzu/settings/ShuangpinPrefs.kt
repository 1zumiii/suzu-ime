/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import android.content.Context
import androidx.preference.Preference
import androidx.preference.PreferenceGroup
import androidx.preference.PreferenceManager
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.osfans.trime.R
import com.osfans.trime.data.base.DataManager
import java.io.File
import kotlin.math.roundToInt

/**
 * “拼音方式”：先选全拼或双拼，选了双拼再选具体方案（与 Mac 设置页的两级下拉框一致）。
 * 设置值仍是核心的一个字段 suzu_shuangpin/scheme（0 全拼，1 起为各双拼方案，顺序同核心 kSchemes）。
 * 拼写规则要重新部署才编译进方案，设置与已部署的方案不一致时显示“重新部署后生效”，点按立即部署。
 */
internal class ShuangpinPrefs(
    private val context: Context,
    private val info: RankSettings.Info,
    /** 读当前设置值 */
    private val current: () -> Double,
    /** 写入，返回是否成功 */
    private val save: (Double) -> Unit,
    /** 发起重新部署 */
    private val deploy: () -> Unit,
) {
    private val prefs = PreferenceManager.getDefaultSharedPreferences(context)
    private val schemes = info.options.drop(1)

    private val mode = item(info.label) { pickMode() }
    private val scheme = item(context.getString(R.string.suzu_sp_scheme)) { pickScheme() }
    private val pending = item(context.getString(R.string.suzu_sp_pending)) { if (!SettingsDeploy.running.value) deploy() }

    fun addTo(group: PreferenceGroup) {
        group.addPreference(mode)
        group.addPreference(scheme)
        group.addPreference(pending)
        render()
    }

    private fun value() = current().roundToInt().coerceIn(0, info.options.size - 1)

    /** 从双拼切回全拼再切回来时，恢复上次选的双拼方案 */
    private var last: Int
        get() = prefs.getInt(KEY_LAST, 1).takeIf { it in 1 until info.options.size } ?: 1
        set(v) = prefs.edit().putInt(KEY_LAST, v).apply()

    fun render() {
        val v = value()
        mode.summary = listOf(
            context.getString(if (v == 0) R.string.suzu_sp_full else R.string.suzu_sp_double),
            info.optionHelp.getOrNull(v)?.takeIf { it.isNotBlank() } ?: info.help,
        ).joinToString("\n")
        scheme.isVisible = v > 0
        scheme.summary = info.options.getOrNull(v).orEmpty()
        val compiled = readCompiled(DataManager.userDataDir)
        pending.isVisible = compiled != null && compiled != v
        pending.summary = context.getString(
            if (SettingsDeploy.running.value) R.string.suzu_fuzzy_deploying else R.string.suzu_sp_pending_action,
        )
    }

    private fun set(v: Int) {
        val now = value()
        // 切回全拼前记下当前方案：值可能来自旧版设置页、备份恢复或其他设备同步，不一定经过这里
        if (v == 0 && now > 0) last = now
        if (v > 0) last = v
        if (v != now) save(v.toDouble())
        render()
    }

    private fun pickMode() {
        val items = arrayOf(context.getString(R.string.suzu_sp_full), context.getString(R.string.suzu_sp_double))
        MaterialAlertDialogBuilder(context)
            .setTitle(info.label)
            .setSingleChoiceItems(items, if (value() > 0) 1 else 0) { d, which ->
                set(if (which == 0) 0 else if (value() > 0) value() else last)
                d.dismiss()
            }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    private fun pickScheme() {
        MaterialAlertDialogBuilder(context)
            .setTitle(R.string.suzu_sp_scheme)
            .setSingleChoiceItems(schemes.toTypedArray(), value() - 1) { d, which ->
                set(which + 1)
                d.dismiss()
            }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    private fun item(title: String, onClick: () -> Unit) = Preference(context).apply {
        this.title = title
        isIconSpaceReserved = false
        isSingleLineTitle = false
        isPersistent = false
        setOnPreferenceClickListener {
            onClick()
            true
        }
    }

    companion object {
        const val KEY = "suzu_shuangpin/scheme"
        private const val KEY_LAST = "suzu_last_shuangpin_scheme"

        /** 读已部署方案里的 suzu_shuangpin/scheme（部署时由设置补丁编译进去；没有这一项说明是全拼）。方案还没部署过时为 null，不提示 */
        fun readCompiled(dir: File): Int? {
            val text = runCatching { dir.resolve("build/suzu.schema.yaml").readText() }.getOrNull() ?: return null
            val start = text.indexOf("\nsuzu_shuangpin:\n").takeIf { it >= 0 } ?: return 0
            for (line in text.substring(start + "\nsuzu_shuangpin:\n".length).lineSequence()) {
                if (!line.startsWith("  ")) break
                val t = line.trim()
                if (t.startsWith("scheme:")) return t.removePrefix("scheme:").trim().toIntOrNull()
            }
            return 0
        }
    }
}
