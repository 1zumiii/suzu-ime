// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu

import com.osfans.trime.R
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], shadows = [TrimeApplicationStartupShadow::class])
class LoadedModeNameTest {
    private fun fusion(mode: String, extra: String = "") =
        JSONObject("""{"state":"ready","loaded":{"mode":"$mode","model":"/x/pleroma/pg200.gguf"$extra}}""")

    @Test
    fun nameFollowsLoadedModels() {
        assertEquals(R.string.suzu_henosis_label, loadedModeName(fusion("fused", ""","refiner":"/x/pleroma/r"""")))
        assertEquals(R.string.suzu_syzygy_label, loadedModeName(fusion("fused")))
        assertEquals(R.string.suzu_arche_label, loadedModeName(fusion("single")))
        assertEquals(R.string.suzu_arche_label, loadedModeName(null))
    }
}
