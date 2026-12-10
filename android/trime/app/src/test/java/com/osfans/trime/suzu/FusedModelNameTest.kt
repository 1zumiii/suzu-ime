// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], shadows = [TrimeApplicationStartupShadow::class])
class FusedModelNameTest {
    private fun fusion(mode: String) =
        JSONObject(
            """{"state":"ready","weight_a":0.4000,"planned":"fused",
               "loaded":{"mode":"$mode","model":"/x/pleroma/pg200.gguf","model_b":"/x/pleroma/v2pg.gguf"}}""",
        )

    @Test
    fun fusedShowsLabel() {
        assertEquals("组合推理-综合增强", fusedModelName(fusion("fused")) { "组合推理-综合增强" })
    }

    @Test
    fun notFusedOrNotLoadedGivesNull() {
        assertNull(fusedModelName(fusion("single")) { "x" })
        assertNull(fusedModelName(JSONObject("""{"state":"loading","planned":"fused"}""")) { "x" })
        assertNull(fusedModelName(null) { "x" })
    }
}
