/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import android.os.Bundle
import android.text.InputType
import android.widget.Toast
import androidx.fragment.app.activityViewModels
import androidx.lifecycle.lifecycleScope
import androidx.preference.Preference
import com.osfans.trime.R
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.ui.common.LabeledField
import com.osfans.trime.ui.common.PaddingPreferenceFragment
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.onTextChanged
import com.osfans.trime.ui.common.settingsSheet
import com.osfans.trime.ui.main.MainViewModel
import com.osfans.trime.util.addCategory
import com.osfans.trime.util.toast
import kotlinx.coroutines.launch
import java.io.File
import java.util.Locale

/**
 * 排序参数：写进用户目录的 suzu_rank.yaml，方案末尾以 suzu_rank:/patch? 引用，保存后重新部署。
 * 没写的项用 Lua 的默认值，与桌面设置页的同名字段一致（input-core settings.cpp、rime-suzu suzu_settings.py）。
 */
object RankSettings {
    const val FILE = "suzu_rank.yaml"

    /** [bool] 为开关：值 1.0 为开、0.0 为关，文件里写 true / false */
    enum class Field(val path: String, val min: Double, val max: Double, val def: Double, val integer: Boolean, val bool: Boolean = false) {
        Stick("llm_rerank/unified/stick", 0.0, 5.0, 1.5, false),
        LongKeep("llm_rerank/long_sentence_keep", 0.0, 10.0, 2.0, true),
        MixedAmbiguous("llm_rerank/mixed_ambiguous", 0.0, 1.0, 0.0, true, bool = true),
    }

    fun load(dir: File = DataManager.userDataDir): Map<Field, Double> {
        val f = dir.resolve(FILE)
        val out = mutableMapOf<Field, Double>()
        if (!f.isFile) return out
        for (line in runCatching { f.readLines() }.getOrDefault(emptyList())) {
            val t = line.trim()
            for (field in Field.entries) {
                if (t.startsWith(field.path + ":")) {
                    val raw = t.substringAfter(':').trim()
                    val v = if (field.bool) {
                        when (raw) { "true" -> 1.0; "false" -> 0.0; else -> null }
                    } else {
                        raw.toDoubleOrNull()
                    }
                    v?.let { out[field] = it }
                }
            }
        }
        return out
    }

    fun value(field: Field, values: Map<Field, Double>) = values[field] ?: field.def

    /** 校验用户输入，合法时返回数值 */
    fun parse(field: Field, raw: String): Double? {
        val v = raw.trim().toDoubleOrNull() ?: return null
        if (v.isNaN() || v < field.min || v > field.max) return null
        if (field.integer && v != Math.floor(v)) return null
        return v
    }

    fun format(field: Field, v: Double): String =
        when {
            field.bool -> if (v != 0.0) "true" else "false"
            field.integer -> v.toLong().toString()
            else -> String.format(Locale.ROOT, "%.1f", v)
        }

    /** 只写与默认值不同的项；全部为默认值时删除文件 */
    fun save(values: Map<Field, Double>, dir: File = DataManager.userDataDir) {
        val f = dir.resolve(FILE)
        val changed = Field.entries.filter { values[it] != null && values[it] != it.def }
        if (changed.isEmpty()) {
            f.delete()
            return
        }
        val text = buildString {
            append("# Suzu 排序参数，由设置页写入\npatch:\n")
            for (field in changed) append("  ${field.path}: ${format(field, values.getValue(field))}\n")
        }
        val tmp = dir.resolve("$FILE.tmp")
        tmp.writeText(text)
        if (!tmp.renameTo(f)) {
            f.writeText(text)
            tmp.delete()
        }
    }
}

class RankSettingsFragment : PaddingPreferenceFragment() {
    private val viewModel: MainViewModel by activityViewModels()

    override fun onCreatePreferences(
        savedInstanceState: Bundle?,
        rootKey: String?,
    ) {
        build()
        lifecycleScope.launch { SettingsDeploy.running.collect { running -> setEnabled(!running) } }
    }

    private fun setEnabled(on: Boolean) {
        val screen = preferenceScreen ?: return
        for (i in 0 until screen.preferenceCount) {
            val cat = screen.getPreference(i) as? androidx.preference.PreferenceGroup ?: continue
            for (j in 0 until cat.preferenceCount) cat.getPreference(j).isEnabled = on
        }
    }

    private fun build() {
        val ctx = requireContext()
        val values = RankSettings.load()
        preferenceScreen = preferenceManager.createPreferenceScreen(ctx).apply {
            addCategory(getString(R.string.suzu_cat_long_sentence)) {
                addPreference(item(RankSettings.Field.Stick, values, R.string.suzu_rank_stick, R.string.suzu_rank_stick_summary))
                addPreference(item(RankSettings.Field.LongKeep, values, R.string.suzu_rank_long_keep, R.string.suzu_rank_long_keep_summary))
            }        }
        setEnabled(!SettingsDeploy.running.value)
    }

    private fun saveAndDeploy(next: Map<RankSettings.Field, Double>) {
        val ctx = requireContext()
        runCatching { RankSettings.save(next) }
            .onSuccess {
                val app = ctx.applicationContext
                SettingsDeploy.start(viewModel.rime) { ok ->
                    if (!ok) Toast.makeText(app, R.string.suzu_redeploy_failed, Toast.LENGTH_LONG).show()
                }
            }.onFailure { ctx.toast(ctx.getString(R.string.suzu_save_failed, it.message)) }
        build()
    }

    private fun item(
        field: RankSettings.Field,
        values: Map<RankSettings.Field, Double>,
        title: Int,
        summary: Int,
    ) = Preference(requireContext()).apply {
        isIconSpaceReserved = false
        isPersistent = false
        this.title = getString(title)
        this.summary = getString(summary, RankSettings.format(field, RankSettings.value(field, values)))
        setOnPreferenceClickListener {
            edit(field, values, title)
            true
        }
    }

    private fun edit(
        field: RankSettings.Field,
        values: Map<RankSettings.Field, Double>,
        title: Int,
    ) {
        val ctx = requireContext()
        val current = values[field]?.let { RankSettings.format(field, it) }.orEmpty()
        val hint = getString(
            R.string.suzu_rank_hint,
            RankSettings.format(field, field.def),
            RankSettings.format(field, field.min),
            RankSettings.format(field, field.max),
        )
        val input = LabeledField(ctx, getString(title), current, placeholder = hint)
        input.input.inputType = InputType.TYPE_CLASS_NUMBER or (if (field.integer) 0 else InputType.TYPE_NUMBER_FLAG_DECIMAL)
        // 留空表示恢复默认值
        fun parsed(): Double? = input.input.text.toString().let { if (it.isBlank()) field.def else RankSettings.parse(field, it) }
        ctx.settingsSheet(
            icon = "sort",
            title = getString(title),
            body = input.view,
            confirm = SheetButton(getString(R.string.suzu_save)) {
                val v = parsed() ?: return@SheetButton
                saveAndDeploy(values.toMutableMap().apply { put(field, v) })
            },
            cancel = getString(android.R.string.cancel),
            configureConfirm = { button ->
                fun refresh() {
                    button.isEnabled = parsed() != null
                }
                input.input.onTextChanged(::refresh)
                refresh()
            },
        ).show()
    }
}
