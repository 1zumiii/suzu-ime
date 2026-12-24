/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.dict

import android.content.Context
import android.graphics.drawable.GradientDrawable
import android.os.Build
import android.os.Bundle
import android.text.SpannableString
import android.text.Spanned
import android.text.TextUtils
import android.text.style.ForegroundColorSpan
import android.text.style.RelativeSizeSpan
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.ImageButton
import android.widget.LinearLayout
import android.widget.TextView
import androidx.core.widget.TextViewCompat
import androidx.fragment.app.activityViewModels
import androidx.lifecycle.lifecycleScope
import androidx.navigation.fragment.findNavController
import androidx.preference.Preference
import androidx.preference.PreferenceScreen
import androidx.preference.PreferenceViewHolder
import androidx.preference.SwitchPreferenceCompat
import com.google.android.material.R as MR
import com.osfans.trime.R
import com.osfans.trime.suzu.settings.InferenceModePreference
import com.osfans.trime.suzu.settings.RankSettings
import com.osfans.trime.suzu.settings.addMappings
import com.osfans.trime.ui.common.FullBleed
import com.osfans.trime.ui.common.PaddingPreferenceFragment
import com.osfans.trime.ui.common.mdi
import com.osfans.trime.ui.common.mdiIcon
import com.osfans.trime.ui.common.themeColor
import com.osfans.trime.ui.main.MainViewModel
import com.osfans.trime.ui.main.NavigationRoute
import com.osfans.trime.util.addPreference
import com.osfans.trime.util.navigateWithAnim
import com.osfans.trime.util.toast
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.launch
import timber.log.Timber
import java.text.NumberFormat

/** 个人词汇系统（Mneme）：自动学到的词，和手动填写的候选映射 */
class PersonalWordsFragment : PaddingPreferenceFragment() {
    private val viewModel: MainViewModel by activityViewModels()
    private var tab = 0
    private var overview: LearnedOverviewPreference? = null
    private var page: LearnedPage? = null

    override fun onCreatePreferences(savedInstanceState: Bundle?, rootKey: String?) {
        tab = savedInstanceState?.getInt(TAB) ?: 0
        build()
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        outState.putInt(TAB, tab)
    }

    private fun build() {
        val ctx = requireContext()
        overview = null
        preferenceScreen = preferenceManager.createPreferenceScreen(ctx).apply {
            addPreference(
                InferenceModePreference(
                    ctx,
                    listOf(getString(R.string.suzu_learned_tab_auto), getString(R.string.emoji_custom)),
                    fusedIcon = false,
                ) {
                    tab = it
                    build()
                    if (it == 0) load()
                }.apply { selected = tab },
            )
            if (tab == 1) addMappings(ctx, ::build) else addLearning(ctx)
        }
    }

    private fun PreferenceScreen.addLearning(ctx: Context) {
        addPreference(
            SwitchPreferenceCompat(ctx).apply {
                isPersistent = false
                isIconSpaceReserved = false
                isSingleLineTitle = false
                title = getString(R.string.suzu_learned_switch)
                summary = getString(R.string.suzu_learned_switch_summary)
                isChecked = RankSettings.cached(RankSettings.Field.Phrases) != 0.0
                setOnPreferenceChangeListener { p, on ->
                    runCatching { RankSettings.save(mapOf(RankSettings.Field.Phrases to if (on as Boolean) 1.0 else 0.0)) }
                        .onFailure { ctx.toast(ctx.getString(R.string.suzu_save_failed, it.message)) }
                    (p as SwitchPreferenceCompat).isChecked = RankSettings.cached(RankSettings.Field.Phrases) != 0.0
                    false // 以写入后的实际值为准
                }
            },
        )
        overview = LearnedOverviewPreference(ctx) { open(it) }.also {
            it.page = page
            addPreference(it)
        }
        addPreference(getString(R.string.suzu_learned_manage)) { open(null) }
        getPreference(preferenceCount - 1).mdiIcon("format_list_bulleted")
    }

    private fun open(day: Int?) = findNavController().navigateWithAnim(NavigationRoute.LearnedWords(day ?: LearnedWordsFragment.ANY_DAY))

    override fun onStart() {
        super.onStart()
        load()
    }

