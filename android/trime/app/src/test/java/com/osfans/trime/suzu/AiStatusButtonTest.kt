// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu

import android.app.Activity
import android.content.ComponentName
import android.content.Context
import android.graphics.Color
import android.os.Handler
import android.os.Looper
import android.os.Messenger
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.suzu.ai.AiBackend
import com.osfans.trime.suzu.ai.AppAiConnection
import com.osfans.trime.suzu.ai.AppAiService
import org.json.JSONObject
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.Robolectric
import org.robolectric.RobolectricTestRunner
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import org.robolectric.shadows.ShadowLooper
import org.robolectric.util.ReflectionHelpers
import java.time.Duration

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], instrumentedPackages = ["com.osfans.trime"], shadows = [TrimeApplicationStartupShadow::class])
class AiStatusButtonTest {
    @After
    fun unbind() = AppAiConnection.unbind()

    @Test
    fun `bound service animates through the yellow frames and goes red on binding failure`() =
        withServiceBadge { context, badge, looper ->
            assertEquals("○ AI", badge.text.toString())
            assertEquals(Color.rgb(0xD9, 0xA4, 0x06), badge.currentTextColor)
            assertEquals(1f, badge.alpha, 0f)
            assertFalse(badge.isClickable)
            assertTrue(badge.isLongClickable)

            looper.idleFor(Duration.ofMillis(400))
            assertEquals("◐ AI", badge.text.toString())
            assertEquals(1f, badge.alpha, 0f)
            looper.idleFor(Duration.ofMillis(400))
            assertEquals("◑ AI", badge.text.toString())
            assertEquals(1f, badge.alpha, 0f)
            looper.idleFor(Duration.ofMillis(400))
            assertEquals("○ AI", badge.text.toString())
            assertEquals(1f, badge.alpha, 0f)

            context.connection.onNullBinding(ComponentName(context, AppAiService::class.java))
            looper.idleFor(Duration.ofMillis(400))
            assertEquals("● AI", badge.text.toString())
            assertEquals(Color.rgb(0xD1, 0x24, 0x2F), badge.currentTextColor)
            assertEquals(1f, badge.alpha, 0f)
            assertTrue(badge.isClickable)
        }

    @Test
    fun `badge goes red when the bound service still has no status after the startup window`() =
        withServiceBadge { context, badge, looper ->
            looper.idleFor(Duration.ofSeconds(19))
            assertEquals(Color.rgb(0xD9, 0xA4, 0x06), badge.currentTextColor)

            looper.idleFor(Duration.ofMillis(1_500))
            assertEquals("● AI", badge.text.toString())
            assertEquals(Color.rgb(0xD1, 0x24, 0x2F), badge.currentTextColor)
            assertEquals(1f, badge.alpha, 0f)
            assertEquals(1, context.bindCount)
        }

    @Test
    fun `first click on a loaded green badge requests disable and stays gray while status catches up`() {
        val requests = mutableListOf<Boolean>()
        withStatusFile(enabled = true, loaded = true) {
            withServiceBadge(ready = true, onSetEnabled = { requests.add(it) }) { _, badge, looper ->
                assertEquals("● AI", badge.text.toString())
                assertEquals(Color.rgb(0x2E, 0xA0, 0x43), badge.currentTextColor)
                badge.performClick()
                assertEquals(listOf(false), requests)

                looper.idleFor(Duration.ofMillis(450))
                assertEquals(Color.rgb(0x8A, 0x8A, 0x8A), badge.currentTextColor)
                writeStatus(enabled = false, loaded = false)
                looper.idleFor(Duration.ofMillis(450))
                assertEquals(Color.rgb(0x8A, 0x8A, 0x8A), badge.currentTextColor)

                badge.performClick()
                assertEquals(listOf(false, true), requests)
            }
        }
    }

