/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import android.os.Bundle
import androidx.preference.Preference
import com.osfans.trime.R
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.ui.common.PaddingPreferenceFragment
import com.osfans.trime.ui.common.showDiscreteSliderSheet
import com.osfans.trime.util.addCategory
import com.osfans.trime.util.toast
import java.io.File
import java.util.Locale
import kotlin.math.roundToInt

/**
 * 排序参数：写进用户目录的 suzu_rank.yaml，核心运行时热重载，无需重新部署；
 * 方案末尾仍以 suzu_rank:/patch? 引用以兼容下次部署。
 * 没写的项用默认值，与桌面设置页的同名字段一致（input-core settings.cpp、rime-suzu suzu_settings.py）。
 */
object RankSettings {
    const val FILE = "suzu_rank.yaml"

    /** [bool] 为开关：值 1.0 为开、0.0 为关，文件里写 true / false */
    enum class Field(val path: String, val min: Double, val max: Double, val def: Double, val integer: Boolean, val bool: Boolean = false) {
        Stick("llm_rerank/unified/stick", 0.0, 5.0, 1.5, false),
        LongKeep("llm_rerank/long_sentence_keep", 0.0, 10.0, 2.0, true),
        MixedAmbiguous("llm_rerank/mixed_ambiguous", 0.0, 1.0, 0.0, true, bool = true),
        Typo("llm_rerank/typo", 0.0, 1.0, 1.0, true, bool = true),
        LatticeAsync("llm_rerank/lattice_async", 0.0, 1.0, 1.0, true, bool = true),
        EmojiDefer("emoji_defer_filter/min_position", 0.0, 20.0, 5.0, true),
        FuzzyPenalty("llm_rerank/unified/fp", 2.0, 3.0, 3.0, true),
        NL("suzu_fuzzy/nl", 0.0, 1.0, 0.0, true, bool = true),
        RL("suzu_fuzzy/rl", 0.0, 1.0, 0.0, true, bool = true),
        FH("suzu_fuzzy/fh", 0.0, 1.0, 0.0, true, bool = true),

        ;

        private val sliderScale get() = if (integer) 1 else 10

        fun sliderProgress(value: Double): Int {
            val current = if (value.isFinite()) value.coerceIn(min, max) else def
            return ((current - min) * sliderScale).roundToInt()
        }

        fun sliderValue(progress: Int): Double = min + progress.toDouble() / sliderScale
    }

    private val initials = mapOf(Field.NL to "nl", Field.RL to "rl", Field.FH to "fh")
    val pairs = initials.mapValues { (_, pair) -> "${pair[0]} ↔ ${pair[1]}" }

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

    /** 首次设置时不覆盖自定义方案的其他排序参数。返回拼写规则是否变化，变了才需要重新部署。 */
    fun saveFuzzy(changes: Map<Field, Double>, dir: File = DataManager.userDataDir): Boolean {
        val old = load(dir)
        val next = old + changes
        write(next, dir)
        return fuzzyPairs(old) != fuzzyPairs(next)
    }

    /** 实际写进拼写规则的音对：只在 AI 模糊音增强打开时生效。 */
    fun fuzzyPairs(values: Map<Field, Double>): List<String> =
        if (value(Field.FuzzyPenalty, values) != 2.0) emptyList()
        else initials.filterKeys { value(it, values) == 1.0 }.values.toList()

    /** 保留旧排序页显式写入默认值的行为，覆盖上次部署编进方案的旧值。 */
    fun save(values: Map<Field, Double>, dir: File = DataManager.userDataDir) {
        val defaults = Field.entries.filter { it != Field.FuzzyPenalty && it !in pairs }.associateWith { it.def }
        write(defaults + values, dir)
    }

    private fun write(values: Map<Field, Double>, dir: File) {
        val f = dir.resolve(FILE)
        val text = buildString {
            append("# Suzu 排序参数，由设置页写入\npatch:\n")
            for (field in Field.entries) {
                val v = values[field] ?: continue
                val raw = if (field == Field.FuzzyPenalty && v != 2.0 && v != 3.0) v.toString() else format(field, v)
                append("  ${field.path}: $raw\n")
            }
            // 与 input-core/settings 相同，先从 l 派生，避免 n、r 间接互转。
            val enabled = fuzzyPairs(values)
            if (enabled.isNotEmpty()) {
                append("  speller/algebra/+:\n")
                for (pair in enabled) append("    - derive/^${pair[1]}/${pair[0]}/\n")
                for (pair in enabled) append("    - derive/^${pair[0]}/${pair[1]}/\n")
            }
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
    private var values = emptyMap<RankSettings.Field, Double>()

    override fun onCreatePreferences(
        savedInstanceState: Bundle?,
        rootKey: String?,
    ) {
        values = RankSettings.load()
        val stick = item(RankSettings.Field.Stick, R.string.suzu_rank_stick, R.string.suzu_rank_stick_summary)
        val longKeep = item(RankSettings.Field.LongKeep, R.string.suzu_rank_long_keep, R.string.suzu_rank_long_keep_summary)
        val emojiDefer = item(RankSettings.Field.EmojiDefer, R.string.suzu_rank_emoji_defer, R.string.suzu_rank_emoji_defer_summary)
        preferenceScreen = preferenceManager.createPreferenceScreen(preferenceManager.context).apply {
            addCategory(R.string.suzu_cat_long_sentence) {
                addPreference(stick)
                addPreference(longKeep)
            }
            addCategory(R.string.suzu_cat_candidates) {
                addPreference(emojiDefer)
            }
        }
    }

    private fun item(
        field: RankSettings.Field,
        title: Int,
        description: Int,
    ) = Preference(preferenceManager.context).apply {
        setTitle(title)
        summary = RankSettings.format(field, RankSettings.value(field, values))
        isIconSpaceReserved = false
        isSingleLineTitle = false
        isPersistent = false
        setOnPreferenceClickListener {
            context.showDiscreteSliderSheet(
                title = getString(title),
                message = getString(description),
                progress = field.sliderProgress(RankSettings.value(field, values)),
                maxProgress = field.sliderProgress(field.max),
                formatProgress = { RankSettings.format(field, field.sliderValue(it)) },
                onConfirm = { save(this, field, field.sliderValue(it)) },
                onDefault = { save(this, field, field.def) },
            )
            true
        }
    }

    private fun save(preference: Preference, field: RankSettings.Field, value: Double) {
        if (value == RankSettings.value(field, values)) return
        val next = values + (field to value)
        runCatching { RankSettings.save(next) }.onFailure {
            val ctx = requireContext()
            ctx.toast(ctx.getString(R.string.suzu_save_failed, it.message))
            return
        }
        values = next
        preference.summary = RankSettings.format(field, value)
    }
}
