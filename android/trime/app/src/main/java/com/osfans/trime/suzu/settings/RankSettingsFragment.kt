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
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.doubleOrNull
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.put
import java.io.File
import java.util.Locale
import kotlin.math.roundToInt

/**
 * 排序与输入设置：读写交给共享核心 input-core/src/settings（[SettingsCore]），与桌面设置页共用字段表、
 * 默认值、校验和模糊音联动规则。覆盖值写在用户目录的 suzu_rank.yaml，核心运行时热重载；
 * 方案末尾仍以 suzu_rank:/patch? 引用，音对的拼写规则要重新部署才生效。
 */
object RankSettings {
    data class Reply(val code: Int, val body: String) {
        val ok get() = code == 0
    }

    /** 核心入口；JVM 测试里换成假实现 */
    interface Backend {
        fun describe(): Reply

        fun read(dir: String): Reply

        fun write(dir: String, changes: String): Reply
    }

    internal var backend: Backend = SettingsCore
        set(value) {
            field = value
            metaCache = null
        }

    /** Android 设置页用到的字段，键与核心字段表相同 */
    enum class Field(val path: String) {
        Stick("llm_rerank/unified/stick"),
        LongKeep("llm_rerank/long_sentence_keep"),
        /** 混合模式：0 关闭，1 仅大写开头，2 大小写（核心字段类型 choice，按整数读写） */
        MixedMode("llm_rerank/mixed_mode"),
        MixedAmbiguous("llm_rerank/mixed_ambiguous"),
        Typo("llm_rerank/typo"),
        LatticeAsync("llm_rerank/lattice_async"),
        EmojiDefer("emoji_defer_filter/min_position"),
        /** AI 模糊音增强开关。切换时核心只把预设扣分 3↔2 互换，自定扣分不变 */
        FuzzySwitch("llm_rerank/unified/fp"),
        /** 模糊音候选扣分（实际扣分，0–10） */
        FuzzyPenalty("suzu_ai/fuzzy_penalty"),
        NL("suzu_fuzzy/nl"),
        RL("suzu_fuzzy/rl"),
        FH("suzu_fuzzy/fh"),
    }

    enum class Type { Bool, Int, Float }

    data class Meta(val type: Type, val min: Double, val max: Double, val step: Double, val def: Double) {
        private val scale get() = if (step > 0) (1 / step).roundToInt().coerceAtLeast(1) else 1

        fun sliderProgress(value: Double): Int {
            val current = if (value.isFinite()) value.coerceIn(min, max) else def
            return ((current - min) * scale).roundToInt()
        }

        fun sliderValue(progress: Int): Double = min + progress.toDouble() / scale

        val maxProgress get() = sliderProgress(max)
    }

    private val json = Json { ignoreUnknownKeys = true }
    private var metaCache: Map<Field, Meta>? = null

    /** 核心字段表里的类型、范围与默认值 */
    val meta: Map<Field, Meta>
        @Synchronized get() = metaCache ?: parseMeta(backend.describe()).also { if (it.isNotEmpty()) metaCache = it }

    private fun parseMeta(r: Reply): Map<Field, Meta> {
        if (!r.ok) return emptyMap()
        val byPath = Field.entries.associateBy { it.path }
        val out = mutableMapOf<Field, Meta>()
        runCatching {
            for (e in json.parseToJsonElement(r.body).jsonArray) {
                val o = e.jsonObject
                val field = byPath[o["key"]?.jsonPrimitive?.content] ?: continue
                val type = when (o["type"]?.jsonPrimitive?.content) {
                    "bool" -> Type.Bool
                    "int", "choice" -> Type.Int
                    "float" -> Type.Float
                    else -> continue
                }
                val def = o["default"]?.jsonPrimitive?.let { it.booleanOrNull?.let { b -> if (b) 1.0 else 0.0 } ?: it.doubleOrNull } ?: 0.0
                fun num(k: String, d: Double) = o[k]?.jsonPrimitive?.doubleOrNull ?: d
                out[field] = Meta(type, num("min", 0.0), num("max", 1.0), num("step", 1.0), def)
            }
        }
        return out
    }

    private val initials = mapOf(Field.NL to "nl", Field.RL to "rl", Field.FH to "fh")
    val pairs = initials.mapValues { (_, pair) -> "${pair[0]} ↔ ${pair[1]}" }

    /** 当前值：覆盖值、编译产物、默认值依次取（核心决定）。开关为 1.0 / 0.0。读取失败时为空，取默认值 */
    fun load(dir: File = DataManager.userDataDir): Map<Field, Double> {
        val r = backend.read(dir.absolutePath)
        if (!r.ok) return emptyMap()
        val obj = runCatching { json.parseToJsonElement(r.body).jsonObject }.getOrNull() ?: return emptyMap()
        val out = mutableMapOf<Field, Double>()
        for (f in Field.entries) {
            val p = obj[f.path]?.jsonPrimitive ?: continue
            (p.booleanOrNull?.let { if (it) 1.0 else 0.0 } ?: p.doubleOrNull)?.let { out[f] = it }
        }
        return out
    }

