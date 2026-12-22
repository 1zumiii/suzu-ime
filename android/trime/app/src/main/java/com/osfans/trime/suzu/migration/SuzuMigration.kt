/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.migration

import com.osfans.trime.R
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.data.userdict.UserDictManager
import com.osfans.trime.util.appContext
import timber.log.Timber

/**
 * 从“雾凇/白霜各一个方案、配置推到用户目录”的旧版本迁到“方案打包在 APK、只有 suzu”的新版本。
 * 每一步都可以重入，中途被杀下次接着做。状态写在用户目录的 suzu_migration.txt，只有步骤和条数，没有词条。
 *
 * 1. 引擎启动前（[run]，见 SuzuSetup）：custom_phrase.txt 备份到 migration_backup/，按固定清单删除旧配置，
 *    清单之外的文件一概不动。旧配置里有自己的 default.yaml，留着会盖住 APK 自带的方案
 * 2. 引擎就绪后（[mergeOldWords]）：旧词典 rime_frost、rime_ice 的用户词并进现在的词典
 * 旧的 *.userdb 只读，不删除。
 */
object SuzuMigration {
    private val SOURCES = listOf("rime_frost", "rime_ice")
    private const val STATE_FILE = "suzu_migration.txt"
    private const val BACKUP_DIR = "migration_backup"

    /** 旧版本推到用户目录的配置。只删这些名字，不按通配符删 */
    private val OLD_FILES = listOf(
        "algebra_extra.yaml", "default.yaml", "default.custom.yaml", "install.ps1",
        "melt_eng.dict.yaml", "melt_eng.schema.yaml", "radical_pinyin.dict.yaml", "radical_pinyin.schema.yaml",
        "rime_frost.custom.yaml", "rime_frost.dict.yaml", "rime_frost.schema.yaml",
        "rime_ice.custom.yaml", "rime_ice.dict.yaml", "rime_ice.schema.yaml",
        "symbols_v.yaml", "symbols_caps_v.yaml", "t9.schema.yaml", "double_pinyin.schema.yaml",
        "double_pinyin_abc.schema.yaml", "double_pinyin_flypy.schema.yaml", "double_pinyin_jiajia.schema.yaml",
        "double_pinyin_mspy.schema.yaml", "double_pinyin_sogou.schema.yaml", "double_pinyin_ziguang.schema.yaml",
        "tongwenfeng.trime.custom.yaml", "trime.custom.yaml",
        // 旧部署脚本留下的备份
        "default.custom.yaml.bak-before-derive", "default.custom.yaml.bak-before-frost",
        "rime_frost.custom.yaml.bak-before-appctx", "rime_frost.custom.yaml.bak-before-derive",
        "rime_frost.custom.yaml.bak-before-gate", "rime_frost.schema.yaml.bak-before-derive",
        "rime_ice.custom.yaml.bak-before-appctx", "rime_ice.custom.yaml.bak-before-gate",
        // 旧方案的编译产物
        "build/rime_frost.schema.yaml", "build/rime_frost.table.bin", "build/rime_frost.prism.bin",
        "build/rime_frost.reverse.bin", "build/rime_ice.schema.yaml", "build/rime_ice.table.bin",
        "build/rime_ice.prism.bin", "build/rime_ice.reverse.bin",
        // Trime 首次运行时编译的朙月拼音、笔画（APK 已不再带这两个方案）
        "build/luna_pinyin.schema.yaml", "build/luna_pinyin.table.bin", "build/luna_pinyin.prism.bin",
        "build/luna_pinyin.reverse.bin", "build/luna_pinyin_simp.schema.yaml", "build/luna_pinyin_simp.prism.bin",
        "build/stroke.schema.yaml", "build/stroke.table.bin", "build/stroke.prism.bin", "build/stroke.reverse.bin",
    )

    /** 整个目录都是旧配置的副本（雾凇的旧词库 cn_dicts 也在此列；白霜 cn_dicts_frost 现在由 APK 管理） */
    private val OLD_DIRS = listOf(
        "cn_dicts", "cn_dicts_cell", "docs", "en_dicts", "extras", "install", "packs", "llm-distill", "llm-windows",
    )

