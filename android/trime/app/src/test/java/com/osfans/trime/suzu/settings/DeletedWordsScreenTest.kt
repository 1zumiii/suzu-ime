// SPDX-FileCopyrightText: 2026 1zumiii
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.settings

import android.app.Application
import android.os.Looper
import android.view.ViewGroup
import android.widget.LinearLayout
import android.widget.TextView
import androidx.appcompat.widget.Toolbar
import androidx.core.view.descendants
import androidx.core.view.isVisible
import androidx.fragment.app.FragmentActivity
import com.osfans.trime.R
import com.osfans.trime.core.RimeApi
import com.osfans.trime.daemon.RimeSession
import com.osfans.trime.data.userdict.UserDictManager
import com.osfans.trime.suzu.dict.DeletedWordsFragment
import com.osfans.trime.ui.common.CardPreferenceAdapter
import com.osfans.trime.ui.main.settings.userdict.UserDictionaryFragment
import kotlinx.coroutines.CoroutineScope
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.Robolectric
import org.robolectric.RobolectricTestRunner
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import org.robolectric.annotation.Implementation
import org.robolectric.annotation.Implements
import java.lang.reflect.Proxy

private class DeletedWordsSession : RimeSession {
    private var first = true
    private val api = Proxy.newProxyInstance(RimeApi::class.java.classLoader, arrayOf(RimeApi::class.java)) { _, method, _ ->
        check(method.name == "listDeletedWords")
        if (first) {
            first = false
            throw AbstractMethodError("RimeApi.listDeletedWords")
        }
        """{"status":0,"entries":[],"total":0,"all_total":0}"""
    } as RimeApi

    override suspend fun <T> runOnReady(block: suspend RimeApi.() -> T) = block(api)
    override fun <T> run(block: suspend RimeApi.() -> T): T = error("unexpected")
    override fun runIfReady(block: suspend RimeApi.() -> Unit) = error("unexpected")
    override val lifecycleScope: CoroutineScope get() = error("unexpected")
}

@Implements(UserDictManager::class)
class LocalDictionariesShadow {
    companion object {
        @JvmStatic
        @Implementation
        fun getUserDictList() = arrayOf("suzu", "melt_eng")
    }
}

@RunWith(RobolectricTestRunner::class)
@Config(
    sdk = [34], application = Application::class, qualifiers = "zh-rCN",
)
class DeletedWordsScreenTest {
    @Test
    @Config(instrumentedPackages = ["com.osfans.trime.data.userdict"], shadows = [LocalDictionariesShadow::class])
    fun deletedWordsHaveTheirOwnCardBelowLocalDictionaries() {
        val controller = Robolectric.buildActivity(FragmentActivity::class.java)
        val activity = controller.get()
        activity.setTheme(R.style.Theme_TrimeAppTheme_Pleroma)
        controller.setup()
        val screen = UserDictionaryFragment()
        activity.supportFragmentManager.beginTransaction().add(android.R.id.content, screen).commitNow()
        shadowOf(Looper.getMainLooper()).idle()
        val adapter = screen.listView.adapter as CardPreferenceAdapter
        val positions = 0 until adapter.itemCount
        val add = positions.single { adapter.getItem(it)?.title == activity.getString(R.string.user_dict_add) }
        val entry = positions.single { adapter.getItem(it)?.title == "小黑屋" }
        assertTrue(entry > add && adapter.isLastInCard(add))
        assertTrue(adapter.isFirstInCard(entry) && adapter.isLastInCard(entry))
        controller.pause().stop().destroy()
    }

    @Test
    fun failedQueryHidesExceptionAndZeroCountAndRetryShowsEmptyState() {
        val controller = Robolectric.buildActivity(FragmentActivity::class.java)
        val activity = controller.get()
        activity.setTheme(R.style.Theme_TrimeAppTheme_Pleroma)
        controller.setup()
        val toolbar = Toolbar(activity).apply { id = R.id.toolbar }
        activity.setContentView(LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            addView(toolbar)
            addView(android.widget.FrameLayout(activity).apply { id = android.R.id.list })
        })
        val screen = DeletedWordsFragment(DeletedWordsSession())
        activity.supportFragmentManager.beginTransaction().add(android.R.id.list, screen).commitNow()
        val labels = (screen.requireView() as ViewGroup).descendants.filterIsInstance<TextView>().filter { it.isVisible }
        shadowOf(Looper.getMainLooper()).idle()
        assertTrue(labels.any { it.text == activity.getString(R.string.suzu_deleted_load_failed) })
        assertFalse(labels.any { "RimeApi" in it.text || it.text == activity.getString(R.string.suzu_deleted_count_all, 0) })
        labels.single { it.text == activity.getString(R.string.suzu_deleted_retry) }.performClick()
        shadowOf(Looper.getMainLooper()).idle()
        assertTrue(labels.map { it.text }.toList().toString(), labels.any { it.text == activity.getString(R.string.suzu_deleted_empty) })
        assertFalse(labels.any { it.text == activity.getString(R.string.suzu_deleted_retry) })
        controller.pause().stop().destroy()
    }
}
