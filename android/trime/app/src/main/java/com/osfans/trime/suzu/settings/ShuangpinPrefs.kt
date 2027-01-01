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
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.prefs.AppPrefs.Keyboard.KeyRootsStyle
import java.io.File
import kotlin.math.roundToInt

/**
 * 引导与输入设置共用两级选项。方案编号沿用核心，0 是全拼，不出现在双拼列表里。
 * [codes] 是形码方案，0 为不用；没有装时为空，不列形码。选形码或九键时双拼方案不动。
 */
internal class PinyinPicker(
    private val context: Context,
    private val options: List<String>,
    hasT9: Boolean,
    private val codes: List<String> = emptyList(),
) {
    enum class Mode(val title: Int) {
        Full(R.string.suzu_sp_full), DoublePinyin(R.string.suzu_sp_double), Code(R.string.suzu_sp_code), Nine(R.string.suzu_sp_t9),
    }

    val modes = Mode.entries.filter { (it != Mode.Nine || hasT9) && (it != Mode.Code || codes.size > 1) }
    private val prefs = PreferenceManager.getDefaultSharedPreferences(context)
    private val lastKey = "suzu_last_shuangpin_scheme"

    // 九键上没有字母，打不了形码，所以九键优先
    fun mode(value: Int, nine: Boolean, code: Int = 0) = when {
        nine -> Mode.Nine
        code > 0 -> Mode.Code
        value > 0 -> Mode.DoublePinyin
        else -> Mode.Full
    }

    fun preferred(value: Int) = value.takeIf { it in 1 until options.size }
        ?: prefs.getInt(lastKey, 1).takeIf { it in 1 until options.size } ?: 1

    fun remember(value: Int) {
        if (value in 1 until options.size) prefs.edit().putInt(lastKey, value).apply()
    }

    fun pickScheme(value: Int, onChoose: (Int) -> Unit) = pick(R.string.suzu_sp_scheme, options, preferred(value), onChoose)

    fun pickCode(value: Int, onChoose: (Int) -> Unit) = pick(R.string.suzu_sp_code_scheme, codes, value, onChoose)

    private fun pick(title: Int, names: List<String>, checked: Int, onChoose: (Int) -> Unit) {
        MaterialAlertDialogBuilder(context)
            .setTitle(title)
            .setSingleChoiceItems(names.drop(1).toTypedArray(), checked - 1) { dialog, index ->
                dialog.dismiss()
                onChoose(index + 1)
            }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }
}

