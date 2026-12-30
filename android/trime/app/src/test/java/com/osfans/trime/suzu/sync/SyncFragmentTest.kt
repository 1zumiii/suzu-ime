/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync

import android.os.Looper
import android.view.View
import androidx.appcompat.app.AppCompatActivity
import androidx.preference.Preference
import com.osfans.trime.R
import com.osfans.trime.suzu.TrimeApplicationStartupShadow
import kotlinx.coroutines.flow.MutableStateFlow
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertSame
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.Robolectric
import org.robolectric.RobolectricTestRunner
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config

/** 同步页：蓝牙开关和设备变化时只增减有变化的行。整行换新会让页面闪一下 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], instrumentedPackages = ["com.osfans.trime"], shadows = [TrimeApplicationStartupShadow::class], qualifiers = "w400dp-h2400dp")
class SyncFragmentTest {
    @Suppress("UNCHECKED_CAST")
    private val state =
        SuzuSync::class.java.getDeclaredField("_state").apply { isAccessible = true }.get(SuzuSync) as MutableStateFlow<SuzuSync.State>

    @Test
    fun `开关蓝牙时其他行不重建`() {
        val old = state.value
        val activity = Robolectric.buildActivity(AppCompatActivity::class.java).apply { get().setTheme(R.style.Theme_TrimeAppTheme) }.setup().get()
        val f = SyncFragment()
        activity.supportFragmentManager.beginTransaction().add(android.R.id.content, f).commitNow()

        fun set(s: SuzuSync.State) {
            state.value = s
            shadowOf(Looper.getMainLooper()).idle()
            val root = activity.window.decorView
            root.measure(View.MeasureSpec.makeMeasureSpec(800, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(4800, View.MeasureSpec.EXACTLY))
            root.layout(0, 0, 800, 4800)
            shadowOf(Looper.getMainLooper()).idle()
        }

        fun row(key: String) = f.findPreference<Preference>(key)

        fun view(key: String): View? {
            val list = f.listView
            return (0 until list.childCount).map(list::getChildAt).firstOrNull { v ->
                v.findViewById<android.widget.TextView>(android.R.id.title)?.text == row(key)?.title
            }
        }
        try {
            val off = old.copy(running = true, nearbyOn = false, nearby = emptyList(), peers = emptyList())
            set(off)
            val switch = row("sync_nearby_switch")
            val rows = listOf("sync_nearby_switch", "sync_self_name")
            val views = rows.associateWith { view(it) }
            views.forEach { (k, v) -> assertNotNull(k, v) }

            fun hints() = (0 until switch!!.parent!!.preferenceCount).map { switch.parent!!.getPreference(it).key }.filter { it.startsWith("nearby_") }
            assertEquals(0, hints().size)

            set(off.copy(nearbyOn = true))
            assertSame(switch, row("sync_nearby_switch"))
            assertEquals(1, hints().size)
            rows.forEach { assertSame("$it 的画面换了新的", views[it], view(it)) }

            // 发现设备：排在提示前面，已有的行不动
            set(off.copy(nearbyOn = true, nearby = listOf(SuzuSync.Nearby("a", "Mac", "macos"))))
            assertEquals("nearby_a", hints().first())
            rows.forEach { assertSame("$it 的画面换了新的", views[it], view(it)) }

            set(off)
            assertEquals(0, hints().size)
            assertNull(row("nearby_a"))
            rows.forEach { assertSame("$it 的画面换了新的", views[it], view(it)) }
        } finally {
            state.value = old
        }
    }
}
