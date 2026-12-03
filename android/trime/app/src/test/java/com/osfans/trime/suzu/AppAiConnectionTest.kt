// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu

import android.content.ComponentName
import android.content.Context
import android.os.Handler
import android.os.Looper
import android.os.Message
import android.os.Messenger
import android.os.PowerManager
import com.osfans.trime.R
import com.osfans.trime.suzu.ai.AiBackend
import com.osfans.trime.suzu.ai.AppAiConnectionManager
import com.osfans.trime.suzu.ai.AppAiService
import com.osfans.trime.suzu.ai.PortProbe
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import java.time.Duration
import kotlin.coroutines.Continuation
import kotlin.coroutines.resume
import kotlin.coroutines.suspendCoroutine

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], instrumentedPackages = ["com.osfans.trime"], shadows = [TrimeApplicationStartupShadow::class])
class AppAiConnectionTest {
    private lateinit var context: AiBindingTestContext
    private lateinit var component: ComponentName
    private val manager = TestConnectionManager()

    @Before
    fun setup() {
        context = AiBindingTestContext(RuntimeEnvironment.getApplication())
        component = ComponentName(context, AppAiService::class.java)
        SuzuFeatures.aiMaster = true
        setScreenOn(true)
    }

    @After
    fun tearDown() {
        manager.switchingProbe = false
        manager.inputVisible = false
        manager.unbind()
        SuzuFeatures.aiMaster = true
    }

    @Test
    fun `a hidden keyboard leaves the binding to Android and starts a fresh wait when shown`() {
        assertTrue(manager.bind(context, AiBackend.APP_SERVICE_BOOSTED))
        context.connection.onServiceDisconnected(component)
        advance(90)
        assertEquals(1, context.bindCount)

        manager.inputVisible = true
        advance(14)
        assertEquals(1, context.bindCount)
        advance(4)
        assertEquals(2, context.bindCount)
    }

    @Test
    fun `screen off pauses the recovery clock even if the keyboard view is still shown`() {
        manager.inputVisible = true
        assertTrue(manager.bind(context, AiBackend.APP_SERVICE))
        advance(8)
        setScreenOn(false)
        advance(90)
        assertEquals(1, context.bindCount)

        setScreenOn(true)
        advance(5)
        assertEquals(1, context.bindCount)
        advance(5)
        assertEquals(2, context.bindCount)
    }

    @Test
    fun `a new Binder connection has a separate window to prepare model files`() {
        manager.inputVisible = true
        assertTrue(manager.bind(context, AiBackend.APP_SERVICE))
        advance(14)
        connect()

        advance(119)
        assertEquals(1, context.bindCount)
        advance(4)
        assertEquals(2, context.bindCount)
    }

    @Test
    fun `SERVING starts a fresh probe window after a long preparation`() {
        manager.inputVisible = true
        assertTrue(manager.bind(context, AiBackend.APP_SERVICE))
        val serving = connect()
        advance(110)
        serving(101)

        advance(14)
        assertEquals(1, context.bindCount)
        advance(4)
        assertEquals(2, context.bindCount)
    }

    @Test
    fun `backoff accumulates foreground time across short keyboard sessions`() {
        manager.inputVisible = true
        assertTrue(manager.bind(context, AiBackend.APP_SERVICE_BOOSTED))
        advance(18)
        assertEquals(2, context.bindCount)

        advance(25)
        assertEquals(2, context.bindCount)
        advance(5)
        assertEquals(3, context.bindCount)

        repeat(5) {
            manager.inputVisible = false
            advance(90)
            assertEquals(3, context.bindCount)
            manager.inputVisible = true
            advance(10)
            assertEquals(3, context.bindCount)
        }
        advance(10)
        assertEquals(4, context.bindCount)
    }

    @Test
    fun `Android invalidating the binding waits for the keyboard and replaces it once`() {
        assertTrue(manager.bind(context, AiBackend.APP_SERVICE))
        val invalidBinding = context.connection
        invalidBinding.onBindingDied(component)
        advance(90)
        assertEquals(1, context.bindCount)

        manager.inputVisible = true
        advance(1)
        assertEquals(2, context.bindCount)
        invalidBinding.onBindingDied(component)
        advance(1)
        assertEquals(2, context.bindCount)
    }

    @Test
    fun `watchdog kills the current serving process once after sustained inference timeouts`() {
        manager.inputVisible = true
        manager.readPort = { pid -> PortProbe.Owner(pid, "app", "test") to 3 }
        assertTrue(manager.bind(context, AiBackend.APP_SERVICE))
        connect()(101)

        advance(9)
        assertTrue(manager.killedPids.isEmpty())
        advance(4)
        assertEquals(listOf(101), manager.killedPids)
        advance(90)
        assertEquals(listOf(101), manager.killedPids)
    }