/**
 * “输入方式”：先选全拼、双拼、形码或九键，选了双拼或形码再选具体方案（与 Mac 设置页的两级下拉框一致，九键只在 Android）。
 * 双拼是核心的字段 suzu_shuangpin/scheme（0 全拼，1 起为各双拼方案，顺序同核心 kSchemes）；
 * 形码是字段 suzu_table/scheme，选了它就不看双拼方案，双拼方案只管其中的临时拼音怎么打。
 * 九键是另一个字段 suzu_t9/enabled（跟设备走、不随同步），打开时核心不写双拼规则，所以选九键时双拼方案原样保留。
 * 拼写方案变化后由设置队列在后台应用。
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
    /** 形码：方案字段，没有装方案时为 null；其余形码开关；按字段读写 */
    private val code: RankSettings.Info? = null,
    private val codeSwitches: List<RankSettings.Info> = emptyList(),
    private val read: (RankSettings.Info) -> Double = { it.meta.def },
    private val write: (RankSettings.Info, Double) -> Unit = { _, _ -> },
    /** 标识为它的形码方案带不带键帽字根 */
    private val hasKeyRoots: (String) -> Boolean = { false },
) {
    private val picker = PinyinPicker(context, info.options, t9 != null, code?.options.orEmpty())

    private val mode = item(info.label) { pickMode() }
    private val scheme = item(context.getString(R.string.suzu_sp_scheme)) {
        if (selected() == PinyinPicker.Mode.Code) picker.pickCode(codeValue(), ::setCode) else picker.pickScheme(value(), ::set)
    }
    private val codePrefs = codeSwitches.map { info ->
        info to SwitchPreferenceCompat(context).apply {
            title = info.label
            summary = info.help
            isIconSpaceReserved = false
            isSingleLineTitle = false
            isPersistent = false
            setOnPreferenceChangeListener { _, v ->
                write(info, if (v as Boolean) 1.0 else 0.0)
                render()
                false // 以写入后的实际值为准
            }
        }
    }
    // 方案带了键帽字根才显示。只管键盘怎么画，不用重新部署
    private val keyRoots = AppPrefs.defaultInstance().keyboard.keyRoots
    private val rootsPref = item(context.getString(R.string.suzu_key_roots)) { pickKeyRoots() }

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
        group.addPreference(rootsPref)
        codePrefs.forEach { group.addPreference(it.second) }
        render()
    }

    private fun value() = current().roundToInt().coerceIn(0, info.options.size - 1)

    private fun t9On() = t9?.invoke() == true

    private fun codeValue() = code?.let { read(it).roundToInt().coerceIn(0, it.options.size - 1) } ?: 0

    private fun selected() = picker.mode(value(), t9On(), codeValue())

    fun render() {
        val v = value()
        val now = selected()
        val help = when (now) {
            PinyinPicker.Mode.Nine -> ""
            PinyinPicker.Mode.Code -> code?.let { it.optionHelp.getOrNull(codeValue()) ?: it.help }.orEmpty()
            else -> info.optionHelp.getOrNull(v)?.takeIf { it.isNotBlank() } ?: info.help
        }
        mode.summary = listOf(context.getString(now.title), help).filter { it.isNotBlank() }.joinToString("\n")
        val coded = now == PinyinPicker.Mode.Code
        scheme.isVisible = coded || now == PinyinPicker.Mode.DoublePinyin
        scheme.setTitle(if (coded) R.string.suzu_sp_code_scheme else R.string.suzu_sp_scheme)
        scheme.summary = (if (coded) code?.options?.getOrNull(codeValue()) else info.options.getOrNull(v)).orEmpty()
        rawPref?.apply {
            isVisible = now == PinyinPicker.Mode.DoublePinyin
            isChecked = raw()
        }
        rootsPref.isVisible = coded && code?.values?.getOrNull(codeValue())?.let(hasKeyRoots) == true
        rootsPref.summary = context.getString(keyRoots.getValue().stringRes) + "\n" + context.getString(R.string.suzu_key_roots_summary)
        for ((field, pref) in codePrefs) {
            pref.isVisible = coded
            pref.isChecked = read(field) != 0.0
        }
    }

    private fun pickKeyRoots() {
        val styles = KeyRootsStyle.entries
        MaterialAlertDialogBuilder(context)
            .setTitle(R.string.suzu_key_roots)
            .setSingleChoiceItems(styles.map { context.getString(it.stringRes) }.toTypedArray(), keyRoots.getValue().ordinal) { d, which ->
                keyRoots.setValue(styles[which])
                render()
                d.dismiss()
            }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    private fun setCode(v: Int) {
        if (code != null && v != codeValue()) write(code, v.toDouble())
        render()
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
        val checked = picker.modes.indexOf(selected())
        MaterialAlertDialogBuilder(context)
            .setTitle(info.label)
            .setSingleChoiceItems(items, checked) { d, which ->
                val selected = picker.modes[which]
                if (selected == PinyinPicker.Mode.Nine) {
                    if (!t9On()) saveT9(true)
                    render()
                } else {
                    if (t9On()) saveT9(false)
                    if (selected == PinyinPicker.Mode.Code) {
                        setCode(codeValue().coerceAtLeast(1))
                    } else {
                        setCode(0)
                        set(if (selected == PinyinPicker.Mode.Full) 0 else picker.preferred(value()))
                    }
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

        const val KEY_CODE = "suzu_table/scheme"

        /** 形码的各项设置都以它开头 */
        const val CODE_PREFIX = "suzu_table/"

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
