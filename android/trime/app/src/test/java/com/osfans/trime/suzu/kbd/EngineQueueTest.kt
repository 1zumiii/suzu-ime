package com.osfans.trime.suzu.kbd

import com.osfans.trime.core.ReadyGate
import io.kotest.core.spec.style.StringSpec
import io.kotest.matchers.shouldBe
import kotlinx.coroutines.CoroutineExceptionHandler
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.currentTime
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest

@OptIn(ExperimentalCoroutinesApi::class)
class EngineQueueTest : StringSpec({
    "引擎没准备好时按键等着，换了输入框的不再打出来" {
        runTest {
            var field = 1
            val done = StringBuilder()
            val gate = ReadyGate { }
            val queue = EngineQueue(backgroundScope, { field }, { currentTime }, { gate.await() })
            queue.add { done.append('-') }                    // 不是按键的不用等
            queue.add(key = true) { done.append('a') }
            advanceTimeBy(3_000)
            done.toString() shouldBe "-"
            field = 2
            queue.add(key = true) { done.append('b') }
            queue.add(sessionScoped = true) { done.append('c') }
            advanceTimeBy(2_000)
            gate.open()
            runCurrent()
            done.toString() shouldBe "-bc"
        }
    }

    "平时换输入框不丢刚按的键，出错的一件不影响后面的" {
        runTest {
            var field = 1
            val done = StringBuilder()
            var errors = 0
            val scope = CoroutineScope(backgroundScope.coroutineContext + CoroutineExceptionHandler { _, _ -> errors++ })
            val queue = EngineQueue(scope, { field }, { currentTime }, { })
            queue.add(key = true) { done.append('a') }
            queue.add(sessionScoped = true) { done.append('x') }
            queue.add { error("坏了") }
            queue.add(key = true) { done.append('b') }
            field = 2
            runCurrent()
            done.toString() shouldBe "ab"
            errors shouldBe 1
        }
    }
})