    @Test
    fun `a probe completing after SERVING switches PID cannot overwrite the new readiness`() {
        manager.inputVisible = true
        lateinit var oldProbe: Continuation<Pair<PortProbe.Owner?, Int>>
        manager.readPort = { pid ->
            if (pid == 100) suspendCoroutine { oldProbe = it }
            else PortProbe.Owner(pid, "app", "test") to 0
        }
        assertTrue(manager.bind(context, AiBackend.APP_SERVICE))
        val serving = connect()
        serving(100)
        advance(1)
        serving(101)
        advance(1)
        assertEquals(101, manager.readyPid)

        oldProbe.resume(PortProbe.Owner(100, "app", "test") to 3)
        advance(1)
        assertEquals(101, manager.readyPid)
        assertNull(manager.problem)
        assertTrue(manager.killedPids.isEmpty())
    }

    @Test
    fun `a port owned by another process reports the conflict and waits without restarting`() {
        manager.inputVisible = true
        manager.readPort = { PortProbe.Owner(200, "shell", "test") to 0 }
        assertTrue(manager.bind(context, AiBackend.APP_SERVICE))
        connect()(101)
        advance(180)
        assertEquals(context.getString(R.string.suzu_ai_port_other), manager.problem)
        assertEquals(0, manager.readyPid)
        assertEquals(1, context.bindCount)
        assertTrue(manager.killedPids.isEmpty())

        manager.readPort = { pid -> PortProbe.Owner(pid, "app", "test") to 0 }
        advance(4)
        assertEquals(101, manager.readyPid)
        assertNull(manager.problem)
    }

    @Test
    fun `switching probe updates readyPid while keyboard is hidden without triggering recovery`() {
        manager.inputVisible = false
        manager.switchingProbe = true
        assertTrue(manager.bind(context, AiBackend.APP_SERVICE))
        val serving = connect()
        assertTrue(manager.isPreparing)
        advance(30)
        assertEquals(1, context.bindCount)

        manager.readPort = { pid -> PortProbe.Owner(pid, "app", "test") to 0 }
        serving(101)
        advance(1)
        assertEquals(101, manager.readyPid)
        assertEquals(1, context.bindCount)

        manager.switchingProbe = false
        manager.readPort = { null to 0 }
        advance(30)
        assertEquals(101, manager.readyPid)
        assertEquals(1, context.bindCount)
    }

    @Test
    fun `disabling aiMaster pauses monitoring and does not accumulate foreground wait`() {
        manager.inputVisible = true
        SuzuFeatures.aiMaster = false
        assertTrue(manager.bind(context, AiBackend.APP_SERVICE))
        advance(60)
        assertEquals(1, context.bindCount)

        SuzuFeatures.aiMaster = true
        manager.updateMonitoring()
        advance(14)
        assertEquals(1, context.bindCount)
        advance(4)
        assertEquals(2, context.bindCount)
    }

    @Test
    fun `a healthy probe resets backoff delay back to the initial stall window`() {
        manager.inputVisible = true
        assertTrue(manager.bind(context, AiBackend.APP_SERVICE))
        advance(18)
        assertEquals(2, context.bindCount)

        manager.readPort = { pid -> PortProbe.Owner(pid, "app", "test") to 0 }
        connect()(101)
        advance(1)
        assertEquals(101, manager.readyPid)

        manager.readPort = { null to 0 }
        context.connection.onServiceDisconnected(component)
        advance(14)
        assertEquals(2, context.bindCount)
        advance(4)
        assertEquals(3, context.bindCount)
    }

    @Test
    fun `a second binding invalidation follows backoff instead of replacing immediately`() {
        manager.inputVisible = true
        assertTrue(manager.bind(context, AiBackend.APP_SERVICE))
        context.connection.onBindingDied(component)
        advance(1)
        assertEquals(2, context.bindCount)

        context.connection.onBindingDied(component)
        advance(25)
        assertEquals(2, context.bindCount)
        advance(8)
        assertEquals(3, context.bindCount)
    }

    private fun connect(): (Int) -> Unit {
        lateinit var replies: Messenger
        val service = Messenger(Handler(Looper.getMainLooper()) { msg ->
            replies = msg.replyTo
            true
        })
        context.connection.onServiceConnected(component, service.binder)
        shadowOf(Looper.getMainLooper()).idle()
        return { pid -> replies.send(Message.obtain(null, AppAiService.SERVING, pid, 0)) }
    }

    private fun setScreenOn(on: Boolean) {
        val power = context.getSystemService(Context.POWER_SERVICE) as PowerManager
        shadowOf(power).turnScreenOn(on)
        manager.updateMonitoring()
    }

    private fun advance(seconds: Long) = shadowOf(Looper.getMainLooper()).idleFor(Duration.ofSeconds(seconds))

    private class TestConnectionManager : AppAiConnectionManager() {
        var readPort: suspend (Int) -> Pair<PortProbe.Owner?, Int> = { null to 0 }
        val killedPids = mutableListOf<Int>()

        override suspend fun probe(pid: Int): ProbeResult {
            val (owner, timeouts) = readPort(pid)
            return ProbeResult(owner, timeouts)
        }

        override fun killProcess(pid: Int) {
            killedPids += pid
        }
    }
}
