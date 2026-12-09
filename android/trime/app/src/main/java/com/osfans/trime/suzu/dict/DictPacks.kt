/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.dict

import com.osfans.trime.R
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.util.appContext
import kotlinx.serialization.json.JsonPrimitive
import timber.log.Timber
import java.io.File

/**
 * 词库包：方案只有一份（suzu），各包只差词库。每个包是用户目录下的 cn_dicts_<名字>/，
 * 包目录里带主词典 pack.main.yaml 与说明 pack.lock。启用一个包就是把这两个文件放到用户目录的
 * suzu.dict.yaml、dict_pack.lock，并写 suzu_pack.yaml（方案补丁经 __patch 读入，告诉守护进程词库目录）。
 * 默认包随 APK 由 Trime 同步到用户目录，其他包下载后放进来。
 */
object DictPacks {
    const val SCHEMA = "suzu"
    const val MAIN_DICT = "$SCHEMA.dict.yaml"
    const val LOCK = "dict_pack.lock"
    const val PATCH = "suzu_pack.yaml"
    private const val PACK_MAIN = "pack.main.yaml"
    private const val PACK_LOCK = "pack.lock"
    private const val DIR_PREFIX = "cn_dicts_"

    private val userDir get() = DataManager.userDataDir

    /** APK 自带的默认包（构建时写在 suzu_sources.txt 的“词库包”一行） */
    val defaultPack: String by lazy {
        runCatching {
            appContext.assets.open("suzu_sources.txt").bufferedReader().useLines { lines ->
                lines.firstOrNull { it.startsWith("词库包 ") }?.substringAfter(' ')?.trim()
            }
        }.getOrNull() ?: "frost"
    }

    fun dirName(pack: String) = "$DIR_PREFIX$pack"

    fun dirOf(pack: String) = userDir.resolve(dirName(pack))

    /** 用户目录里装好的包（有主词典的包目录） */
    fun installed(): List<String> = userDir
        .listFiles { f -> f.isDirectory && f.name.startsWith(DIR_PREFIX) && f.resolve(PACK_MAIN).isFile }
        ?.map { it.name.removePrefix(DIR_PREFIX) }
        ?.sorted()
        .orEmpty()

    /** 当前启用的包；没有启用或文件不全时为 null */
    fun active(): String? {
        if (!userDir.resolve(MAIN_DICT).isFile || !userDir.resolve(PATCH).isFile) return null
        return readLock(userDir.resolve(LOCK))["pack"]
    }

    /** 包说明（pack、commit、license 等），读不到时为空 */
    // 包可能还带一个 <目录>_cell 细胞词库目录（PackInstaller 允许解压），统计大小和删除时一并算上
    private fun dirsOf(pack: String) = listOf(dirOf(pack), userDir.resolve(dirName(pack) + "_cell"))

    fun sizeOf(pack: String): Long = dirsOf(pack).sumOf { d -> d.walkTopDown().filter { it.isFile }.sumOf { it.length() } }

    /** 删除一个已下载、但不在使用的词库包 */
    fun delete(pack: String): Boolean = pack != active() && dirsOf(pack).map { it.deleteRecursively() }.all { it }

    fun info(pack: String): Map<String, String> = readLock(dirOf(pack).resolve(PACK_LOCK))

    private fun readLock(file: File): Map<String, String> = runCatching {
        file.readLines().mapNotNull { line ->
            val i = line.indexOf('\t')
            if (i > 0) line.substring(0, i) to line.substring(i + 1).trim() else null
        }.toMap()
    }.getOrDefault(emptyMap())

    /** 启用一个已装好的包：只写用户目录的三个文件，词库重新编译由调用方触发部署 */
    fun activate(pack: String) {
        val dir = dirOf(pack)
        require(dir.resolve(PACK_MAIN).isFile) { appContext.getString(R.string.suzu_pack_not_installed, pack) }
        // 旧版附加词库只在迁移失败、旧目录还在时出现，照旧导入
        writeAtomically(userDir.resolve(MAIN_DICT), AddonRules.composeMainDict(dir.resolve(PACK_MAIN).readText(), DictAddons.legacyEnabledIds()))
        writeAtomically(userDir.resolve(LOCK), dir.resolve(PACK_LOCK).takeIf { it.isFile }?.readText() ?: "pack\t$pack\n")
        writeAtomically(userDir.resolve(PATCH), packPatch(pack))
        // 主词库变了：附加和外部词库按新包重新合并（去重、权重量级），随后的部署装上新的一份
        DictCore.syncPack()
        DictCore.compose().takeIf { !it.ok }?.let { Timber.w("Composing user dicts after pack switch failed: %s", it.body) }
        Timber.i("Dict pack activated: %s", pack)
    }

    /** 还没有启用任何包时启用默认包；覆盖升级带入新词库包时也同步激活。返回是否改了文件 */
    fun ensureActive(): Boolean {
        val active = active()
        if (active != null) {
            val packCommit = info(active)["commit"]
            val activeCommit = readLock(userDir.resolve(LOCK))["commit"]
            if (packCommit != null && packCommit != activeCommit && dirOf(active).resolve(PACK_MAIN).isFile) {
                activate(active)
                return true
            }
            val patch = userDir.resolve(PATCH)
            val expected = packPatch(active)
            if (patch.readText() == expected) return false
            writeAtomically(patch, expected)
            return true
        }
        val pack = defaultPack.takeIf { it in installed() } ?: installed().firstOrNull() ?: return false
        activate(pack)
        return true
    }

    private fun packPatch(pack: String): String {
        require(DictCatalog.validId(pack))
        val label = DictCatalog.pack(pack)?.schemaLabel ?: info(pack)["schema_label"] ?: pack
        val name = JsonPrimitive(label)
        return "patch:\n  schema/name: $name\n  llm_rerank/lexicon_dir: ${dirName(pack)}\n"
    }

    private fun writeAtomically(target: File, text: String) {
        val tmp = File(target.parentFile, ".${target.name}.tmp")
        tmp.writeText(text)
        if (!tmp.renameTo(target)) {
            target.writeText(text)
            tmp.delete()
        }
    }
}
