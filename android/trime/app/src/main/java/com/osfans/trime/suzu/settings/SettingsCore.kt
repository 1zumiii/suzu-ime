/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

/**
 * 排序与输入设置的核心入口（input-core/src/settings，Android 方案写 suzu_rank.yaml）。
 * 字段表、默认值、校验和模糊音联动规则都由核心决定，与桌面设置页一致；这里只转发 JSON。
 */
internal object SettingsCore : RankSettings.Backend {
    init {
        runCatching { System.loadLibrary("rime_jni") }
    }

    override fun describe(): RankSettings.Reply = call { nativeDescribe() }

    override fun read(dir: String): RankSettings.Reply = call { nativeRead(dir) }

    override fun write(dir: String, changes: String): RankSettings.Reply = call { nativeWrite(dir, changes) }

    /** 覆盖值里还没有中英混输模式时写一次（升级前就在用的写“大小写”，新装写“关闭”）。返回是否写了文件 */
    fun initMixedMode(dir: String): Boolean = runCatching { nativeInitMixedMode(dir) }.getOrDefault(false)

    private inline fun call(fn: () -> Array<String>): RankSettings.Reply {
        val a = runCatching(fn).getOrNull() ?: return RankSettings.Reply(-1, "")
        return RankSettings.Reply(a[0].toIntOrNull() ?: -1, a[1])
    }

    @JvmStatic private external fun nativeDescribe(): Array<String>

    @JvmStatic private external fun nativeRead(user: String): Array<String>

    @JvmStatic private external fun nativeWrite(user: String, changes: String): Array<String>

    @JvmStatic private external fun nativeInitMixedMode(user: String): Boolean
}
