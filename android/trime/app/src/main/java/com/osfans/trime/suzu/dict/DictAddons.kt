/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.dict

import com.osfans.trime.R
import com.osfans.trime.core.RimeApi
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.suzu.SuzuAssets
import com.osfans.trime.util.appContext
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.JsonPrimitive
import timber.log.Timber
import java.io.File
import kotlin.math.roundToLong

/** 附加词库的纯文本处理，和文件、网络无关 */
object AddonRules {
    /** 0.7～1.3 版把附加词库放在这里，经主词典的 import_tables 导入；1.4 起迁进词库核心 */
    const val LEGACY_DIR = "suzu_addons"

    /** 比词库包的中位权重略低，常用词不会被挤下去，AI 仍可按上文把它们排上来 */
    const val WEIGHT = 10

    private const val MAX_CHARS = 8
    private val CODE = Regex("[a-z]+( [a-z]+)*")
    private val INPUT_WEIGHT = Regex("[0-9]{1,12}(\\.[0-9]{1,8})?")

    /** 单字、过长的条目和“啊啊啊”这类同字重复的条目没有输入价值 */
    fun keepWord(word: String): Boolean {
        val count = word.codePointCount(0, word.length)
        if (count !in 2..MAX_CHARS) return false
        return word.codePoints().distinct().count() > 1
    }

    /** 权重写成整数（核心只认整数）；正数不舍成 0 */
    fun roundWeight(w: Double): String {
        val r = w.roundToLong()
        return (if (w > 0 && r < 1) 1 else r).toString()
    }

    /** 把上游词表整理成 Rime 词典，按名录保留有效原权重或统一权重（白霜的量级） */
    fun convert(id: String, source: Sequence<String>, preserveWeight: Boolean = false): Sequence<String> = sequence {
        yield("# 由 App 从上游词表生成")
        yield("---")
        yield("name: $id")
        yield("version: \"1\"")
        yield("sort: by_weight")
        yield("...")
        var inBody = false
        for (line in source) {
            if (!inBody) {
                inBody = line.startsWith("...")
                continue
            }
            val fields = line.split('\t')
            if (fields.size < 2 || line.startsWith("#")) continue
            val weight = if (preserveWeight) {
                fields.getOrNull(2)?.trim()?.takeIf(INPUT_WEIGHT::matches)?.toDouble()?.let(::roundWeight) ?: continue
            } else {
                WEIGHT.toString()
            }
            if (keepWord(fields[0]) && CODE.matches(fields[1])) yield("${fields[0]}\t${fields[1]}\t$weight")
        }
    }

    /** 旧版附加词库文件（基准尺度）交给核心前：去掉尺度标记，权重取整 */
    fun normalizeLegacy(source: Sequence<String>): Sequence<String> = sequence {
        var body = false
        for (line in source) {
            if (!body) {
                body = line.startsWith("...")
                if (!line.startsWith("# scale: ")) yield(line)
                continue
            }
            val fields = line.split('\t')
            val w = fields.getOrNull(2)?.trim()?.toDoubleOrNull()
            yield(if (fields.size >= 3 && w != null && !line.startsWith("#")) "${fields[0]}\t${fields[1]}\t${roundWeight(w)}" else line)
        }
    }

    /** 启用的旧版附加词库加进主词典的导入列表（只在迁移失败、旧目录还在时用） */
    fun composeMainDict(main: String, addons: List<String>): String {
        if (addons.isEmpty()) return main
        val lines = addons.joinToString("") { "  - $LEGACY_DIR/$it\n" }
        check("import_tables:\n" in main) { appContext.getString(R.string.suzu_dict_config_incomplete) }
        return main.replaceFirst("import_tables:\n", "import_tables:\n$lines")
    }
}

/**
 * 名录里的附加词库（萌娘百科、口语句式）。和导入的外部词库一样由词库核心管理，用名录里的 id，
 * 按原权重（mode=source，白霜的量级，换用别的词库包时由核心换算）合并；主词库已有、权重不低的同词同码不再加入。
 */
object DictAddons {
    fun options(): List<DictAddon> = DictCatalog.current.addons

