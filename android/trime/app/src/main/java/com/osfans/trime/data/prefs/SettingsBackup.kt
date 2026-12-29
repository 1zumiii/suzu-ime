package com.osfans.trime.data.prefs

import android.content.Context
import android.content.SharedPreferences
import android.net.Uri
import android.os.Build
import androidx.preference.PreferenceManager
import com.osfans.trime.suzu.AppUpdater
import com.osfans.trime.suzu.SuzuFeatures
import com.osfans.trime.suzu.settings.EmojiCustom
import com.osfans.trime.suzu.settings.RankSettings
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.doubleOrNull
import kotlinx.serialization.json.intOrNull
import java.io.ByteArrayOutputStream
import kotlin.math.roundToInt

/**
 * 设置备份。格式与 Mac、Windows 设置应用相同（format "suzu-settings"）：
 * settings 是共享核心的设置字段（三端同一套，跟设备走的不带），candidate_mapping 是候选映射，
 * android 是本端独有的偏好（键盘、剪贴板等），只在 Android 之间导入。桌面端的备份照样能导入，本端没有的字段跳过。
 * 也能读旧版只有 {"version":1,"settings":{偏好}} 的备份。
 */
internal object SettingsBackup {
    private const val FORMAT = "suzu-settings"
    private const val PLATFORM = "android"
    private const val FORMAT_VERSION = 1
    private const val MAX_BYTES = 1024 * 1024

    data class Contents(
        /** 本端偏好（SharedPreferences） */
        val prefs: Map<String, Any> = emptyMap(),
        /** 共享核心的设置，键是字段路径，开关为 1.0 / 0.0 */
        val core: Map<String, Double> = emptyMap(),
        /** null：备份里没有候选映射，不动现有的 */
        val mapping: List<EmojiCustom.Entry>? = null,
    ) {
        val isEmpty get() = prefs.isEmpty() && core.isEmpty() && mapping == null
    }

    private data class Setting(val default: Any, val intRange: IntRange? = null)

    private fun settings(prefs: SharedPreferences): Map<String, Setting> = buildMap {
        val groups = listOf(
            AppPrefs.General(prefs),
            AppPrefs.Keyboard(prefs),
            AppPrefs.Clipboard(prefs),
            AppPrefs.Advanced(prefs),
        )
        for (group in groups) {
            val ui = group.preferenceDelegatesUi.associateBy { it.key }
            group.preferenceDelegates.forEach { (key, delegate) ->
                val range = when (val preference = ui[key]) {
                    is PreferenceDelegateUi.EditTextInt -> preference.min..preference.max
                    is PreferenceDelegateUi.SeekBarInt -> preference.min..preference.max
                    else -> null
                }
                put(key, Setting(delegate.defaultValue, range))
            }
        }
        // An imported launcher preference must not hide the new installation.
        remove(AppPrefs.Advanced.SHOW_APP_ICON)
        // 背景图不进备份，它的标记也不带
        remove(AppPrefs.Keyboard.BACKGROUND_IMAGE)
        // 正在用哪个预设由外观推得出来，见 StudioDraft.open
        remove(AppPrefs.Keyboard.ACTIVE_PRESET)
        put(AppUpdater.PREF_AUTO_CHECK, Setting(true))
        put(SuzuFeatures.AI_MASTER, Setting(true))
        SuzuFeatures.Feature.entries.forEach { put(it.key, Setting(true)) }
        put(SuzuFeatures.FIX_PAUSE_KEY, Setting(SuzuFeatures.FIX_PAUSE_DEFAULT, SuzuFeatures.FIX_PAUSE_MIN..SuzuFeatures.FIX_PAUSE_MAX))
    }

    private val legacyFeatureKeys get() = SuzuFeatures.Feature.entries.map { it.key }.toSet() + SuzuFeatures.FIX_PAUSE_KEY

    fun values(prefs: SharedPreferences, includeDefaults: Boolean = false): Map<String, Any> {
        val stored = prefs.all
        return settings(prefs).mapNotNull { (key, setting) ->
            val value = stored[key]?.toPrimitive()?.let { setting.read(it) }
            val default = setting.default
            (value ?: (if (includeDefaults) (default as? Enum<*>)?.name ?: default else null))
                ?.let { key to it }
        }.toMap()
    }