    /** lua/ 下的脚本。cold_word_drop 的 drop_words、hide_words、reduce_freq_words 是用户数据，不在清单里 */
    private val OLD_LUA = listOf(
        "SUZU_IME_VERSION", "lunar.db", "ai_rerank_app_ctx.lua", "ai_rerank_filter.lua", "ai_rerank_processor.lua",
        "autocap_filter.lua", "calc_translator.lua", "cn_en_spacer.lua", "convert_ar_num_to_zh.lua",
        "corpus_archive.lua", "corrector.lua", "date_translator.lua", "debuger.lua", "digit_sep_cn.lua",
        "emoji_defer_filter.lua", "en_spacer.lua", "force_gc.lua", "input_log.lua", "is_in_user_dict.lua",
        "long_word_filter.lua", "lunar.lua", "model_badge_filter.lua", "number_translator.lua",
        "personal_pairs.lua", "pin_cand_filter.lua", "rank_unified.lua", "recent_boost_filter.lua",
        "reduce_english_filter.lua", "rerank_json.lua", "search.lua", "select_character.lua", "select_info.lua",
        "t9_preedit.lua", "unicode.lua", "uuid.lua", "v_filter.lua",
        "ai_rerank_app_ctx.lua.bak-before-evt", "ai_rerank_app_ctx.lua.bak-before-hanctx",
        "ai_rerank_filter.lua.bak-before-evt", "ai_rerank_filter.lua.bak-before-hanctx",
        "rank_unified.lua.bak-before-evt", "rank_unified.lua.bak-before-hanctx",
        "cold_word_drop/filter.lua", "cold_word_drop/logger.lua", "cold_word_drop/metatable.lua",
        "cold_word_drop/processor.lua", "cold_word_drop/string.lua",
    ).map { "lua/$it" }

    /** 新版本也要有、旧版本可能盖住 APK 配置的文件，供状态页检查 */
    val overridingNames: List<String> get() = OLD_FILES.filter { !it.startsWith("build/") && !it.contains(".bak-") }

    private val userDir get() = DataManager.userDataDir

    /** 上次迁移的结果（状态页显示）；没迁移过时为空 */
    fun state(): Map<String, String> = runCatching {
        userDir.resolve(STATE_FILE).readLines().mapNotNull { line ->
            line.split('=', limit = 2).takeIf { it.size == 2 }?.let { it[0] to it[1] }
        }.toMap()
    }.getOrDefault(emptyMap())

    private fun save(state: Map<String, String>) {
        userDir.resolve(STATE_FILE).writeText(state.entries.joinToString("") { "${it.key}=${it.value}\n" })
    }

    private fun hasOldConfig() = OLD_FILES.any { userDir.resolve(it).exists() } || OLD_DIRS.any { userDir.resolve(it).exists() }

    private fun oldDicts() = SOURCES.filter { userDir.resolve("$it.userdb").isDirectory }

    /** 引擎启动前：清理旧配置。返回是否改动了用户目录 */
    fun run(): Boolean {
        val state = state().toMutableMap()
        if (state["done"] == "1" || state["cleaned"] == "1") return false
        if (oldDicts().isEmpty() && !hasOldConfig()) {
            state["done"] = "1"
            save(state)
            return false
        }
        // 走到这里说明还没按现在的流程做过，记着的失败是旧版本留下的：旧方案马上要删，词必须并进来
        state -= setOf("failed", "attempts")
        val backup = userDir.resolve(BACKUP_DIR).apply { mkdirs() }
        userDir.resolve("custom_phrase.txt").takeIf { it.isFile && !backup.resolve(it.name).exists() }
            ?.copyTo(backup.resolve("custom_phrase.txt"))
        val removed = (OLD_FILES + OLD_LUA).count { userDir.resolve(it).let { f -> f.isFile && f.delete() } } +
            OLD_DIRS.count { userDir.resolve(it).let { d -> d.isDirectory && d.deleteRecursively() } }
        state["removed"] = removed.toString()
        state["cleaned"] = "1"
        save(state)
        Timber.i("Suzu migration: removed %d old entries", removed)
        return true
    }

    /** 引擎就绪后（Rime 线程）：并入旧词典的用户词。没有要做的事时很快返回 */
    fun mergeOldWords() {
        val state = state().toMutableMap()
        if (state["done"] == "1" || state["failed"] != null) return   // 失败过：等状态页里手动重试
        if (state["merged"] != "1") {
            var total = 0
            for (name in oldDicts()) {
                val count = UserDictManager.importOldUserDict(name)
                if (count < 0) {
                    Timber.w("Suzu migration: cannot merge %s", name)
                    state["failed"] = appContext.getString(R.string.suzu_mig_merge_failed)
                    save(state)
                    return
                }
                state["count.$name"] = count.toString()
                total = maxOf(total, count)
            }
            state["count.suzu"] = total.toString()
            state["merged"] = "1"
        }
        state["done"] = "1"
        save(state)
    }

    /** 状态页的“重试迁移”：清掉失败记录，下次启动引擎时重新做 */
    fun clearFailure() {
        save(state() - "failed")
    }
}
