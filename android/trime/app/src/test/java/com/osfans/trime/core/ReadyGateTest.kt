package com.osfans.trime.core

import io.kotest.core.spec.style.StringSpec
import io.kotest.matchers.shouldBe
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.currentTime
import kotlinx.coroutines.test.runTest

@OptIn(ExperimentalCoroutinesApi::class)
class ReadyGateTest : StringSpec({
    "准备好之前按键按次序等着，等久了只提示一次" {
        runTest {
            var notices = 0
            val typed = StringBuilder()
            val gate = ReadyGate { notices++ }
            launch {
                for (c in "nihao") {
                    gate.await()
                    typed.append(c)
                }
            }
            advanceTimeBy(500)
            notices shouldBe 0
            advanceTimeBy(5_000)
            notices shouldBe 1
            typed.toString() shouldBe ""
            gate.open()
            advanceTimeBy(1)
            typed.toString() shouldBe "nihao"
            notices shouldBe 1
        }
    }

    "很快就好时不提示，重新启动后再等" {
        runTest {
            var notices = 0
            val gate = ReadyGate { notices++ }
            launch { gate.await() }
            advanceTimeBy(100)
            gate.open()
            gate.await()
            gate.close()
            val waiting = launch { gate.await() }
            advanceTimeBy(100)
            waiting.isActive shouldBe true
            gate.open()
            waiting.join()
            notices shouldBe 0
        }
    }

    "一直没有结果时放行，之后的键不再等" {
        runTest {
            val gate = ReadyGate { }
            gate.await()
            val passed = currentTime
            gate.await()
            currentTime shouldBe passed
        }
    }
})