    @Test
    fun `click on a standby green badge requests model load without disabling AI`() {
        val requests = mutableListOf<Boolean>()
        withStatusFile(enabled = true, loaded = false) {
            withServiceBadge(ready = true, onSetEnabled = { requests.add(it) }) { _, badge, looper ->
                assertEquals("○ AI", badge.text.toString())
                assertEquals(Color.rgb(0x2E, 0xA0, 0x43), badge.currentTextColor)

                badge.performClick()
                assertEquals(listOf(true), requests)
                assertEquals(Color.rgb(0xD9, 0xA4, 0x06), badge.currentTextColor)
                assertFalse(badge.isClickable)
                badge.performClick()
                assertEquals(listOf(true), requests)

                writeStatus(enabled = true, loaded = true)
                looper.idleFor(Duration.ofMillis(450))
                assertTrue(badge.isClickable)
                badge.performClick()
                assertEquals(listOf(true, false), requests)
            }
        }
    }

    @Test
    fun `badge stays yellow beyond startup window while connection is preparing`() =
        withServiceBadge { context, badge, looper ->
            val service = Messenger(Handler(Looper.getMainLooper()) { true })
            context.connection.onServiceConnected(ComponentName(context, AppAiService::class.java), service.binder)
            looper.idle()
            assertTrue(AppAiConnection.isPreparing)

            looper.idleFor(Duration.ofSeconds(60))
            assertEquals(Color.rgb(0xD9, 0xA4, 0x06), badge.currentTextColor)
            assertFalse(badge.isClickable)

            context.connection.onServiceDisconnected(ComponentName(context, AppAiService::class.java))
            assertFalse(AppAiConnection.isPreparing)
            looper.idleFor(Duration.ofSeconds(21))
            assertEquals(Color.rgb(0xD1, 0x24, 0x2F), badge.currentTextColor)
            assertTrue(badge.isClickable)
        }

    @Test
    fun `dropping offline while waiting to close exits pending state and shows restarting`() {
        val requests = mutableListOf<Boolean>()
        withStatusFile(enabled = true, loaded = true) {
            withServiceBadge(ready = true, onSetEnabled = { requests.add(it) }) { context, badge, looper ->
                badge.performClick()
                assertEquals(listOf(false), requests)
                assertEquals(Color.rgb(0x8A, 0x8A, 0x8A), badge.currentTextColor)

                context.connection.onServiceDisconnected(ComponentName(context, AppAiService::class.java))
                looper.idleFor(Duration.ofMillis(450))
                assertEquals(Color.rgb(0xD9, 0xA4, 0x06), badge.currentTextColor)
                assertFalse(badge.isClickable)
            }
        }
    }

    private fun withStatusFile(enabled: Boolean, loaded: Boolean, check: () -> Unit) {
        val status = DataManager.userDataDir.resolve("ai_status.json")
        val original = status.takeIf { it.isFile }?.readBytes()
        try {
            writeStatus(enabled, loaded)
            check()
        } finally {
            if (original != null) status.writeBytes(original) else status.delete()
        }
    }

    private fun writeStatus(enabled: Boolean, loaded: Boolean) {
        val state = JSONObject()
            .put("ts", System.currentTimeMillis() / 1000L)
            .put("host", "app")
            .put("pid", READY_PID)
            .put("enabled", enabled)
            .put("model_loaded", loaded)
        DataManager.userDataDir.resolve("ai_status.json").writeText(state.toString())
    }

    private fun withServiceBadge(
        ready: Boolean = false,
        onSetEnabled: (Boolean) -> Unit = { error("Unexpected AI setting change") },
        check: (AiBindingTestContext, AiStatusButton, ShadowLooper) -> Unit,
    ) {
        val controller = Robolectric.buildActivity(Activity::class.java).setup()
        try {
            val activity = controller.get()
            val context = AiBindingTestContext(activity)
            val backend = AiBackend.APP_SERVICE_BOOSTED
            context.getSharedPreferences("suzu_ai_backend", Context.MODE_PRIVATE)
                .edit().putString("backend", backend.id).apply()
            assertTrue(AppAiConnection.bind(context, backend))
            if (ready) {
                ReflectionHelpers.setField(AppAiConnection, "readyPid", READY_PID)
            } else {
                context.connection.onServiceDisconnected(ComponentName(context, AppAiService::class.java))
            }

            val badge = AiStatusButton(context, onSetEnabled)
            activity.setContentView(badge)
            val looper = shadowOf(Looper.getMainLooper())
            looper.idle()
            check(context, badge, looper)
        } finally {
            controller.pause().stop().destroy()
        }
    }

    companion object {
        private const val READY_PID = 4242
    }
}
