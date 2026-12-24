/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.dict

import android.content.Context
import com.osfans.trime.R
import com.osfans.trime.core.RimeApi
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json
import java.util.Calendar
import java.util.GregorianCalendar
import kotlin.math.roundToInt
import kotlin.math.sqrt

@Serializable
data class LearnedWord(
    val code: String = "",
    val pinyin: String = "",
    val text: String = "",
    val count: Int = 0,
    val day: Int = 0,
) {
    /** 也是删除时传给核心的一行 */
    val id: String get() = "$code\t$text"
}

@Serializable
data class LearnedDay(val day: Int = 0, val count: Int = 0)

@Serializable
data class LearnedPage(
    val entries: List<LearnedWord> = emptyList(),
    /** 符合关键词的每天有几条，新的在前 */
    val days: List<LearnedDay> = emptyList(),
    /** 每天学了多少次，不受筛选影响，旧的在前 */
    val activity: List<LearnedDay> = emptyList(),
    val total: Int = 0,
    // 没有默认值：引擎没准备好时返回的内容里没有这一项，解析会失败
    @SerialName("all_total") val allTotal: Int,
) {
    companion object {
        private val json = Json { ignoreUnknownKeys = true }

        fun parse(raw: String): Result<LearnedPage> = runCatching { json.decodeFromString(serializer(), raw) }
    }
}

/** 日期写成 20261224 这样的整数，0 为不知道 */
object LearnedDate {
    private fun number(c: Calendar) = c.get(Calendar.YEAR) * 10000 + (c.get(Calendar.MONTH) + 1) * 100 + c.get(Calendar.DAY_OF_MONTH)

    // 取正午，换夏令时的那天加减天数也不会跨错日子
    private fun calendar(day: Int) = GregorianCalendar(day / 10000, day / 100 % 100 - 1, day % 100, 12, 0)

    fun today() = number(GregorianCalendar())

    fun plus(day: Int, days: Int) = number(calendar(day).apply { add(Calendar.DAY_OF_MONTH, days) })

    /** 星期几，0 为周一 */
    fun weekday(day: Int) = (calendar(day).get(Calendar.DAY_OF_WEEK) + 5) % 7

    fun title(ctx: Context, day: Int, today: Int = today()): String {
        val month = day / 100 % 100
        val date = day % 100
        return when {
            day == 0 -> ctx.getString(R.string.suzu_learned_day_unknown)
            day == today -> ctx.getString(R.string.suzu_learned_today)
            day == plus(today, -1) -> ctx.getString(R.string.suzu_learned_yesterday)
            day / 10000 == today / 10000 -> ctx.getString(R.string.suzu_learned_month_day, month, date)
            else -> ctx.getString(R.string.suzu_learned_year_month_day, day / 10000, month, date)
        }
    }
}

sealed interface LearnedRange {
    data object All : LearnedRange

    /** 最近几天，今天算第一天 */
    data class Recent(val days: Int) : LearnedRange

    data class Day(val day: Int) : LearnedRange

    /** 传给核心的起止日期，0 为不限。日期未知的算作第 0 天 */
    fun bounds(today: Int = LearnedDate.today()): Pair<Int, Int> = when (this) {
        All -> 0 to 0
        is Recent -> LearnedDate.plus(today, 1 - days) to 0
        is Day -> if (day == 0) 0 to 1 else day to day
    }

    fun title(ctx: Context): String = when (this) {
        All -> ctx.getString(R.string.suzu_learned_all_days)
        is Recent -> ctx.getString(R.string.suzu_learned_recent_days, days)
        is Day -> LearnedDate.title(ctx, day)
    }
}

data class LearnedFilter(
    val query: String = "",
    val range: LearnedRange = LearnedRange.All,
    val byCount: Boolean = false,
) {
    /** 换了排序，选中的还在；换了范围或关键词就不算数了 */
    fun sameWords(other: LearnedFilter) = query == other.query && range == other.range
}

suspend fun RimeApi.listLearnedWords(filter: LearnedFilter, offset: Int, limit: Int): String {
    val (from, to) = filter.range.bounds()
    return listPhrases(filter.query, from, to, filter.byCount, offset, limit)
}

