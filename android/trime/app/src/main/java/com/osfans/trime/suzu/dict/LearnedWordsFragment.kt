/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.dict

import android.annotation.SuppressLint
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.graphics.drawable.GradientDrawable
import android.os.Bundle
import android.util.TypedValue
import android.view.Gravity
import android.view.LayoutInflater
import android.view.Menu
import android.view.MenuInflater
import android.view.MenuItem
import android.view.View
import android.view.ViewGroup
import android.widget.LinearLayout
import android.widget.TextView
import androidx.activity.OnBackPressedCallback
import androidx.appcompat.widget.Toolbar
import androidx.core.content.ContextCompat
import androidx.core.view.MenuProvider
import androidx.core.view.ViewCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.isVisible
import androidx.core.widget.TextViewCompat
import androidx.core.widget.doAfterTextChanged
import androidx.fragment.app.Fragment
import androidx.fragment.app.activityViewModels
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.lifecycleScope
import androidx.recyclerview.widget.LinearLayoutManager
import androidx.recyclerview.widget.RecyclerView
import com.google.android.material.R as MR
import com.google.android.material.checkbox.MaterialCheckBox
import com.google.android.material.chip.Chip
import com.google.android.material.divider.MaterialDivider
import com.google.android.material.progressindicator.LinearProgressIndicator
import com.google.android.material.textfield.TextInputEditText
import com.google.android.material.textfield.TextInputLayout
import com.osfans.trime.R
import com.osfans.trime.core.RimeApi
import com.osfans.trime.daemon.RimeSession
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.mdi
import com.osfans.trime.ui.common.pickSheet
import com.osfans.trime.ui.common.settingsSheet
import com.osfans.trime.ui.common.themeColor
import com.osfans.trime.ui.main.MainViewModel
import com.osfans.trime.util.toast
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import timber.log.Timber
import java.text.NumberFormat

/** 已学习词汇：搜索，按日期筛选，单条、多选删除，或全部清空 */
class LearnedWordsFragment() : Fragment() {
    internal constructor(session: RimeSession) : this() {
        this.session = session
    }

    private var session: RimeSession? = null
    private val viewModel: MainViewModel by activityViewModels()

    private var filter = LearnedFilter()
    private var page = LearnedPage(allTotal = 0)
    private var entries = listOf<LearnedWord>()
    private var selecting = false
    private var selection = LearnedSelection()
    private var loading = false
    private var busy = false
    private var failed = false
    private var seq = 0
    private var debounce: Job? = null

    private lateinit var search: TextInputEditText
    private lateinit var dateChip: Chip
    private lateinit var sortChip: Chip
    private lateinit var status: TextView
    private lateinit var progress: LinearProgressIndicator
    private lateinit var message: TextView
    private lateinit var list: RecyclerView
    private var menu: Menu? = null
    private val adapter = WordAdapter()

    private val back = object : OnBackPressedCallback(false) {
        override fun handleOnBackPressed() = select(false)
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val day = arguments?.getInt(ARG_DAY, ANY_DAY) ?: ANY_DAY
        if (day != ANY_DAY) filter = filter.copy(range = LearnedRange.Day(day))
    }

    override fun onCreateView(inflater: LayoutInflater, container: ViewGroup?, savedInstanceState: Bundle?): View {
        val ctx = requireContext()
        val density = ctx.resources.displayMetrics.density
        fun dp(v: Int) = (v * density).toInt()
        fun row() = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT)

        val field = TextInputLayout(ctx, null, MR.attr.textInputOutlinedStyle).apply {
            hint = getString(R.string.suzu_learned_search)
            endIconMode = TextInputLayout.END_ICON_CLEAR_TEXT
            startIconDrawable = ctx.mdi("magnify")
            val r = dp(28).toFloat()
            setBoxCornerRadii(r, r, r, r)
        }
        search = TextInputEditText(field.context).apply {
            isSingleLine = true
            setText(filter.query)
            doAfterTextChanged {
                val query = it?.toString()?.trim().orEmpty()
                debounce?.cancel()
                debounce = viewLifecycleOwner.lifecycleScope.launch {
                    delay(180)
                    if (query != filter.query) show(filter.copy(query = query))
                }
            }
        }
        field.addView(search)

