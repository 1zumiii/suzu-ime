// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.migration

import com.osfans.trime.data.base.DataManager
import com.osfans.trime.suzu.TrimeApplicationStartupShadow
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], instrumentedPackages = ["com.osfans.trime"], shadows = [TrimeApplicationStartupShadow::class])
class SuzuMigrationTest {
    private val dir get() = DataManager.userDataDir

    @Test
    fun `failure left by an old version no longer blocks merging`() {
        val state = dir.resolve("suzu_migration.txt")
        val oldWords = dir.resolve("rime_ice.userdb").apply { mkdirs() }.resolve("CURRENT").apply { writeText("MANIFEST-000002\n") }
        val oldSchema = dir.resolve("rime_ice.schema.yaml").apply { writeText("schema: {}\n") }
        state.writeText("attempts=3\nfailed=interrupted\n")

        assertTrue(SuzuMigration.run())
        assertEquals("1", SuzuMigration.state()["cleaned"])
        assertFalse(SuzuMigration.state().containsKey("failed"))
        assertFalse(oldSchema.exists())
        assertTrue(oldWords.exists())

        // 新流程自己记下的失败仍然保留，等用户在状态页重试
        state.appendText("failed=merge\n")
        assertFalse(SuzuMigration.run())
        assertEquals("merge", SuzuMigration.state()["failed"])
    }
}