/** 选中的词。全选时只记不要的，没有加载出来的也算在内 */
class LearnedSelection {
    var all = false
        private set
    private val mutableMarked = mutableSetOf<String>()

    /** [all] 时是没选的，否则是选了的 */
    val marked: Set<String> get() = mutableMarked

    operator fun contains(id: String) = (id in mutableMarked) != all

    fun count(total: Int) = if (all) (total - mutableMarked.size).coerceAtLeast(0) else mutableMarked.size

    /** 没加筛选又一条不留，就是要清空重来。不能当成逐条删除：删过的词以后不再学习 */
    fun isEverything(filter: LearnedFilter) = all && mutableMarked.isEmpty() && filter.sameWords(LearnedFilter())

    fun set(id: String, on: Boolean) {
        if (on != all) mutableMarked += id else mutableMarked -= id
    }

    fun setAll(on: Boolean) {
        all = on
        mutableMarked.clear()
    }
}

/** 学习情况的统计与图表数据，算法与桌面端相同 */
class LearnedActivity(activity: List<LearnedDay>, private val today: Int = LearnedDate.today()) {
    class Bar(val day: Int, val count: Int, val today: Boolean)

    /** [column] 是第几周，[row] 0 为周一 */
    data class Cell(val day: Int, val column: Int, val row: Int, val count: Int)

    data class MonthTick(val column: Int, val month: Int)

    class Grid(val cells: List<Cell>, val ticks: List<MonthTick>)

    private val active = activity.filter { it.day > 0 && it.count > 0 }
    private val counts = active.groupingBy { it.day }.fold(0) { sum, d -> sum + d.count }

    private fun count(day: Int) = counts[day] ?: 0

    val activeDays get() = counts.size
    val total get() = counts.values.sum()
    val average get() = if (counts.isEmpty()) 0 else (total.toDouble() / counts.size).roundToInt()

    /** 次数相同取较近的一天 */
    val peak: LearnedDay? get() = counts.entries.maxWithOrNull(compareBy({ it.value }, { it.key }))?.let { LearnedDay(it.key, it.value) }

    /** 连续有学习记录的天数，今天还没有时从昨天算起 */
    val streak: Int
        get() {
            var day = if (count(today) > 0) today else LearnedDate.plus(today, -1)
            var n = 0
            while (count(day) > 0) {
                n++
                day = LearnedDate.plus(day, -1)
            }
            return n
        }

    fun recent(days: Int) = (0 until days).sumOf { count(LearnedDate.plus(today, -it)) }

    /** 最近 [days] 天，含今天，旧的在前 */
    fun bars(days: Int = 30) = (days - 1 downTo 0).map { ago ->
        val day = LearnedDate.plus(today, -ago)
        Bar(day, count(day), ago == 0)
    }

    /** 一周一列，最右边是本周；还没到的日子不列 */
    fun weeks(weeks: Int): Grid {
        val start = LearnedDate.plus(today, -LearnedDate.weekday(today) - 7 * (weeks - 1))
        val cells = mutableListOf<Cell>()
        val ticks = mutableListOf<MonthTick>()
        for (column in 0 until weeks) {
            val monday = LearnedDate.plus(start, 7 * column)
            val month = monday / 100 % 100
            // 开头不满三周的月份不标，免得和下个月挤在一起
            if (ticks.lastOrNull()?.month != month && (ticks.isEmpty() || column - ticks.last().column >= 3)) {
                ticks += MonthTick(column, month)
            }
            for (row in 0..6) {
                val day = LearnedDate.plus(monday, row)
                if (day <= today) cells += Cell(day, column, row, count(day))
            }
        }
        return Grid(cells, ticks)
    }

    companion object {
        /** 0～4 档。按平方根分档，次数多的日子才不会全是一个颜色 */
        fun tier(count: Int, max: Int): Int {
            if (count <= 0 || max <= 0) return 0
            if (max == 1) return 4
            val ratio = sqrt(minOf(count, max).toDouble() / max)
            return when {
                ratio < 0.35 -> 1
                ratio < 0.62 -> 2
                ratio < 0.84 -> 3
                else -> 4
            }
        }

        val tierAlpha = floatArrayOf(0f, 0.24f, 0.48f, 0.74f, 1f)
    }
}
