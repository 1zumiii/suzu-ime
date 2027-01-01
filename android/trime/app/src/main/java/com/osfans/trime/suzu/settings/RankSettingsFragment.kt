/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import android.os.Bundle
import androidx.preference.Preference
import androidx.preference.SwitchPreferenceCompat
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.osfans.trime.R
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.ui.common.PaddingPreferenceFragment
import com.osfans.trime.ui.common.showDiscreteSliderSheet
import com.osfans.trime.util.addCategory
import com.osfans.trime.util.toast
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonNull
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
            infoCache = null
            cache = null
        }

    /** Android 设置页用到的字段，键与核心字段表相同 */
    enum class Field(val path: String) {
        Stick("llm_rerank/unified/stick"),
        LongKeep("llm_rerank/long_sentence_keep"),
        Typo("llm_rerank/typo"),
        LatticeAsync("llm_rerank/lattice_async"),
        EmojiDefer("emoji_defer_filter/min_position"),
        /** AI 模糊音增强开关 */
        FuzzySwitch("llm_rerank/unified/fp"),
        NL("suzu_fuzzy/nl"),
        RL("suzu_fuzzy/rl"),
        FH("suzu_fuzzy/fh"),
        // “AI 与输入辅助”页的开关，三端共用（旧版存在 SharedPreferences，见 [SuzuFeatures.migrateLegacy]）
        Generate("llm_rerank/generate"),
        FixHint("suzu_fix/hint"),
        /** 选错修正提示的停顿时间（秒） */
        FixPause("suzu_fix/hint_pause"),
        CursorSwap("suzu_fix/cursor_swap"),
        /** 联想（试验，只在 Android） */
        Predict("suzu_fix/predict"),
        /** 动态个人词汇系统，开关在“个人词汇系统”页 */
        Phrases("suzu_personal/phrases"),
        Recent("suzu_personal/recent"),
        Pairs("suzu_personal/pairs"),
        Corr("suzu_personal/corr"),
    }

    /** 核心字段表的一项。[options] 非空时是下拉选项（取值为下标）；[device] 为 true 时跟设备走，备份与同步不带 */
    data class Info(
        val key: String,
        val group: String,
        val label: String,
        val help: String,
        val meta: Meta,
        val options: List<String> = emptyList(),
        val optionHelp: List<String> = emptyList(),
        val device: Boolean = false,
        /** 输入工具的触发词示例 */
        val keys: List<String> = emptyList(),
        /** 有它时核心存的是这里的字符串，与 [options] 一一对应；本端仍按下标读写 */
        val values: List<String> = emptyList(),
    )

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
    private var infoCache: List<Info>? = null

    /** 核心字段表里本端有的全部字段（Android 构建不含快捷键等桌面端字段），按核心的顺序。快捷键这类非数值字段不在其中 */
    val fields: List<Info>
        @Synchronized get() = infoCache ?: parseInfo(backend.describe()).also { if (it.isNotEmpty()) infoCache = it }

    /** 核心字段表里的类型、范围与默认值 */
    val meta: Map<Field, Meta>
        @Synchronized get() = metaCache ?: run {
            val byKey = fields.associateBy { it.key }
            Field.entries.mapNotNull { f -> byKey[f.path]?.let { f to it.meta } }.toMap()
        }.also { if (it.isNotEmpty()) metaCache = it }

    /** 装的形码方案可能变了，下次重新读字段表 */
    @Synchronized
    fun reloadFields() {
        metaCache = null
        infoCache = null
    }

    private fun parseInfo(r: Reply): List<Info> {
        if (!r.ok) return emptyList()
        val out = mutableListOf<Info>()
        runCatching {
            for (e in json.parseToJsonElement(r.body).jsonArray) {
                val o = e.jsonObject
                val key = o["key"]?.jsonPrimitive?.content ?: continue
                val type = when (o["type"]?.jsonPrimitive?.content) {
                    "bool" -> Type.Bool
                    "int", "choice" -> Type.Int
                    "float" -> Type.Float
                    else -> continue
                }
                val def = o["default"]?.jsonPrimitive?.let { it.booleanOrNull?.let { b -> if (b) 1.0 else 0.0 } ?: it.doubleOrNull } ?: 0.0
                fun num(k: String, d: Double) = o[k]?.jsonPrimitive?.doubleOrNull ?: d
                fun text(k: String) = o[k]?.jsonPrimitive?.content.orEmpty()
                fun list(k: String) = runCatching { o[k]?.jsonArray?.map { it.jsonPrimitive.content } }.getOrNull().orEmpty()
                out += Info(
                    key = key,
                    group = text("group"),
                    label = text("label"),
                    help = text("help"),
                    meta = Meta(type, num("min", 0.0), num("max", 1.0), num("step", 1.0), def),
                    options = list("options"),
                    optionHelp = list("option_help"),
                    device = o["device"]?.jsonPrimitive?.booleanOrNull == true,
                    keys = list("keys"),
                    values = list("values"),
                )
            }
        }
        return out
    }

    private val initials = mapOf(Field.NL to "nl", Field.RL to "rl", Field.FH to "fh")
    val pairs = initials.mapValues { (_, pair) -> "${pair[0]} ↔ ${pair[1]}" }

    /** 当前值：覆盖值、编译产物、默认值依次取（核心决定）。开关为 1.0 / 0.0。读取失败时为空，取默认值 */
    fun load(dir: File = DataManager.userDataDir): Map<Field, Double> {
        val all = loadAll(dir)
        return Field.entries.mapNotNull { f -> all[f.path]?.let { f to it } }.toMap()
    }

    /** 全部字段的当前值，键是核心字段表的路径。开关为 1.0 / 0.0，选项为下标；快捷键等非数值字段不在其中 */
    fun loadAll(dir: File = DataManager.userDataDir): Map<String, Double> {
        val r = backend.read(dir.absolutePath)
        if (!r.ok) return emptyMap()
        val obj = runCatching { json.parseToJsonElement(r.body).jsonObject }.getOrNull() ?: return emptyMap()
        val out = mutableMapOf<String, Double>()
        val names = fields.filter { it.values.isNotEmpty() }.associate { it.key to it.values }
        for ((k, e) in obj) {
            val p = e as? JsonPrimitive ?: continue
            if (p.isString) {
                names[k]?.let { out[k] = it.indexOf(p.content).coerceAtLeast(0).toDouble() }
                continue
            }
            (p.booleanOrNull?.let { if (it) 1.0 else 0.0 } ?: p.doubleOrNull)?.let { out[k] = it }
        }
        return out
    }

    // 按键路径上读开关（选错修正提示、光标换词）：覆盖值文件没变就用缓存，不每次进 JNI
    private var cache: Map<Field, Double>? = null
    private var cacheStamp = Long.MIN_VALUE

    @Synchronized
    fun cached(field: Field, dir: File = DataManager.userDataDir): Double {
        val stamp = dir.resolve(OVERRIDE_FILE).lastModified() xor dir.resolve(EFFECTIVE_FILE).lastModified()
        val values = cache?.takeIf { stamp == cacheStamp } ?: load(dir).also {
            cache = it
            cacheStamp = stamp
        }
        return value(field, values)
    }

    @Synchronized
    private fun dropCache() {
        cache = null
    }

    private const val OVERRIDE_FILE = "suzu_rank.yaml"
    private const val EFFECTIVE_FILE = "build/suzu.schema.yaml"

    fun value(field: Field, values: Map<Field, Double>) = values[field] ?: meta[field]?.def ?: 0.0

    fun isOn(field: Field, values: Map<Field, Double>) = value(field, values) != 0.0

    /**
     * 只写给出的项，其余保持原样。校验或写入失败时抛出异常，消息是核心给的原因。
     * 返回拼写规则（生效的音对）是否变化，变了才需要重新部署。
     */
    fun save(changes: Map<Field, Double>, dir: File = DataManager.userDataDir): Boolean =
        saveAll(changes.mapKeys { it.key.path }, dir)

    /** 按路径写入，规则同 [save]。值为 null 表示删掉覆盖值（回到默认） */
    fun saveAll(changes: Map<String, Double?>, dir: File = DataManager.userDataDir): Boolean {
        val before = fuzzyPairs(load(dir))
        val types = fields.associate { it.key to it.meta.type }
        val names = fields.filter { it.values.isNotEmpty() }.associate { it.key to it.values }
        val body = buildJsonObject {
            for ((k, v) in changes) {
                when {
                    v == null -> put(k, JsonNull)
                    k in names -> put(k, names.getValue(k).getOrElse(v.roundToInt()) { "" })
                    types[k] == Type.Bool -> put(k, v != 0.0)
                    types[k] == Type.Int -> put(k, v.roundToInt())
                    else -> put(k, v)
                }
            }
        }
        val r = backend.write(dir.absolutePath, body.toString())
        dropCache()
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

    fun format(field: Field, v: Double): String = format(meta[field]?.type, v)

    fun format(type: Type?, v: Double): String =
        when (type) {
            Type.Bool -> if (v != 0.0) "true" else "false"
            Type.Int -> v.roundToInt().toString()
            else -> String.format(Locale.ROOT, "%.1f", v)
        }
}