    /** 名录里的 id：词库页把它们放在内置词库分组，不算外部词库 */
    fun isAddonId(id: String) = DictCatalog.current.addons.any { it.id == id } || DictCatalog.builtinAddon(id) != null

    fun installed(listing: DictCore.Listing, addon: DictAddon) = listing.dicts.firstOrNull { it.id == addon.id }

    /** 开关一个附加词库：没下载过就先下载、导入；关掉只停用，文件留在词库核心里 */
    suspend fun setEnabled(rime: RimeApi, addon: DictAddon, enabled: Boolean, stage: (String, Int?) -> Unit) {
        val existing = withContext(Dispatchers.IO) { installed(DictCore.listing(), addon) }
        if (existing != null) {
            if (existing.enabled == enabled) return
            val r = withContext(Dispatchers.IO) { DictCore.update(addon.id, "{\"enabled\":$enabled}") }
            check(r.ok) { UserDicts.describe(DictCore.errorOf(r)) ?: appContext.getString(R.string.suzu_dict_save_failed) }
        } else {
            if (!enabled) return
            val remote = addon.remote ?: error(appContext.getString(R.string.suzu_addon_no_remote))
            stage(appContext.getString(R.string.suzu_downloading_addon, addon.title), 0)
            install(addon) { done ->
                stage(appContext.getString(R.string.suzu_downloading_addon, addon.title), (done * 100 / remote.size).toInt().coerceIn(0, 100))
            }
        }
        stage(appContext.getString(R.string.suzu_compiling_dict), null)
        UserDicts.deploy(rime)
    }

    /** 删除已关闭的附加词库；开着的不删 */
    fun delete(addon: DictAddon): Boolean {
        val dict = installed(DictCore.listing(), addon) ?: return false
        return !dict.enabled && DictCore.update(addon.id, "{\"delete\":true}").ok
    }

    private suspend fun install(addon: DictAddon, progress: (Long) -> Unit) = withContext(Dispatchers.IO) {
        val remote = requireNotNull(addon.remote)
        val dir = File(appContext.cacheDir, "suzu-addon-${addon.id}").apply { mkdirs() }
        val source = File(dir, "${remote.sha256.take(12)}.source")
        val converted = File(dir, "${addon.id}.dict.yaml")
        try {
            SuzuAssets.download(remote, source, dictionary = true) { progress(it) }
            var hasEntries = false
            source.useLines { lines ->
                converted.bufferedWriter().use { out ->
                    AddonRules.convert(addon.id, lines, addon.preserveWeight).forEach {
                        hasEntries = hasEntries || '\t' in it
                        out.write(it)
                        out.write("\n")
                    }
                }
            }
            check(hasEntries) { appContext.getString(R.string.suzu_addon_no_entries) }
            importFile(converted, addon.id, addon.title, enabled = true)
        } finally {
            dir.deleteRecursively()
        }
    }

    /** 整理好的附加词库文件交给核心，固定 id、按原权重合并 */
    private fun importFile(file: File, id: String, name: String, enabled: Boolean) {
        val p = DictCore.preview(file.absolutePath)
        val preview = DictCore.parsePreview(p)
        check(p.ok && preview != null) { UserDicts.describe(DictCore.errorOf(p)) ?: appContext.getString(R.string.suzu_dict_save_failed) }
        val opts = "{\"id\":${JsonPrimitive(id)},\"name\":${JsonPrimitive(name)},\"mode\":\"source\"," +
            "\"pending\":\"include\",\"enabled\":$enabled}"
        val c = DictCore.commit(preview.token, opts)
        check(c.ok) { UserDicts.describe(DictCore.errorOf(c)) ?: appContext.getString(R.string.suzu_dict_save_failed) }
    }

    // ---------------------------------------------------------------- 旧版数据迁移

    private val legacyDir get() = DataManager.userDataDir.resolve(AddonRules.LEGACY_DIR)

    /** 迁移中先把旧目录挪到这里（主词典不再导入它），成功后改名备份，失败挪回 */
    private val migratingDir get() = DataManager.userDataDir.resolve("${AddonRules.LEGACY_DIR}.migrating")
    private val backupDir get() = DataManager.userDataDir.resolve("${AddonRules.LEGACY_DIR}.migrated")
    private const val LEGACY_STATE = "enabled.txt"

