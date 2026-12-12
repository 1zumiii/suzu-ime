// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu

import com.osfans.trime.suzu.ai.BackendTransition
import kotlinx.coroutines.*
import org.junit.Assert.*
import org.junit.Test
import java.util.concurrent.CountDownLatch

class BoundedCallsTest {
    @Test
    fun stalledBinderDoesNotHoldSwitchOrColorQueue() = runBlocking {
        val calls = BoundedCalls("test")
        val release = CountDownLatch(1)
        val started = CompletableDeferred<Unit>()
        val transition = BackendTransition(this)
        val completed = CompletableDeferred<Boolean>()
        try {
            transition.start(
                work = {
                    calls.run(250) {
                        started.complete(Unit)
                        // 模拟不理会中断的 Binder。
                        while (true) {
                            try {
                                release.await()
                                break
                            } catch (_: InterruptedException) { }
                        }
                        true
                    } == null
                },
                done = { completed.complete(it.getOrThrow()) },
            )
            withTimeout(2000) {
                started.await()
                assertTrue(transition.active)
                assertTrue(completed.await())
                assertFalse(transition.active)
                assertEquals(42, calls.run(1000) { 42 }?.getOrThrow())
            }
        } finally {
            release.countDown()
        }
    }

    @Test
    fun timedOutShellDestroysProcessAndReleasesSerialWorker() = runBlocking {
        val calls = BoundedCalls("shell-test", workers = 1)
        val destroyed = CountDownLatch(1)
        val process = object : Process() {
            override fun destroy() = destroyed.countDown()
            override fun waitFor(): Int {
                while (destroyed.count > 0) {
                    try {
                        destroyed.await()
                    } catch (_: InterruptedException) { }
                }
                return 1
            }
            override fun exitValue() = 1
            override fun getInputStream() = error("unused")
            override fun getOutputStream() = error("unused")
            override fun getErrorStream() = error("unused")
        }
        try {
            assertNull(calls.run(250) { track ->
                track(process)
                process.waitFor()
            })
            assertEquals("retry", calls.run(1000) { "retry" }?.getOrThrow())
            assertEquals(0L, destroyed.count)
        } finally {
            destroyed.countDown()
        }
    }

    @Test
    fun errorsAndSupersededWorkCannotLeaveSwitchActiveOrClearNewSwitch() = runBlocking {
        val transition = BackendTransition(this)
        val callbacks = mutableListOf<String>()
        transition.start({ error("failed") }) { if (it.isFailure) callbacks.add("failed") }
        yield()
        assertFalse(transition.active)
        val late = CompletableDeferred<String>()
        val next = CompletableDeferred<String>()
        transition.start({ withContext(NonCancellable) { late.await() } }) { callbacks.add(it.getOrThrow()) }
        yield()
        transition.start({ next.await() }) { callbacks.add(it.getOrThrow()) }
        late.complete("old")
        yield()
        assertTrue(transition.active)
        next.complete("new")
        yield()
        assertEquals(listOf("failed", "new"), callbacks)
        assertFalse(transition.active)
    }
}