        fun chip(onClick: () -> Unit) = Chip(ctx).apply {
            closeIcon = ctx.mdi("menu_down", ctx.themeColor(MR.attr.colorOnSurfaceVariant), 18)
            isCloseIconVisible = true
            setOnClickListener { onClick() }
            setOnCloseIconClickListener { onClick() }
        }
        dateChip = chip(::pickDate)
        sortChip = chip(::pickSort)
        status = text(ctx, MR.style.TextAppearance_Material3_BodySmall).apply { gravity = Gravity.END }
        progress = LinearProgressIndicator(ctx).apply { isIndeterminate = true }
        message = text(ctx, MR.style.TextAppearance_Material3_BodyMedium).apply {
            gravity = Gravity.CENTER
            setPadding(dp(24), dp(36), dp(24), dp(36))
        }
        list = RecyclerView(ctx).apply {
            layoutManager = LinearLayoutManager(ctx)
            adapter = this@LearnedWordsFragment.adapter
            itemAnimator = null
            clipToPadding = false
            addOnScrollListener(object : RecyclerView.OnScrollListener() {
                override fun onScrolled(rv: RecyclerView, dx: Int, dy: Int) {
                    val last = (rv.layoutManager as LinearLayoutManager).findLastVisibleItemPosition()
                    if (dy > 0 && last >= entries.size - 20 && entries.size < page.total && !loading && !busy) load(append = true)
                }
            })
            ViewCompat.setOnApplyWindowInsetsListener(this) { v, insets ->
                v.setPadding(0, 0, 0, insets.getInsets(WindowInsetsCompat.Type.navigationBars()).bottom + dp(24))
                insets
            }
        }
        return LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            layoutParams = ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)
            setPadding(dp(16), dp(8), dp(16), 0)
            addView(field, row())
            addView(
                LinearLayout(ctx).apply {
                    orientation = LinearLayout.HORIZONTAL
                    gravity = Gravity.CENTER_VERTICAL
                    addView(dateChip)
                    addView(sortChip, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply { marginStart = dp(8) })
                    addView(status, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply { marginStart = dp(8) })
                },
                row().apply { topMargin = dp(4) },
            )
            addView(progress, row().apply { bottomMargin = dp(4) })
            addView(message, row())
            addView(list, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f))
        }
    }

    override fun onViewCreated(view: View, savedInstanceState: Bundle?) {
        super.onViewCreated(view, savedInstanceState)
        requireActivity().onBackPressedDispatcher.addCallback(viewLifecycleOwner, back)
        val toolbar = requireActivity().findViewById<Toolbar>(R.id.toolbar)
        toolbar.addMenuProvider(object : MenuProvider {
            override fun onCreateMenu(menu: Menu, menuInflater: MenuInflater) {
                val tint = toolbar.themeColor(MR.attr.colorOnSurfaceVariant)
                fun item(id: Int, icon: String) = menu.add(0, id, 0, id).apply {
                    this.icon = toolbar.context.mdi(icon, tint)
                    setShowAsAction(MenuItem.SHOW_AS_ACTION_ALWAYS)
                }
                item(R.string.suzu_learned_select, "checkbox_multiple_marked_outline")
                item(R.string.suzu_learned_select_all, "select_all")
                item(R.string.suzu_learned_delete_selected, "delete_outline")
                menu.add(0, R.string.suzu_learned_clear, 1, R.string.suzu_learned_clear)
                this@LearnedWordsFragment.menu = menu
                renderMenu()
            }

            override fun onMenuItemSelected(menuItem: MenuItem): Boolean {
                when (menuItem.itemId) {
                    R.string.suzu_learned_select -> select(true)
                    R.string.suzu_learned_select_all -> {
                        // 已经全选时再点一次就全不选
                        selection.setAll(selection.count(page.total) < page.total)
                        render()
                    }
                    R.string.suzu_learned_delete_selected -> confirmSelected()
                    R.string.suzu_learned_clear -> confirmClear()
                    else -> return false
                }
                return true
            }
        }, viewLifecycleOwner, Lifecycle.State.RESUMED)
        render()
        load(append = false)
    }

    override fun onDestroyView() {
        debounce?.cancel()
        seq++
        menu = null
        super.onDestroyView()
    }

    private fun show(next: LearnedFilter) {
        if (!next.sameWords(filter)) selection = LearnedSelection()
        filter = next
        list.scrollToPosition(0)
        load(append = false)
    }

    private fun select(on: Boolean) {
        selecting = on
        selection = LearnedSelection()
        back.isEnabled = on
        render()
    }

    private suspend fun <T> engine(block: suspend RimeApi.() -> T): T = (session ?: viewModel.rime).runOnReady(block)

    /** [keep] 为 true 时重新读已经显示的那些，列表位置不变 */
    private fun load(append: Boolean, keep: Boolean = false) {
        val mine = ++seq
        val query = filter
        val offset = if (append) entries.size else 0
        val limit = if (keep) maxOf(PAGE, entries.size) else PAGE
        loading = true
        failed = false
        render()
        viewLifecycleOwner.lifecycleScope.launch {
            val result = runCatching { engine { listLearnedWords(query, offset, limit) } }
                .onFailure { if (it is CancellationException) throw it }
                .mapCatching { LearnedPage.parse(it).getOrThrow() }
            if (mine != seq) return@launch
            loading = false
            result.onSuccess { next ->
                page = next
                entries = if (append) (entries + next.entries).distinctBy { it.id } else next.entries
            }.onFailure {
                Timber.w(it, "Learned words load failed")
                failed = true
            }
            render()
        }
    }

    /** 改完重新读；[block] 返回是否成功 */
    private fun change(block: suspend RimeApi.() -> Boolean) {
        if (busy) return
        busy = true
        render()
        viewLifecycleOwner.lifecycleScope.launch {
            val ok = runCatching { engine(block) }
                .onFailure { if (it is CancellationException) throw it }
                .getOrDefault(false)
            busy = false
            if (!ok) context?.toast(R.string.suzu_learned_change_failed)
            load(append = false, keep = true)
        }
    }

    private fun pickDate() {
        val ctx = requireContext()
        val ranges = listOf(LearnedRange.All, LearnedRange.Recent(7), LearnedRange.Recent(30)) + page.days.map { LearnedRange.Day(it.day) }
        val labels = ranges.map { r ->
            val n = (r as? LearnedRange.Day)?.let { d -> page.days.first { it.day == d.day }.count }
            if (n == null) r.title(ctx) else getString(R.string.suzu_learned_day_with_count, r.title(ctx), format(n))
        }
        ctx.pickSheet("calendar_range", getString(R.string.suzu_learned_filter_date), labels, ranges.indexOf(filter.range)) {
            show(filter.copy(range = ranges[it]))
        }
    }

    private fun pickSort() = requireContext().pickSheet("sort", getString(R.string.suzu_learned_sort), sorts(), if (filter.byCount) 1 else 0) {
        show(filter.copy(byCount = it == 1))
    }

    private fun sorts() = listOf(getString(R.string.suzu_learned_sort_recent), getString(R.string.suzu_learned_sort_count))

    private fun meta(word: LearnedWord) =
        "${word.pinyin} · ${getString(R.string.suzu_learned_times, format(word.count))} · ${LearnedDate.title(requireContext(), word.day)}"

    private fun showWord(word: LearnedWord) {
        val ctx = requireContext()
        ctx.settingsSheet(
            icon = "format_text",
            title = word.text,
            message = "${meta(word)}\n${getString(R.string.suzu_learned_delete_message)}",
            confirm = SheetButton(getString(R.string.suzu_learned_delete)) { change { removePhrases(word.id) >= 0 } },
            cancel = getString(android.R.string.cancel),
            extra = SheetButton(getString(android.R.string.copy)) {
                ContextCompat.getSystemService(ctx, ClipboardManager::class.java)?.setPrimaryClip(ClipData.newPlainText(null, word.text))
            },
            destructive = true,
        ).show()
    }

    private fun confirmSelected() {
        val count = selection.count(page.total)
        if (count == 0) return
        if (selection.isEverything(filter)) return confirmClear()
        val query = filter
        val all = selection.all
        val marked = selection.marked.joinToString("\n")
        requireContext().settingsSheet(
            icon = "delete_outline",
            title = getString(R.string.suzu_learned_delete_n, format(count)),
            message = getString(R.string.suzu_learned_delete_message),
            confirm = SheetButton(getString(R.string.suzu_learned_delete)) {
                select(false)
                change {
                    val (from, to) = query.range.bounds()
                    (if (all) removePhrasesMatching(query.query, from, to, marked) else removePhrases(marked)) >= 0
                }
            },
            cancel = getString(android.R.string.cancel),
            destructive = true,
        ).show()
    }

    private fun confirmClear() {
        requireContext().settingsSheet(
            icon = "delete_outline",
            title = getString(R.string.suzu_learned_clear_title),
            message = getString(R.string.suzu_learned_clear_message),
            confirm = SheetButton(getString(R.string.suzu_learned_clear_confirm)) {
                select(false)
                change { clearPhrases() }
            },
            cancel = getString(android.R.string.cancel),
            destructive = true,
        ).show()
    }

    private fun format(n: Int) = NumberFormat.getIntegerInstance().format(n)

    private fun renderMenu() {
        val m = menu ?: return
        m.findItem(R.string.suzu_learned_select)?.isVisible = !selecting && entries.isNotEmpty()
        m.findItem(R.string.suzu_learned_select_all)?.isVisible = selecting
        m.findItem(R.string.suzu_learned_delete_selected)?.apply {
            isVisible = selecting
            isEnabled = !busy && selection.count(page.total) > 0
            icon?.alpha = if (isEnabled) 255 else 97
        }
        m.findItem(R.string.suzu_learned_clear)?.isVisible = !selecting && (page.allTotal > 0 || page.activity.isNotEmpty())
    }

    private fun render() {
        val ctx = context ?: return
        dateChip.text = filter.range.title(ctx)
        sortChip.text = sorts()[if (filter.byCount) 1 else 0]
        status.text = if (selecting) {
            getString(R.string.suzu_learned_selected, format(selection.count(page.total)))
        } else {
            getString(R.string.suzu_deleted_count_all, page.total)
        }
        // 占着位置，出现和消失时列表不跳
        progress.visibility = if (loading || busy) View.VISIBLE else View.INVISIBLE
        message.isVisible = entries.isEmpty() && !loading
        message.text = getString(
            when {
                failed -> R.string.suzu_learned_load_failed
                page.allTotal == 0 && page.activity.isEmpty() -> R.string.suzu_learned_empty
                filter.query.isEmpty() && page.activity.any { LearnedRange.Day(it.day) == filter.range && it.count > 0 } -> R.string.suzu_learned_replaced
                else -> R.string.suzu_learned_no_match
            },
        )
        list.isVisible = entries.isNotEmpty()
        @SuppressLint("NotifyDataSetChanged")
        adapter.notifyDataSetChanged()
        renderMenu()
    }

    private fun text(ctx: Context, style: Int, color: Int = MR.attr.colorOnSurfaceVariant) = TextView(ctx).apply {
        TextViewCompat.setTextAppearance(this, style)
        setTextColor(ctx.themeColor(color))
    }

    private class WordHolder(val row: LinearLayout, val check: MaterialCheckBox, val word: TextView, val meta: TextView, val divider: View) :
        RecyclerView.ViewHolder(row.parent as View)

    private inner class WordAdapter : RecyclerView.Adapter<WordHolder>() {
        override fun getItemCount() = entries.size

        override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): WordHolder {
            val ctx = parent.context
            val density = ctx.resources.displayMetrics.density
            fun dp(v: Int) = (v * density).toInt()
            val check = MaterialCheckBox(ctx).apply {
                isClickable = false
                isFocusable = false
            }
            val word = text(ctx, MR.style.TextAppearance_Material3_BodyLarge, MR.attr.colorOnSurface)
            val meta = text(ctx, MR.style.TextAppearance_Material3_BodySmall)
            val row = LinearLayout(ctx).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                minimumHeight = dp(64)
                setPadding(dp(16), dp(8), dp(16), dp(8))
                val ripple = TypedValue()
                ctx.theme.resolveAttribute(android.R.attr.selectableItemBackground, ripple, true)
                setBackgroundResource(ripple.resourceId)
                addView(check)
                addView(
                    LinearLayout(ctx).apply {
                        orientation = LinearLayout.VERTICAL
                        addView(word)
                        addView(meta)
                    },
                    LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f),
                )
            }
            val divider = MaterialDivider(ctx).apply { dividerInsetStart = dp(16) }
            LinearLayout(ctx).apply {
                orientation = LinearLayout.VERTICAL
                clipToOutline = true
                layoutParams = RecyclerView.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT)
                addView(row)
                addView(divider)
            }
            return WordHolder(row, check, word, meta, divider)
        }

        override fun onBindViewHolder(holder: WordHolder, position: Int) {
            val item = entries[position]
            val ctx = holder.itemView.context
            val r = ctx.resources.getDimension(R.dimen.settings_card_radius)
            val top = if (position == 0) r else 0f
            val bottom = if (position == entries.lastIndex) r else 0f
            holder.itemView.background = GradientDrawable().apply {
                setColor(ctx.themeColor(R.attr.suzuCardColor))
                cornerRadii = floatArrayOf(top, top, top, top, bottom, bottom, bottom, bottom)
            }
            holder.word.text = item.text
            holder.meta.text = meta(item)
            holder.check.isVisible = selecting
            holder.check.isChecked = item.id in selection
            holder.divider.isVisible = position < entries.lastIndex
            holder.row.setOnClickListener {
                if (busy) return@setOnClickListener
                if (selecting) toggle(item) else showWord(item)
            }
            holder.row.setOnLongClickListener {
                if (selecting || busy) return@setOnLongClickListener false
                select(true)
                toggle(item)
                true
            }
        }

        private fun toggle(item: LearnedWord) {
            selection.set(item.id, item.id !in selection)
            render()
        }
    }

    companion object {
        /** 不按某一天筛选。0 是“日期未知”，不能用 */
        const val ANY_DAY = -1
        private const val ARG_DAY = "day"
        private const val PAGE = 100
    }
}