    fun value(field: Field, values: Map<Field, Double>) = values[field] ?: meta[field]?.def ?: 0.0

    fun isOn(field: Field, values: Map<Field, Double>) = value(field, values) != 0.0

    /**
     * 只写给出的项，其余保持原样。校验或写入失败时抛出异常，消息是核心给的原因。
     * 返回拼写规则（生效的音对）是否变化，变了才需要重新部署。
     */
    fun save(changes: Map<Field, Double>, dir: File = DataManager.userDataDir): Boolean {
        val before = fuzzyPairs(load(dir))
        val body = buildJsonObject {
            for ((f, v) in changes) {
                when (meta[f]?.type) {
                    Type.Bool -> put(f.path, v != 0.0)
                    Type.Int -> put(f.path, v.roundToInt())
                    else -> put(f.path, v)
                }
            }
        }
        val r = backend.write(dir.absolutePath, body.toString())
        if (!r.ok) {
            val why = runCatching { (json.parseToJsonElement(r.body) as JsonObject).values.joinToString("，") { (it as JsonPrimitive).content } }
                .getOrNull()?.takeIf(String::isNotBlank)
            throw IllegalStateException(why ?: "error ${r.code}")
        }
        return before != fuzzyPairs(load(dir))
    }

    /** 实际写进拼写规则的音对：只在 AI 模糊音增强打开时生效（与核心写文件的规则一致） */
    fun fuzzyPairs(values: Map<Field, Double>): List<String> =
        if (!isOn(Field.FuzzySwitch, values)) emptyList()
        else initials.filterKeys { isOn(it, values) }.values.toList()

    fun format(field: Field, v: Double): String =
        when (meta[field]?.type) {
            Type.Bool -> if (v != 0.0) "true" else "false"
            Type.Int -> v.roundToInt().toString()
            else -> String.format(Locale.ROOT, "%.1f", v)
        }
}

class RankSettingsFragment : PaddingPreferenceFragment() {
    private var values = emptyMap<RankSettings.Field, Double>()
    private val items = mutableMapOf<RankSettings.Field, Preference>()

    override fun onCreatePreferences(
        savedInstanceState: Bundle?,
        rootKey: String?,
    ) {
        values = RankSettings.load()
        val stick = item(RankSettings.Field.Stick, R.string.suzu_rank_stick, R.string.suzu_rank_stick_summary)
        val longKeep = item(RankSettings.Field.LongKeep, R.string.suzu_rank_long_keep, R.string.suzu_rank_long_keep_summary)
        val penalty = item(RankSettings.Field.FuzzyPenalty, R.string.suzu_rank_fuzzy_penalty, R.string.suzu_rank_fuzzy_penalty_summary)
        val emojiDefer = item(RankSettings.Field.EmojiDefer, R.string.suzu_rank_emoji_defer, R.string.suzu_rank_emoji_defer_summary)
        preferenceScreen = preferenceManager.createPreferenceScreen(preferenceManager.context).apply {
            addCategory(R.string.suzu_cat_long_sentence) {
                addPreference(stick)
                addPreference(longKeep)
            }
            addCategory(R.string.suzu_fuzzy) {
                addPreference(penalty)
            }
            addCategory(R.string.suzu_cat_candidates) {
                addPreference(emojiDefer)
            }
        }
    }

    // “AI 与输入辅助”页切换模糊音增强会改扣分，回到本页时重新读取，不显示也不回写旧值
    override fun onResume() {
        super.onResume()
        values = RankSettings.load()
        for ((field, pref) in items) pref.summary = RankSettings.format(field, RankSettings.value(field, values))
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
        items[field] = this
        setOnPreferenceClickListener {
            val meta = RankSettings.meta[field] ?: return@setOnPreferenceClickListener true
            context.showDiscreteSliderSheet(
                title = getString(title),
                message = getString(description),
                progress = meta.sliderProgress(RankSettings.value(field, values)),
                maxProgress = meta.maxProgress,
                formatProgress = { RankSettings.format(field, meta.sliderValue(it)) },
                onConfirm = { save(this, field, meta.sliderValue(it)) },
                onDefault = { save(this, field, meta.def) },
            )
            true
        }
    }

    private fun save(preference: Preference, field: RankSettings.Field, value: Double) {
        if (value == RankSettings.value(field, values)) return
        runCatching { RankSettings.save(mapOf(field to value)) }.onFailure {
            val ctx = requireContext()
            ctx.toast(ctx.getString(R.string.suzu_save_failed, it.message))
            return
        }
        values = RankSettings.load()
        preference.summary = RankSettings.format(field, RankSettings.value(field, values))
    }
}
