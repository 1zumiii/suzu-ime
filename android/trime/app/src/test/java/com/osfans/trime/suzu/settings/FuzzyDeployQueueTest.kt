// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.settings

import com.osfans.trime.suzu.settings.FuzzyDeployQueue.State
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Test

class FuzzyDeployQueueTest {
    @Test
    fun coalescesEditsAndWaitsForActiveDeployment() = runTest {
        val running = MutableStateFlow(true)
        var runs = 0
        val queue = FuzzyDeployQueue(this, running) {
            check(!running.value)
            running.value = true
            runs++
            delay(1000)
            running.value = false
            true
        }
        repeat(3) { queue.request(); delay(100) }
        delay(700)
        assertEquals(0, runs)
        running.value = false
        delay(10)
        assertEquals(State.Deploying, queue.state.value)
        repeat(2) { queue.request(); delay(100) }
        delay(2200)
        assertEquals(2, runs)
        assertEquals(State.Idle, queue.state.value)
    }

    @Test
    fun retryAfterFailure() = runTest {
        var runs = 0
        val queue = FuzzyDeployQueue(this, MutableStateFlow(false)) { ++runs > 1 }
        queue.request()
        delay(700)
        assertEquals(State.Failed, queue.state.value)
        queue.request()
        delay(700)
        assertEquals(State.Idle, queue.state.value)
    }
}