    /** 迁移后还没通过第一次部署验证：内容是迁进核心的 id，验证通过后删除 */
    private const val UNCONFIRMED = ".unconfirmed"

    /** 迁移后验证失败、已退回旧方式：内容是当时的安装标识，同一个安装不再重试，升级后再试 */
    private const val MIGRATION_FAILED = ".migration_failed"
    private const val LEGACY_OFF = ".dict.yaml.off"

    private fun legacyIds(dir: File, suffix: String) = dir.listFiles().orEmpty()
        .filter { it.isFile && it.name.endsWith(suffix) }
        .map { it.name.removeSuffix(suffix) }
        .filter(DictCatalog::validId)
        .sorted()

    /**
     * 旧版启用的附加词库：有状态文件时以它为准；没有时（0.7.0 以前）现有的 .dict.yaml 都算开启，.off 算关闭。
     * 迁移失败、旧目录还在时，主词典继续按这份列表导入它们，行为和升级前一样。
     */
    fun legacyEnabledIds(dir: File = legacyDir): List<String> {
        if (!dir.isDirectory) return emptyList()
        val files = legacyIds(dir, ".dict.yaml")
        val state = dir.resolve(LEGACY_STATE)
        val on = if (state.isFile) {
            runCatching { state.readLines().map { it.trim() }.filter(DictCatalog::validId).toSet() }.getOrDefault(emptySet())
        } else {
            files.toSet()
        }
        val off = legacyIds(dir, LEGACY_OFF).toSet()
        return files.filter { it in on && it !in off }
    }

    private fun rewriteMainDict() {
        DictPacks.active()?.let { DictPacks.activate(it) }
    }

    /**
     * 把旧版 suzu_addons/ 里的附加词库迁进词库核心：用原 id、原启用状态，按原权重合并，排序和升级前一致。
     * 先挪开旧目录、重写主词典（否则核心会把这些词当成主词库已有而跳过），再逐个导入。
     * 全部成功才把旧目录改名备份；任何一个失败就撤掉这次迁进去的，挪回旧目录、恢复主词典，下次启动再试。
     * 在 Rime 线程、维护开始前调用。返回是否改了文件（要做完整检查）。
     */
    fun migrateLegacy(): Boolean {
        // 上次迁移中途退出：旧目录还在 .migrating，先挪回来重来
        if (migratingDir.isDirectory && !legacyDir.exists()) migratingDir.renameTo(legacyDir)
        if (!legacyDir.isDirectory) return false
        val failedStamp = runCatching { legacyDir.resolve(MIGRATION_FAILED).readText() }.getOrNull()
        if (failedStamp != null && failedStamp == DictCore.installStamp()) return false
        val enabled = legacyEnabledIds().toSet()
        val ids = (legacyIds(legacyDir, ".dict.yaml") + legacyIds(legacyDir, LEGACY_OFF)).distinct()
        val existing = DictCore.listing().dicts.map { it.id }.toSet()
        migratingDir.deleteRecursively()
        check(legacyDir.renameTo(migratingDir)) { "cannot move ${AddonRules.LEGACY_DIR}" }
        val done = mutableListOf<String>()
        val tmp = File(appContext.cacheDir, "suzu-addon-migration").apply { deleteRecursively(); mkdirs() }
        try {
            rewriteMainDict()
            for (id in ids) {
                if (id in existing) continue   // 核心里已有同 id 的（如上次迁移到一半）：不覆盖
                // 原稿是白霜量级；旧版装的没有原稿，.dict.yaml 本身就是白霜量级
                val src = listOf("$id.ref.yaml", "$id.dict.yaml", "$id$LEGACY_OFF").map(migratingDir::resolve).firstOrNull { it.isFile } ?: continue
                val file = File(tmp, "$id.dict.yaml")
                src.useLines { lines ->
                    file.bufferedWriter().use { out ->
                        AddonRules.normalizeLegacy(lines).forEach {
                            out.write(it)
                            out.write("\n")
                        }
                    }
                }
                importFile(file, id, DictCatalog.builtinAddon(id)?.title ?: id, enabled = id in enabled)
                done += id
            }
        } catch (e: Exception) {
            Timber.e(e, "Migrating legacy dictionary addons failed, keeping %s", AddonRules.LEGACY_DIR)
            for (id in done) runCatching { DictCore.update(id, "{\"delete\":true}") }
            migratingDir.renameTo(legacyDir)
            runCatching { rewriteMainDict() }
            return true
        } finally {
            tmp.deleteRecursively()
        }
        backupDir.deleteRecursively()
        migratingDir.resolve(MIGRATION_FAILED).delete()
        if (!migratingDir.renameTo(backupDir)) {
            migratingDir.deleteRecursively()
        } else {
            // 部署验证前都算未确认：验证失败时按这份列表撤回（见 afterVerify）
            runCatching { backupDir.resolve(UNCONFIRMED).writeText(done.joinToString("") { "$it\n" }) }
        }
        Timber.i("Migrated legacy dictionary addons: %s (enabled %s)", ids, enabled)
        return true
    }

