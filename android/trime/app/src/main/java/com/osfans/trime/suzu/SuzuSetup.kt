/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu

import com.osfans.trime.data.base.DataManager
import com.osfans.trime.suzu.dict.DictAddons
import com.osfans.trime.suzu.dict.DictCatalog
import com.osfans.trime.suzu.dict.DictCore
import com.osfans.trime.suzu.dict.DictPacks
import com.osfans.trime.suzu.migration.SuzuMigration
import com.osfans.trime.suzu.settings.SettingsCore
import timber.log.Timber

/** Rime 准备好之后、开始部署之前的步骤：迁移旧数据，确保启用了一个词库包。出错只记日志，不挡住 Rime 启动 */
object SuzuSetup {
    fun beforeMaintenance(): Boolean {
        if (DictCatalog.state.value == null) DictCatalog.loadCache()
        // 中英混输模式：手机上不方便按 Shift，设置页也没有这一项，新老用户都关闭。覆盖值文件运行时热重载，不需要完整检查
        SettingsCore.initMixedMode(DataManager.userDataDir.absolutePath)
        // “AI 与输入辅助”的开关从 SharedPreferences 搬进共享设置（三端同一套字段）
        runCatching { SuzuFeatures.migrateLegacy() }.onFailure { Timber.e(it, "Migrating Suzu feature switches failed") }
        val migrated = runCatching { SuzuMigration.run() }
            .onFailure { Timber.e(it, "Suzu migration failed") }
            .getOrDefault(false)
        val activated = runCatching { DictPacks.ensureActive() }
            .onFailure { Timber.e(it, "Activating dict pack failed") }
            .getOrDefault(false)
        // 原权重词库按当前词库包换算；旧版附加词库迁进词库核心（排序不变）
        runCatching { DictCore.syncPack() }.onFailure { Timber.e(it, "Syncing dict pack to user dicts failed") }
        runCatching { DictCore.retryAfterUpgrade() }.onFailure { Timber.e(it, "Resetting user dict failure failed") }
        val addons = runCatching { DictAddons.migrateLegacy() }
            .onFailure { Timber.e(it, "Migrating dictionary addons failed") }
            .getOrDefault(false)
        return migrated || activated || addons
    }
}
