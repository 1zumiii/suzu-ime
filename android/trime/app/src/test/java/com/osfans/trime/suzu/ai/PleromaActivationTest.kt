// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.ai

import com.osfans.trime.suzu.ai.PleromaActivation.Combination
import com.osfans.trime.suzu.ai.PleromaActivation.Outcome
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** 设置页与首次引导共用的组合启用规则：可控的下载完成事件下，过期请求不能覆盖新选择 */
class PleromaActivationTest {
    private fun model(id: String, available: Boolean) = PleromaCore.Model(
        id = id,
        file = "$id.gguf",
        vocab = "$id.vocab",
        vocab_remote = "$id.vocab",
        repo = "IzumiThe3rd/$id",
        revision = "0".repeat(40),
        sha256 = "a".repeat(64),
        vocab_sha256 = "b".repeat(64),
        size = 10,
        vocab_size = 1,
        available = available,
    )

    /** 假环境：模型是否已下载可改，写入与重载有记录，下载由测试手动结束 */
    private inner class Fake(vararg downloaded: String) {
        val available = downloaded.toMutableSet()
        val writes = mutableListOf<Combination>()
        var reloads = 0
        var rejectWrites = false
        val downloads = mutableListOf<Pair<List<String>, (Boolean) -> Unit>>()
        var busy = false
        val settled = mutableListOf<Outcome>()

        val activation = PleromaActivation(
            library = {
                PleromaCore.Library(
                    models = listOf("a", "b", "c", "d").map { model(it, it in available) },
                    refiners = listOf(model("r", "r" in available)),
                )
            },
            write = { c ->
                if (rejectWrites) PleromaCore.Result(1, """{"id_a":"rejected"}""")
                else PleromaCore.Result(0, "{}").also { writes += c }
            },
            reload = { reloads++ },
            download = { missing, onFinish ->
                if (busy) false else {
                    busy = true
                    downloads += missing.map { it.id } to onFinish
                    true
                }
            },
            post = { it() },
        )

        /** 结束最近一次下载；成功时把下载的模型标为已下载（文件留下） */
        fun finishDownload(ok: Boolean = true) {
            val (ids, onFinish) = downloads.last()
            if (ok) available += ids
            busy = false
            onFinish(ok)
        }

        val record: (Outcome) -> Unit = { settled += it }
    }

    private val ab = Combination("a", "b", 0.6)
    private val cd = Combination("c", "d", 0.5)

    @Test
    fun `ready combination is applied directly and reloads once`() {
        val f = Fake("a", "b")
        assertEquals(Outcome.Applied(ab), f.activation.downloadAndUse(ab, f.record))
        assertEquals(listOf(ab), f.writes)
        assertEquals(1, f.reloads)
        assertTrue(f.downloads.isEmpty())
    }

    @Test
    fun `missing assets are downloaded and then applied`() {
        val f = Fake("a")
        assertEquals(Outcome.Downloading, f.activation.downloadAndUse(ab, f.record))
        assertEquals(listOf("b"), f.downloads.single().first)
        assertTrue(f.writes.isEmpty())
        f.finishDownload()
        assertEquals(listOf(ab), f.writes)
        assertEquals(1, f.reloads)
        assertEquals(listOf<Outcome>(Outcome.Applied(ab)), f.settled)
    }

    @Test
    fun `switching back to single model during download keeps files but writes nothing`() {
        val f = Fake("a")
        f.activation.downloadAndUse(ab, f.record)
        f.activation.cancel()
        f.finishDownload()
        assertTrue("b" in f.available)
        assertTrue(f.writes.isEmpty())
        assertEquals(0, f.reloads)
        assertEquals(listOf<Outcome>(Outcome.Superseded), f.settled)
    }

    @Test
    fun `a newer ready choice is not overwritten when the stale download finishes`() {
        val f = Fake("a", "c", "d")
        f.activation.downloadAndUse(ab, f.record)
        assertEquals(Outcome.Applied(cd), f.activation.choose(cd))
        f.finishDownload()
        assertEquals(listOf(cd), f.writes)
        assertEquals(1, f.reloads)
        assertEquals(listOf<Outcome>(Outcome.Superseded), f.settled)
    }

    @Test
    fun `choosing another missing combination during download does not apply either`() {
        val f = Fake("a")
        f.activation.downloadAndUse(ab, f.record)
        assertTrue(f.activation.choose(cd) is Outcome.NeedsDownload)
        f.finishDownload()
        assertTrue(f.writes.isEmpty())
        assertEquals(cd, f.activation.pendingCombination)
    }

    @Test
    fun `weight revised during download is the one applied`() {
        val f = Fake("a")
        f.activation.downloadAndUse(ab, f.record)
        val revised = ab.copy(weightA = 0.3)
        f.activation.revise(revised)
        f.finishDownload()
        assertEquals(listOf(revised), f.writes)
        assertEquals(listOf<Outcome>(Outcome.Applied(revised)), f.settled)
    }

    @Test
    fun `failed download is reported and a retry applies after success`() {
        val f = Fake("a")
        f.activation.downloadAndUse(ab, f.record)
        f.finishDownload(ok = false)
        assertEquals(listOf<Outcome>(Outcome.DownloadFailed), f.settled)
        assertTrue(f.writes.isEmpty())
        assertEquals(Outcome.Downloading, f.activation.downloadAndUse(ab, f.record))
        f.finishDownload()
        assertEquals(listOf(ab), f.writes)
    }

    @Test
    fun `confirming the same combination while its download runs applies once when it ends`() {
        val f = Fake("a")
        f.activation.downloadAndUse(ab, f.record)
        assertEquals(Outcome.NotStarted, f.activation.downloadAndUse(ab, f.record))
        f.finishDownload()
        assertEquals(listOf(ab), f.writes)
        assertEquals(1, f.reloads)
        assertEquals(listOf(Outcome.Superseded, Outcome.Applied(ab)), f.settled)
    }

    @Test
    fun `both models are used when only the refiner fails and a retry adds it`() {
        val f = Fake()
        val henosis = ab.copy(henosis = true)
        f.activation.downloadAndUse(henosis, f.record)
        f.available += listOf("a", "b")
        f.finishDownload(ok = false)
        assertEquals(listOf(ab), f.writes)
        assertEquals(listOf<Outcome>(Outcome.DownloadFailed), f.settled)
        f.activation.downloadAndUse(henosis, f.record)
        assertEquals(listOf("r"), f.downloads.last().first)
        f.finishDownload()
        assertEquals(listOf(ab, henosis), f.writes)
    }

    @Test
    fun `a superseded henosis download that fails writes nothing`() {
        val f = Fake()
        f.activation.downloadAndUse(ab.copy(henosis = true), f.record)
        f.activation.cancel()
        f.available += listOf("a", "b")
        f.finishDownload(ok = false)
        assertTrue(f.writes.isEmpty())
    }

    @Test
    fun `rejected write does not reload`() {
        val f = Fake("a", "b")
        f.rejectWrites = true
        assertTrue(f.activation.choose(ab) is Outcome.Failed)
        assertEquals(0, f.reloads)
    }
}