    /**
     * 部署验证之后（Rime 线程）调用。迁移后的第一次验证通过就确认迁移；
     * 失败（合并词库已回滚）就撤回迁移：删掉迁进核心的词库，恢复旧目录和主词典的导入，排序与升级前一样，
     * 同一个安装不再重试。返回是否改了主词典（要再部署一次）。
     */
    fun afterVerify(result: String): Boolean {
        val marker = backupDir.resolve(UNCONFIRMED)
        if (!marker.isFile) return false
        if (result == "committed") {
            marker.delete()
            return false
        }
        if (result != "rolled_back" && result != "failed") return false
        val ids = runCatching { marker.readLines().map { it.trim() }.filter(DictCatalog::validId) }.getOrDefault(emptyList())
        for (id in ids) runCatching { DictCore.update(id, "{\"delete\":true}") }
        marker.delete()
        if (legacyDir.exists() || !backupDir.renameTo(legacyDir)) return false
        runCatching { legacyDir.resolve(MIGRATION_FAILED).writeText(DictCore.installStamp()) }
        runCatching { rewriteMainDict() }.onFailure { Timber.e(it, "Restoring legacy main dict failed") }
        Timber.w("User dicts failed after migration (%s): restored legacy addons %s", result, ids)
        return true
    }
}

/** 用户导入的外部词库与附加词库共用：部署并等核心验证完 */
object UserDicts {
    /** 部署后验证排在 Rime 线程上，最多等 30 秒；验证失败已回滚时抛出原因 */
    suspend fun deploy(rime: RimeApi) {
        rime.deploy()
        for (i in 0 until 150) {
            if (!withContext(Dispatchers.IO) { DictCore.hasPending() }) break
            delay(200)
        }
        val build = withContext(Dispatchers.IO) { DictCore.listing().build }
        if (build.state == "waiting" && build.last == "failed") {
            error(appContext.getString(R.string.suzu_udict_build_failed, describe(build.message) ?: build.message))
        }
    }

    /** 核心返回的原因代码转成界面文字，与 Mac 的 DictStore.describe 一致 */
    fun describe(code: String): String? {
        val res = when (code) {
            "" -> return null
            "file_too_large" -> R.string.suzu_udict_err_file_too_large
            "too_many_entries" -> R.string.suzu_udict_err_too_many_entries
            "no_entries" -> R.string.suzu_udict_err_no_entries
            "unsupported_encoding" -> R.string.suzu_udict_err_encoding
            "unsupported_columns" -> R.string.suzu_udict_err_columns
            "yaml_without_body" -> R.string.suzu_udict_err_yaml_body
            "scel_truncated", "scel_bad_header", "scel_no_pinyin" -> R.string.suzu_udict_err_scel
            "main_dict_missing", "main_dict_empty" -> R.string.suzu_udict_err_main_dict
            "invalid_reading" -> R.string.suzu_udict_err_reading
            "write_failed" -> R.string.suzu_udict_err_write
            "table_missing", "table_empty", "table_unreadable", "table_stale", "table_bad_header" -> R.string.suzu_udict_err_compile
            "lookup_failed" -> R.string.suzu_udict_err_lookup
            "schema_failed", "session_failed" -> R.string.suzu_udict_err_schema
            "maintenance_timeout" -> R.string.suzu_udict_err_timeout
            else -> return code
        }
        return appContext.getString(res)
    }
}