    fun export(context: Context, uri: Uri) {
        // 功能开关已搬进共享设置，偏好里的旧键只用来读旧备份，导出时不带（否则导入时会用默认值盖掉共享设置）
        val prefs = values(PreferenceManager.getDefaultSharedPreferences(context), includeDefaults = true)
            .filterKeys { it !in legacyFeatureKeys }
            .mapValues { (_, value) -> requireNotNull(value.toPrimitive()) }
        val bytes = encode(prefs, coreValues(), EmojiCustom.load()).toByteArray(Charsets.UTF_8)
        require(bytes.size <= MAX_BYTES)
        requireNotNull(context.contentResolver.openOutputStream(uri, "wt")).use { it.write(bytes) }
    }

    /** 共享设置里要备份的字段：本端有、不跟设备走 */
    internal fun coreValues(): Map<String, JsonPrimitive> {
        val all = RankSettings.loadAll()
        return RankSettings.fields.filter { !it.device }.mapNotNull { info ->
            val v = all[info.key] ?: info.meta.def
            info.key to when (info.meta.type) {
                RankSettings.Type.Bool -> JsonPrimitive(v != 0.0)
                RankSettings.Type.Int -> JsonPrimitive(v.roundToInt())
                RankSettings.Type.Float -> JsonPrimitive(v)
            }
        }.toMap()
    }

    internal fun encode(
        prefs: Map<String, JsonPrimitive>,
        core: Map<String, JsonPrimitive>,
        mapping: List<EmojiCustom.Entry>,
    ): String =
        JsonObject(
            mapOf(
                "format" to JsonPrimitive(FORMAT),
                "version" to JsonPrimitive(FORMAT_VERSION),
                "platform" to JsonPrimitive(PLATFORM),
                "settings" to JsonObject(core),
                "candidate_mapping" to JsonArray(mapping.map {
                    JsonObject(mapOf("key" to JsonPrimitive(it.key), "candidates" to JsonPrimitive(it.emoji)))
                }),
                PLATFORM to JsonObject(prefs),
            ),
        ).toString()

    fun read(context: Context, uri: Uri): Contents {
        val bytes = requireNotNull(context.contentResolver.openInputStream(uri)).use { input ->
            val output = ByteArrayOutputStream()
            val buffer = ByteArray(8192)
            while (true) {
                val count = input.read(buffer)
                if (count == -1) break
                require(output.size() + count <= MAX_BYTES)
                output.write(buffer, 0, count)
            }
            output.toByteArray()
        }
        return parse(bytes.toString(Charsets.UTF_8), PreferenceManager.getDefaultSharedPreferences(context))
    }

    internal fun parse(text: String, prefs: SharedPreferences): Contents {
        val backup = Json.parseToJsonElement(text) as? JsonObject
            ?: throw IllegalArgumentException("Invalid Suzu settings backup")
        val version = backup["version"] as? JsonPrimitive
        require(version != null && !version.isString && version.intOrNull == FORMAT_VERSION)
        val rules = settings(prefs)
        // 单个值不合法（如跨版本改了取值范围）只跳过这一项，和 apply() 一致，不让整份备份作废
        fun readPrefs(o: JsonObject?) = o.orEmpty().mapNotNull { (key, value) ->
            if (key == AppPrefs.Keyboard.LEGACY_KEY_BACKGROUND && AppPrefs.Keyboard.KEY_OPACITY !in o.orEmpty()) {
                return@mapNotNull opacityOfLegacy((value as? JsonPrimitive)?.booleanOrNull)
            }
            val rule = rules[key] ?: return@mapNotNull null
            val read = (value as? JsonPrimitive)?.let { rule.read(it) } ?: return@mapNotNull null
            key to read
        }.toMap()
        val format = (backup["format"] as? JsonPrimitive)?.takeIf { it.isString }?.content
        if (format == null) {
            // 旧版 Android 备份：settings 里是偏好
            val values = backup["settings"] as? JsonObject ?: throw IllegalArgumentException("Missing Suzu settings")
            return Contents(prefs = readPrefs(values))
        }
        require(format == FORMAT)
        val settings = backup["settings"] as? JsonObject ?: throw IllegalArgumentException("Missing Suzu settings")
        // 只收本端有、不跟设备走的数值字段；快捷键等本端没有的字段跳过
        val fields = RankSettings.fields.filter { !it.device }.associateBy { it.key }
        val core = settings.mapNotNull { (key, value) ->
            val info = fields[key] ?: return@mapNotNull null
            val p = value as? JsonPrimitive ?: return@mapNotNull null
            if (p.isString) return@mapNotNull null
            val v = p.booleanOrNull?.let { if (it) 1.0 else 0.0 } ?: p.doubleOrNull ?: return@mapNotNull null
            if (info.meta.type != RankSettings.Type.Bool && (v < info.meta.min || v > info.meta.max)) return@mapNotNull null
            key to v
        }.toMap()
        val mapping = (backup["candidate_mapping"] as? JsonArray)?.mapNotNull { row ->
            val o = row as? JsonObject ?: return@mapNotNull null
            val k = (o["key"] as? JsonPrimitive)?.takeIf { it.isString }?.content?.let(EmojiCustom::normalizeKey)
            val c = (o["candidates"] as? JsonPrimitive)?.takeIf { it.isString }?.content?.let(EmojiCustom::normalizeEmoji)
            if (k != null && c != null) EmojiCustom.Entry(k, c) else null
        }
        val platform = (backup["platform"] as? JsonPrimitive)?.content
        val own = if (platform == PLATFORM) readPrefs(backup[PLATFORM] as? JsonObject) else emptyMap()
        return Contents(own, core, mapping)
    }