    override fun onResume() {
        super.onResume()
        // 名字和标题同一行，字小一些
        val ctx = requireContext()
        val title = getString(R.string.suzu_personal_words)
        val text = SpannableString("$title  Mneme").apply {
            setSpan(RelativeSizeSpan(0.62f), title.length, length, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
            setSpan(ForegroundColorSpan(ctx.themeColor(MR.attr.colorOnSurfaceVariant)), title.length, length, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
        }
        viewModel.setToolbarTitle(text)
    }

    private fun load() {
        if (tab != 0) return
        lifecycleScope.launch {
            val result = runCatching { viewModel.rime.runOnReady { listLearnedWords(LearnedFilter(), 0, 1) } }
                .onFailure { if (it is CancellationException) throw it }
                .mapCatching { LearnedPage.parse(it).getOrThrow() }
                .onFailure { Timber.w(it, "Learned words load failed") }
            page = result.getOrNull() ?: return@launch
            overview?.page = page
        }
    }

    private companion object {
        const val TAB = "tab"
    }
}

/** 学习情况：词数、每天的次数图表，和三项小结 */
internal class LearnedOverviewPreference(
    context: Context,
    private val onOpen: (Int) -> Unit,
) : Preference(context),
    FullBleed {
    /** 还没读到时为空，数字显示为横线 */
    var page: LearnedPage? = null
        set(value) {
            field = value
            notifyChanged()
        }
    private var heatmap = false

    init {
        layoutResource = R.layout.preference_full_bleed_frame
        isSelectable = false
        isPersistent = false
    }

    private val density = context.resources.displayMetrics.density
    private fun dp(v: Int) = (v * density).toInt()
    private fun format(n: Int) = NumberFormat.getIntegerInstance().format(n)

    override fun onBindViewHolder(holder: PreferenceViewHolder) {
        super.onBindViewHolder(holder)
        val root = holder.itemView as? FrameLayout ?: return
        val ctx = root.context
        val data = LearnedActivity(page?.activity.orEmpty())
        root.removeAllViews()
        root.setPadding(dp(16), dp(12), dp(16), dp(12))
        root.addView(
            LinearLayout(ctx).apply {
                orientation = LinearLayout.VERTICAL
                addView(summary(ctx, data))
                addView(highlights(ctx, data), matchWidth().apply { topMargin = dp(12) })
            },
        )
    }

    private fun matchWidth() = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT)

    private fun card(ctx: Context) = GradientDrawable().apply {
        setColor(ctx.themeColor(R.attr.suzuCardColor))
        cornerRadius = ctx.resources.getDimension(R.dimen.settings_card_radius)
        val stroke = ctx.themeColor(R.attr.suzuCardStroke)
        if (stroke ushr 24 != 0) setStroke(maxOf(1, dp(1)), stroke)
    }

    private fun text(ctx: Context, value: CharSequence, style: Int, color: Int = MR.attr.colorOnSurfaceVariant) = TextView(ctx).apply {
        text = value
        TextViewCompat.setTextAppearance(this, style)
        setTextColor(ctx.themeColor(color))
        maxLines = 1
        ellipsize = TextUtils.TruncateAt.END
    }

    private fun figure(ctx: Context, value: Int, title: Int, style: Int) = LinearLayout(ctx).apply {
        orientation = LinearLayout.VERTICAL
        addView(text(ctx, if (page == null) DASH else format(value), style, MR.attr.colorOnSurface))
        addView(text(ctx, ctx.getString(title), MR.style.TextAppearance_Material3_BodySmall))
    }

    private fun summary(ctx: Context, data: LearnedActivity) = LinearLayout(ctx).apply {
        orientation = LinearLayout.VERTICAL
        background = card(ctx)
        setPadding(dp(18), dp(16), dp(18), dp(16))
        addView(
            LinearLayout(ctx).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.BOTTOM
                val small = MR.style.TextAppearance_Material3_TitleLarge
                addView(figure(ctx, page?.allTotal ?: 0, R.string.suzu_learned_words, MR.style.TextAppearance_Material3_HeadlineMedium), weight(1.3f))
                addView(figure(ctx, data.recent(1), R.string.suzu_learned_count_today, small), weight(1f))
                addView(figure(ctx, data.recent(7), R.string.suzu_learned_count_week, small), weight(1f))
            },
        )

        val idle = ctx.getString(if (heatmap) R.string.suzu_learned_calendar else R.string.suzu_learned_trend)
        val caption = text(ctx, idle, MR.style.TextAppearance_Material3_LabelLarge)
        addView(
            LinearLayout(ctx).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                addView(caption, weight(1f))
                addView(modeButton(ctx, "chart_bar", R.string.suzu_learned_trend, false))
                addView(modeButton(ctx, "view_grid", R.string.suzu_learned_calendar, true))
            },
            matchWidth().apply { topMargin = dp(12) },
        )
        addView(
            LearnedActivityView(
                ctx,
                data,
                heatmap,
                onHover = { at ->
                    caption.text = if (at == null) {
                        idle
                    } else {
                        val times = if (at.second > 0) ctx.getString(R.string.suzu_learned_times, format(at.second)) else ctx.getString(R.string.suzu_learned_no_record)
                        "${LearnedDate.title(ctx, at.first)} · $times"
                    }
                },
                onOpen = onOpen,
            ),
            matchWidth().apply { topMargin = dp(4) },
        )
        addView(
            text(ctx, ctx.getString(R.string.suzu_learned_chart_hint), MR.style.TextAppearance_Material3_BodySmall),
            matchWidth().apply { topMargin = dp(10) },
        )
    }

    private fun weight(w: Float) = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, w)

    private fun modeButton(ctx: Context, icon: String, label: Int, target: Boolean) = ImageButton(ctx).apply {
        val on = heatmap == target
        setImageDrawable(ctx.mdi(icon, ctx.themeColor(if (on) androidx.appcompat.R.attr.colorPrimary else MR.attr.colorOnSurfaceVariant), 20))
        contentDescription = ctx.getString(label)
        isSelected = on
        background = GradientDrawable().apply {
            cornerRadius = dp(10).toFloat()
            setColor(if (on) ctx.themeColor(MR.attr.colorSurfaceContainerHighest) else 0)
        }
        layoutParams = LinearLayout.LayoutParams(dp(44), dp(40))
        setOnClickListener {
            if (heatmap != target) {
                heatmap = target
                notifyChanged()
            }
        }
    }

    private fun highlights(ctx: Context, data: LearnedActivity) = LinearLayout(ctx).apply {
        orientation = LinearLayout.HORIZONTAL
        val none = ctx.getString(R.string.suzu_learned_empty_short)
        val peak = data.peak
        fun times(n: Int) = ctx.getString(R.string.suzu_learned_n_times, format(n))
        val cells = listOf(
            highlight(
                ctx, "fire", R.string.suzu_learned_streak,
                if (data.streak > 0) ctx.getString(R.string.suzu_learned_n_days, data.streak) else DASH,
                if (data.activeDays > 0) ctx.getString(R.string.suzu_learned_active_days, data.activeDays) else none,
            ),
            highlight(
                ctx, "star_four_points", R.string.suzu_learned_peak,
                peak?.let { times(it.count) } ?: DASH,
                peak?.let { LearnedDate.title(ctx, it.day) } ?: none,
                // 只留最近的一批词，更早的日子只剩次数，点开也没有内容
                peak?.day?.takeIf { day -> page?.days.orEmpty().any { it.day == day && it.count > 0 } }?.let { { onOpen(it) } },
            ),
            highlight(
                ctx, "chart_line", R.string.suzu_learned_average,
                if (data.average > 0) times(data.average) else DASH,
                if (data.total > 0) ctx.getString(R.string.suzu_learned_total, format(data.total)) else none,
            ),
        )
        cells.forEachIndexed { i, v ->
            addView(v, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f).apply { if (i > 0) marginStart = dp(8) })
        }
    }

    private fun highlight(ctx: Context, icon: String, title: Int, value: String, detail: String, onClick: (() -> Unit)? = null): View =
        LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            background = card(ctx)
            setPadding(dp(12), dp(12), dp(8), dp(12))
            addView(
                text(ctx, ctx.getString(title), MR.style.TextAppearance_Material3_LabelMedium).apply {
                    setCompoundDrawablesRelativeWithIntrinsicBounds(ctx.mdi(icon, size = 14), null, null, null)
                    compoundDrawablePadding = dp(4)
                },
            )
            addView(text(ctx, value, MR.style.TextAppearance_Material3_TitleMedium, MR.attr.colorOnSurface), matchWidth().apply { topMargin = dp(4) })
            addView(text(ctx, detail, MR.style.TextAppearance_Material3_BodySmall), matchWidth().apply { topMargin = dp(2) })
            if (onClick != null) {
                val ripple = TypedValue()
                ctx.theme.resolveAttribute(android.R.attr.selectableItemBackground, ripple, true)
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) foreground = ctx.getDrawable(ripple.resourceId)
                clipToOutline = true
                setOnClickListener { onClick() }
            }
        }

    private companion object {
        const val DASH = "—"
    }
}
