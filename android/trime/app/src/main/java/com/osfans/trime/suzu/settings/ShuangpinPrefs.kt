/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import android.content.Context
import androidx.preference.Preference
import androidx.preference.PreferenceGroup
import androidx.preference.PreferenceManager
import androidx.preference.SwitchPreferenceCompat
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.osfans.trime.R
import com.osfans.trime.data.base.DataManager
import java.io.File
import kotlin.math.roundToInt

/** 引导与输入设置共用两级选项。方案编号沿用核心，0 是全拼，不出现在双拼列表里。 */
internal class PinyinPicker(
    private val context: Context,
    private val options: List<String>,
    hasT9: Boolean,
) {
    enum class Mode(val title: Int) {
        Full(R.string.suzu_sp_full), DoublePinyin(R.string.suzu_sp_double), Nine(R.string.suzu_sp_t9),
    }

    val modes = Mode.entries.filter { it != Mode.Nine || hasT9 }
    private val prefs = PreferenceManager.getDefaultSharedPreferences(context)
    private val lastKey = "suzu_last_shuangpin_scheme"

    fun mode(value: Int, nine: Boolean) = when {
        nine -> Mode.Nine
        value > 0 -> Mode.DoublePinyin
        else -> Mode.Full
    }

    fun preferred(value: Int) = value.takeIf { it in 1 until options.size }
        ?: prefs.getInt(lastKey, 1).takeIf { it in 1 until options.size } ?: 1

    fun remember(value: Int) {
        if (value in 1 until options.size) prefs.edit().putInt(lastKey, value).apply()
    }

    fun pickScheme(value: Int, onChoose: (Int) -> Unit) {
        MaterialAlertDialogBuilder(context)
            .setTitle(R.string.suzu_sp_scheme)
            .setSingleChoiceItems(options.drop(1).toTypedArray(), preferred(value) - 1) { dialog, index ->
                dialog.dismiss()
                onChoose(index + 1)
            }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }
}

/**
 * “拼音方式”：先选全拼、双拼或九键，选了双拼再选具体方案（全拼、双拼与 Mac 设置页的两级下拉框一致，九键只在 Android）。
 * 双拼是核心的字段 suzu_shuangpin/scheme（0 全拼，1 起为各双拼方案，顺序同核心 kSchemes）；
 * 九键是另一个字段 suzu_t9/enabled（跟设备走、不随同步），打开时核心不写双拼规则，所以选九键时双拼方案原样保留。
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
    /** 九键：读当前设置值；核心没有这个字段（旧版核心）时为 null，不列九键 */
    private val t9: (() -> Boolean)? = null,
    private val saveT9: (Boolean) -> Unit = {},
    /** “双拼显示按键字母”：核心字段的说明；读当前值；写入。旧版核心没有这个字段时为 null，不列出 */
    private val rawInfo: RankSettings.Info? = null,
    private val raw: () -> Boolean = { false },
    private val saveRaw: (Boolean) -> Unit = {},
) {
    private val picker = PinyinPicker(context, info.options, t9 != null)

    private val mode = item(info.label) { pickMode() }
    private val scheme = item(context.getString(R.string.suzu_sp_scheme)) { picker.pickScheme(value(), ::set) }
    private val pending = item(context.getString(R.string.suzu_sp_pending)) { if (!SettingsDeploy.running.value) deploy() }

    // 只对双拼有用：选了双拼方案（且没开九键）才显示。换的是编码显示规则，切换后直接重新部署
    private val rawPref = rawInfo?.let { info ->
        SwitchPreferenceCompat(context).apply {
            title = info.label
            summary = info.help
            isIconSpaceReserved = false
            isSingleLineTitle = false
            isPersistent = false
            setOnPreferenceChangeListener { _, v ->
                saveRaw(v as Boolean)
                // 正在部署时排到本轮之后，改动不丢
                if (SettingsDeploy.running.value) SettingsDeploy.fuzzy.request() else deploy()
                render()
                false // 以写入后的实际值为准
            }
        }
    }

    fun addTo(group: PreferenceGroup) {
        group.addPreference(mode)
        group.addPreference(scheme)
        rawPref?.let(group::addPreference)
        group.addPreference(pending)
        render()
    }

    private fun value() = current().roundToInt().coerceIn(0, info.options.size - 1)

    private fun t9On() = t9?.invoke() == true

    fun render() {
        val v = value()
        val nine = t9On()
        mode.summary = if (nine) {
            context.getString(R.string.suzu_sp_t9)
        } else {
            listOf(
                context.getString(if (v == 0) R.string.suzu_sp_full else R.string.suzu_sp_double),
                info.optionHelp.getOrNull(v)?.takeIf { it.isNotBlank() } ?: info.help,
            ).joinToString("\n")
        }
        scheme.isVisible = v > 0 && !nine
        scheme.summary = info.options.getOrNull(v).orEmpty()
        rawPref?.apply {
            isVisible = v > 0 && !nine
            isChecked = raw()
        }
        val compiled = readCompiled(DataManager.userDataDir)
        val compiledT9 = readCompiledT9(DataManager.userDataDir)
        // 九键打开时核心只写九键规则：只比九键标记；否则双拼方案和九键标记都要对上
        pending.isVisible = compiled != null && (if (nine) !compiledT9 else compiled != v || compiledT9)
        pending.summary = context.getString(
            if (SettingsDeploy.running.value) R.string.suzu_fuzzy_deploying else R.string.suzu_sp_pending_action,
        )
    }

    private fun set(v: Int) {
        val now = value()
        // 切回全拼前记下当前方案：值可能来自旧版设置页、备份恢复或其他设备同步，不一定经过这里
        picker.remember(if (v == 0) now else v)
        if (v != now) save(v.toDouble())
        render()
    }

    private fun pickMode() {
        val items = picker.modes.map { context.getString(it.title) }.toTypedArray()
        val checked = picker.modes.indexOf(picker.mode(value(), t9On()))
        MaterialAlertDialogBuilder(context)
            .setTitle(info.label)
            .setSingleChoiceItems(items, checked) { d, which ->
                val selected = picker.modes[which]
                if (selected == PinyinPicker.Mode.Nine) {
                    if (!t9On()) saveT9(true)
                    render()
                } else {
                    if (t9On()) saveT9(false)
                    set(if (selected == PinyinPicker.Mode.Full) 0 else picker.preferred(value()))
                }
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

        const val KEY_T9 = "suzu_t9/enabled"

        const val KEY_RAW = "suzu_shuangpin/raw_preedit"

        /** 已部署的方案带九键标记 suzu_t9/compiled（列表，含 t9）。方案还没部署过或没有这一项时为 false */
        fun readCompiledT9(dir: File): Boolean {
            val text = runCatching { dir.resolve("build/suzu.schema.yaml").readText() }.getOrNull() ?: return false
            val start = text.indexOf("\nsuzu_t9:\n").takeIf { it >= 0 } ?: return false
            var inList = false
            for (line in text.substring(start + "\nsuzu_t9:\n".length).lineSequence()) {
                if (!line.startsWith("  ")) break
                val t = line.trim()
                when {
                    t.startsWith("compiled:") -> {
                        val rest = t.removePrefix("compiled:").trim()
                        if (rest.startsWith("[")) return rest.trim('[', ']').split(',').any { it.trim().trim('"', '\'') == "t9" }
                        inList = true
                    }
                    inList && t.startsWith("- ") -> if (t.removePrefix("- ").trim().trim('"', '\'') == "t9") return true
                    inList && line.startsWith("    ") -> Unit
                    else -> inList = false
                }
            }
            return false
        }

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