    /** 导入整份备份：偏好、共享设置、候选映射。共享设置一次写不进去时逐项写，跳过核心不收的项 */
    fun apply(context: Context, contents: Contents): Boolean {
        var ok = contents.prefs.isEmpty() || apply(context, contents.prefs, replace = true)
        if (contents.core.isNotEmpty()) {
            val whole = runCatching { RankSettings.saveAll(contents.core) }
            if (whole.isFailure) {
                for ((k, v) in contents.core) runCatching { RankSettings.saveAll(mapOf(k to v)) }
            }
        }
        contents.mapping?.let { ok = runCatching { EmojiCustom.save(it) }.isSuccess && ok }
        return ok
    }

    fun apply(context: Context, values: Map<String, Any>, replace: Boolean): Boolean {
        val prefs = PreferenceManager.getDefaultSharedPreferences(context)
        val editor = prefs.edit()
        val rules = settings(prefs)
        val legacy = values[AppPrefs.Keyboard.LEGACY_KEY_BACKGROUND]
            ?.takeIf { AppPrefs.Keyboard.KEY_OPACITY !in values }?.let { opacityOfLegacy(it as? Boolean) }
        for ((key, raw) in values + listOfNotNull(legacy)) {
            if (!replace && prefs.contains(key)) continue
            val rule = rules[key] ?: continue
            val value = raw.toPrimitive()?.let { rule.read(it) } ?: continue
            when (value) {
                is Boolean -> editor.putBoolean(key, value)
                is Int -> editor.putInt(key, value)
                is String -> editor.putString(key, value)
            }
        }
        if (!editor.commit()) return false
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) AppPrefs.defaultInstance().syncToDeviceEncryptedStorage()
        // 旧备份或旧包迁移带来的功能开关写在偏好里，搬进共享设置
        runCatching { SuzuFeatures.migrateLegacy(prefs) }
        return true
    }

    /** 旧的“按键背景”开关换成按键不透明度 */
    private fun opacityOfLegacy(shown: Boolean?): Pair<String, Int>? =
        shown?.let { AppPrefs.Keyboard.KEY_OPACITY to if (it) 100 else 0 }

    private fun Any.toPrimitive(): JsonPrimitive? = when (this) {
        is Boolean -> JsonPrimitive(this)
        is Int -> JsonPrimitive(this)
        is String -> JsonPrimitive(this)
        else -> null
    }

    private fun Setting.read(value: JsonPrimitive): Any? = when (default) {
        is Boolean -> value.booleanOrNull?.takeUnless { value.isString }
        is Int -> value.intOrNull?.takeIf { !value.isString && (intRange == null || it in intRange) }
        is Enum<*> -> value.content.takeIf { name ->
            value.isString && default.declaringJavaClass.enumConstants.orEmpty().any { it.name == name }
        }
        is String -> value.content.takeIf { value.isString }
        else -> null
    }
}