class RankSettingsFragment : PaddingPreferenceFragment() {
    private var values = emptyMap<RankSettings.Field, Double>()
    private val items = mutableMapOf<RankSettings.Field, Preference>()
    // 核心字段表里其余的字段：按核心的分组自动列出，与桌面设置页同一套字段
    private var all = emptyMap<String, Double>()
    private val extras = mutableMapOf<RankSettings.Info, Preference>()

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
            all = RankSettings.loadAll()
            val shown = RankSettings.Field.entries.map { it.path }.toSet()
            // 拼音方式与“双拼显示按键字母”放在“输入功能”页最上面（ShuangpinPrefs），这里不再列出
            val pinyin = setOf(ShuangpinPrefs.KEY, ShuangpinPrefs.KEY_RAW)
            RankSettings.fields.filter { it.key !in shown && !it.device && it.key !in pinyin && it.group != InputTools.GROUP }.groupBy { it.group }.forEach { (group, infos) ->
                addCategory(group) { infos.forEach { addPreference(extra(it)) } }
            }
        }
    }

    private fun current(info: RankSettings.Info) = all[info.key] ?: info.meta.def

    private fun extraSummary(info: RankSettings.Info): String {
        val v = current(info)
        if (info.options.isNotEmpty()) {
            val i = v.roundToInt()
            val name = info.options.getOrNull(i).orEmpty()
            val help = info.optionHelp.getOrNull(i)?.substringAfter('：')?.takeIf { it.isNotBlank() } ?: info.help
            return listOf(name, help).filter { it.isNotBlank() }.joinToString("\n")
        }
        return "${RankSettings.format(info.meta.type, v)}\n${info.help}".trim()
    }

    private fun extra(info: RankSettings.Info): Preference {
        val ctx = preferenceManager.context
        val pref: Preference =
            if (info.meta.type == RankSettings.Type.Bool && info.options.isEmpty()) {
                SwitchPreferenceCompat(ctx).apply {
                    isChecked = current(info) != 0.0
                    summary = info.help
                    setOnPreferenceChangeListener { _, v ->
                        saveExtra(info, if (v as Boolean) 1.0 else 0.0)
                        false // 以写入后的实际值为准
                    }
                }
            } else {
                Preference(ctx).apply {
                    summary = extraSummary(info)
                    setOnPreferenceClickListener {
                        if (info.options.isNotEmpty()) pickOption(info) else slide(info)
                        true
                    }
                }
            }
        pref.title = info.label
        pref.isIconSpaceReserved = false
        pref.isSingleLineTitle = false
        pref.isPersistent = false
        extras[info] = pref
        return pref
    }

    private fun pickOption(info: RankSettings.Info) {
        MaterialAlertDialogBuilder(requireContext())
            .setTitle(info.label)
            .setSingleChoiceItems(info.options.toTypedArray(), current(info).roundToInt()) { d, which ->
                saveExtra(info, which.toDouble())
                d.dismiss()
            }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    private fun slide(info: RankSettings.Info) {
        val meta = info.meta
        requireContext().showDiscreteSliderSheet(
            title = info.label,
            message = info.help,
            progress = meta.sliderProgress(current(info)),
            maxProgress = meta.maxProgress,
            formatProgress = { RankSettings.format(meta.type, meta.sliderValue(it)) },
            onConfirm = { saveExtra(info, meta.sliderValue(it)) },
            onDefault = { saveExtra(info, null) },
            parseInput = { text -> text.trim().toDoubleOrNull()?.let { meta.sliderProgress(it) } },
        )
    }

    private fun saveExtra(info: RankSettings.Info, value: Double?) {
        if (value != null && value == current(info)) return
        runCatching { RankSettings.saveAll(mapOf(info.key to value)) }.onFailure {
            val ctx = requireContext()
            ctx.toast(ctx.getString(R.string.suzu_save_failed, it.message))
        }
        refreshExtras()
    }

    private fun refreshExtras() {
        all = RankSettings.loadAll()
        for ((info, pref) in extras) {
            if (pref is SwitchPreferenceCompat) pref.isChecked = current(info) != 0.0 else pref.summary = extraSummary(info)
        }
    }

    // 从别的页回来时重新读取，不显示也不回写旧值
    override fun onResume() {
        super.onResume()
        values = RankSettings.load()
        for ((field, pref) in items) pref.summary = RankSettings.format(field, RankSettings.value(field, values))
        refreshExtras()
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
                parseInput = { text -> text.trim().toDoubleOrNull()?.let { meta.sliderProgress(it) } },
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
