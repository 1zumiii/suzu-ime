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
