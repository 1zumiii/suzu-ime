// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import com.osfans.trime.suzu.kbd.android.ServiceHostColorSource
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.async
import kotlinx.coroutines.test.runTest
import kotlinx.coroutines.withContext
import kotlinx.coroutines.yield
import org.junit.Assert.*
import org.junit.Test

class HostPaletteTest {
    private val editor = EditorSpec("pkg", 1, 0, 0)
    private val gray = 0xff888888.toInt()

    @Test
    fun fixedAppIgnoresLateRequestAndClearingRefreshesWarmCache() = runTest {
        val cache = HostColorCache.InMemory()
        val warm = HostColors(null, -1)
        val fresh = HostColors(null, 0xff000000.toInt())
        cache.put("pkg", false, warm)
        val late = CompletableDeferred<HostColors>()
        var queries = 0
        var fixed: Boolean? = null
        var enabled = true
        val source = object : HostColorSource {
            override suspend fun query(editor: EditorSpec): HostColors =
                if (++queries == 1) withContext(NonCancellable) { late.await() } else fresh
        }
        val rendered = mutableListOf<Pair<HostColors?, Boolean>>()
        val palette = HostPalette(this, { enabled }, source, cache, { if (it == "pkg") fixed else null }) { c, fallback ->
            rendered.add(c to fallback)
        }
        palette.show(editor, false, refresh = true)
        yield()
        fixed = false
        palette.show(editor, true, refresh = true)
        late.complete(fresh)
        yield()
        assertEquals(null to false, rendered.last())
        assertEquals(warm, cache.get("pkg", false))
        assertNull(cache.get("pkg", true))
        enabled = false
        fixed = true
        palette.show(editor, false)
        assertEquals(null to true, rendered.last())
        palette.show(editor.copy(packageName = "other"), false)
        assertEquals(null to false, rendered.last())
        assertEquals(1, queries)
        enabled = true
        fixed = null
        palette.show(editor, false, refresh = true)
        assertEquals(warm, rendered.last().first)
        yield()
        assertEquals(2, queries)
        assertEquals(fresh, rendered.last().first)
        palette.show(editor.copy(packageName = ""), true)
        yield()
        assertEquals(2, queries)
        assertEquals(null to true, rendered.last())
    }

    @Test
    fun ambiguousRejectedAndMissingTextAreUnknown() = runTest {
        var accept = false
        val source = ServiceHostColorSource({ accept }, { null }, 34) { false }
        assertNull(source.query(editor))
        accept = true
        assertNull(source.query(editor))
        suspend fun query(color: Int): HostColors? {
            val result = async(start = CoroutineStart.UNDISPATCHED) { source.query(editor) }
            yield()
            source.onTextColor("pkg", color)
            return result.await()
        }
        assertNull(query(gray))
        assertEquals(HostColors(null, -1), query(-1))
        assertEquals(HostColors(null, 0xff000000.toInt()), query(0xff000000.toInt()))
    }

    @Test
    fun disableDiscardsLateResultAndReenableQueriesWithWarmCache() = runTest {
        val cache = HostColorCache.InMemory()
        val trusted = HostColors(-1, null)
        cache.put("pkg", false, trusted)
        var enabled = true
        val late = CompletableDeferred<HostColors>()
        val fresh = HostColors(null, -1)
        var queries = 0
        val source = object : HostColorSource {
            override suspend fun query(editor: EditorSpec) = when (++queries) {
                1 -> HostColors(null, gray)
                2 -> withContext(NonCancellable) { late.await() }
                else -> fresh
            }
        }
        val rendered = mutableListOf<HostColors?>()
        val palette = HostPalette(this, { enabled }, source, cache) { c, _ -> rendered.add(c) }
        palette.show(editor, false, refresh = true)
        yield()
        assertEquals(listOf(trusted), rendered)
        assertEquals(trusted, cache.get("pkg", false))
        palette.request(editor, false)
        yield()
        enabled = false
        palette.show(editor, false, refresh = true)
        palette.show(editor, false)
        assertNull(rendered.last())
        assertEquals(2, queries)
        enabled = true
        palette.show(editor, false, refresh = true)
        assertEquals(trusted, rendered.last())
        yield()
        late.complete(HostColors(0, null))
        yield()
        assertEquals(3, queries)
        assertEquals(fresh, cache.get("pkg", false))
        assertEquals(fresh, rendered.last())
    }
}
