// SPDX-FileCopyrightText: 2026 1zumiii
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.settings

import android.app.Application
import android.os.Looper
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import androidx.appcompat.widget.Toolbar
import androidx.core.view.descendants
import androidx.core.view.isVisible
import androidx.fragment.app.FragmentActivity
import androidx.recyclerview.widget.RecyclerView
import com.osfans.trime.R
import com.osfans.trime.core.RimeApi
import com.osfans.trime.daemon.RimeSession
import com.osfans.trime.suzu.dict.LearnedActivity
import com.osfans.trime.suzu.dict.LearnedDate
import com.osfans.trime.suzu.dict.LearnedDay
import com.osfans.trime.suzu.dict.LearnedFilter
import com.osfans.trime.suzu.dict.LearnedPage
import com.osfans.trime.suzu.dict.LearnedRange
import com.osfans.trime.suzu.dict.LearnedSelection
import com.osfans.trime.suzu.dict.LearnedWordsFragment
import kotlinx.coroutines.CoroutineScope
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.Robolectric
import org.robolectric.RobolectricTestRunner
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import java.lang.reflect.Proxy

/** 记下页面发给引擎的调用，按筛选条件返回假数据 */
internal class LearnedSession(private val today: Int) : RimeSession {
    val calls = mutableListOf<List<Any?>>()
    private val api = Proxy.newProxyInstance(RimeApi::class.java.classLoader, arrayOf(RimeApi::class.java)) { _, method, args ->
        calls += listOf<Any?>(method.name) + args.dropLast(1)
        when (method.name) {
            "listPhrases" -> {
                val words = listOf("甲乙" to "jia yi", "丙丁" to "bing ding", "戊己" to "wu ji").joinToString(",") { (text, code) ->
                    """{"code":"$code","pinyin":"$code","text":"$text","count":3,"day":$today}"""
                }
                """{"entries":[$words],"days":[{"day":$today,"count":3}],"activity":[{"day":$today,"count":9}],"total":3,"all_total":3}"""
            }
            "removePhrases", "removePhrasesMatching" -> 1
            else -> error(method.name)
        }
    } as RimeApi

    override suspend fun <T> runOnReady(block: suspend RimeApi.() -> T) = block(api)
    override fun <T> run(block: suspend RimeApi.() -> T): T = error("unexpected")
    override fun runIfReady(block: suspend RimeApi.() -> Unit) = error("unexpected")
    override val lifecycleScope: CoroutineScope get() = error("unexpected")
}

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = Application::class, qualifiers = "zh-rCN")
class LearnedWordsTest {
    @Test
    fun activityCountsAcrossMonthsAndYears() {
        // 2027-01-05 是星期二
        val a = LearnedActivity(
            listOf(LearnedDay(20261224, 5), LearnedDay(20270103, 2), LearnedDay(20270104, 8), LearnedDay(0, 7)),
            today = 20270105,
        )
        assertEquals(2, a.streak) // 今天还没有，从昨天算起
        assertEquals(LearnedDay(20270104, 8), a.peak)
        assertEquals(5, a.average)
        assertEquals(10, a.recent(7))
        val bars = a.bars()
        assertEquals(30, bars.size)
        assertEquals(20261207, bars.first().day)
        assertTrue(bars.last().today)
        assertEquals(5, bars.single { it.day == 20261224 }.count)
        val grid = a.weeks(12)
        assertEquals(11 * 7 + 2, grid.cells.size)
        assertEquals(LearnedActivity.Cell(20270105, 11, 1, 0), grid.cells.last())
        assertEquals(LearnedActivity.Cell(20261224, 9, 3, 5), grid.cells.single { it.count == 5 })
        assertEquals(0, LearnedActivity.tier(0, 5))
        assertEquals(1, LearnedActivity.tier(1, 100))
        assertEquals(4, LearnedActivity.tier(5, 5))
    }

    @Test
    fun rangesAndSelection() {
        assertEquals(20261230 to 0, LearnedRange.Recent(7).bounds(20270105))
        assertEquals(20261224 to 20261224, LearnedRange.Day(20261224).bounds())
        assertEquals(0 to 1, LearnedRange.Day(0).bounds())
        assertTrue(LearnedPage.parse("""{"status":3,"error":"x"}""").isFailure)
        val s = LearnedSelection()
        s.set("a", true)
        assertTrue("a" in s && "b" !in s && s.count(9) == 1)
        s.setAll(true)
        assertTrue(s.isEverything(LearnedFilter(byCount = true)))
        assertFalse(s.isEverything(LearnedFilter("a")) || s.isEverything(LearnedFilter(range = LearnedRange.Recent(7))))
        s.set("b", false)
        assertFalse(s.isEverything(LearnedFilter()))
        assertTrue("z" in s && "b" !in s && s.count(9) == 8 && s.marked == setOf("b"))
    }

    @Test
    fun openingADayFiltersAndSelectAllDeletesOnlyThatDay() {
        val today = LearnedDate.today()
        val controller = Robolectric.buildActivity(FragmentActivity::class.java)
        val activity = controller.get()
        activity.setTheme(R.style.Theme_TrimeAppTheme_Pleroma)
        controller.setup()
        val toolbar = Toolbar(activity).apply { id = R.id.toolbar }
        activity.setContentView(LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            addView(toolbar)
            addView(FrameLayout(activity).apply { id = android.R.id.list }, LinearLayout.LayoutParams(1080, 1800))
        })
        val session = LearnedSession(today)
        val screen = LearnedWordsFragment(session).apply { arguments = android.os.Bundle().apply { putInt("day", today) } }
        activity.supportFragmentManager.beginTransaction().add(android.R.id.list, screen).commitNow()
        fun settle() {
            shadowOf(Looper.getMainLooper()).idle()
            activity.window.decorView.measure(View.MeasureSpec.makeMeasureSpec(1080, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(2000, View.MeasureSpec.EXACTLY))
            activity.window.decorView.layout(0, 0, 1080, 2000)
        }
        settle()
        assertEquals(listOf("listPhrases", "", today, today, false, 0, 100), session.calls.single())
        val list = (screen.requireView() as ViewGroup).descendants.filterIsInstance<RecyclerView>().single()
        assertEquals(3, list.childCount)
        val menu = toolbar.menu
        assertFalse(menu.findItem(R.string.suzu_learned_select_all).isVisible)

        // 长按进入多选，全选后去掉一条
        (list.getChildAt(0) as ViewGroup).getChildAt(0).performLongClick()
        settle()
        val status = activity.getString(R.string.suzu_learned_selected, "1")
        assertTrue((screen.requireView() as ViewGroup).descendants.filterIsInstance<TextView>().any { it.isVisible && it.text == status })
        menu.performIdentifierAction(R.string.suzu_learned_select_all, 0)
        settle()
        (list.getChildAt(1) as ViewGroup).getChildAt(0).performClick()
        settle()
        menu.performIdentifierAction(R.string.suzu_learned_delete_selected, 0)
        settle()
        val sheet = org.robolectric.shadows.ShadowDialog.getLatestDialog()
        val delete = (sheet.window!!.decorView as ViewGroup).descendants.filterIsInstance<TextView>()
            .single { it.text == activity.getString(R.string.suzu_learned_delete) }
        delete.performClick()
        settle()
        assertEquals(listOf("removePhrasesMatching", "", today, today, "bing ding\t丙丁"), session.calls.single { it[0] == "removePhrasesMatching" })
        assertEquals("listPhrases", session.calls.last()[0])
        assertFalse(menu.findItem(R.string.suzu_learned_select_all).isVisible)
        controller.pause().stop().destroy()
    }
}
