/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.dict

import android.content.Context
import android.graphics.Typeface
import android.os.Bundle
import android.text.Editable
import android.text.TextWatcher
import android.util.TypedValue
import android.view.Gravity
import android.view.LayoutInflater
import android.view.Menu
import android.view.MenuInflater
import android.view.MenuItem
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.EditorInfo
import android.widget.LinearLayout
import android.widget.TextView
import androidx.appcompat.widget.Toolbar
import androidx.core.view.MenuProvider
import androidx.core.view.isVisible
import androidx.core.widget.TextViewCompat
import androidx.fragment.app.Fragment
import androidx.fragment.app.activityViewModels
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.lifecycleScope
import androidx.recyclerview.widget.LinearLayoutManager
import androidx.recyclerview.widget.RecyclerView
import com.google.android.material.R as MR
import com.google.android.material.button.MaterialButton
import com.google.android.material.divider.MaterialDivider
import com.google.android.material.progressindicator.LinearProgressIndicator
import com.google.android.material.snackbar.Snackbar
import com.google.android.material.textfield.TextInputEditText
import com.google.android.material.textfield.TextInputLayout
import com.osfans.trime.R
import com.osfans.trime.daemon.RimeSession
import com.osfans.trime.ui.common.mdi
import com.osfans.trime.ui.common.themeColor
import com.osfans.trime.ui.main.MainViewModel
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json
import timber.log.Timber

@Serializable
data class DeletedWordEntry(
    val dict: String = "",
    val code: String = "",
    @SerialName("raw_code") val rawCode: String = "",
    val text: String = "",
    val readonly: Boolean = false,
) {
    val id: String get() = "$dict\t$rawCode\t$text"
}

@Serializable
data class DeletedWordsListResponse(
    val status: Int = 0,
    val entries: List<DeletedWordEntry> = emptyList(),
    val total: Int = 0,
    @SerialName("all_total") val allTotal: Int = 0,
    val offset: Int = 0,
    val limit: Int = 100,
    val readonly: Boolean = false,
    @SerialName("any_readonly") val anyReadonly: Boolean = false,
    val error: String? = null,
)

@Serializable
data class DeletedWordRestoreResponse(
    val status: Int = 0,
    val restored: Boolean = false,
    @SerialName("already_restored") val alreadyRestored: Boolean = false,
    val readonly: Boolean = false,
    val dict: String = "",
    val code: String = "",
    val text: String = "",
    val error: String? = null,
)

object DeletedWordsProtocol {
    private val json = Json { ignoreUnknownKeys = true; isLenient = true }

    fun parseList(raw: String): Result<DeletedWordsListResponse> =
        runCatching { json.decodeFromString(DeletedWordsListResponse.serializer(), raw) }

    fun parseRestore(raw: String): Result<DeletedWordRestoreResponse> =
        runCatching { json.decodeFromString(DeletedWordRestoreResponse.serializer(), raw) }
}

/** 已删除的词（小黑屋）：按中文或拼音搜索用户词库删除记录与强制删词，并逐条恢复 */
class DeletedWordsFragment() : Fragment() {
    internal constructor(session: RimeSession) : this() {
        this.session = session
    }

    private var session: RimeSession? = null
    private val viewModel: MainViewModel by activityViewModels()

    private val pageSize = 100
    private var currentQuery = ""
    private var requestSeq = 0L
    private var debounceJob: Job? = null
    private var loading = false
    private var busyId: String? = null
    private var entries = mutableListOf<DeletedWordEntry>()
    private var total = 0
    private var allTotal = 0
    private var allReadonly = false
    private var anyReadonly = false
    private var lastError: String? = null

    private lateinit var subtitleView: TextView
    private lateinit var searchInput: TextInputEditText
    private var refreshButton: MenuItem? = null
    private lateinit var readonlyBanner: TextView
    private lateinit var retryButton: MaterialButton
    private lateinit var errorBanner: TextView
    private lateinit var progressBar: LinearProgressIndicator
    private lateinit var emptyView: TextView
    private lateinit var recyclerView: RecyclerView
    private lateinit var loadMoreButton: MaterialButton
    private lateinit var adapter: DeletedWordAdapter

    private val hasMore: Boolean get() = entries.size < total

    override fun onCreateView(
        inflater: LayoutInflater,
        container: ViewGroup?,
        savedInstanceState: Bundle?,
    ): View {
        val ctx = requireContext()
        val d = ctx.resources.displayMetrics.density
        fun dp(v: Int) = (v * d).toInt()

        val root = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            layoutParams = ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)
            setPadding(dp(16), dp(12), dp(16), dp(12))
        }

        val searchLayout = TextInputLayout(ctx, null, MR.attr.textInputOutlinedStyle).apply {
            hint = getString(R.string.suzu_deleted_search_hint)
            endIconMode = TextInputLayout.END_ICON_CLEAR_TEXT
            startIconDrawable = ctx.mdi("magnify")
            val radius = dp(28).toFloat()
            setBoxCornerRadii(radius, radius, radius, radius)
        }
        searchInput = TextInputEditText(searchLayout.context).apply {
            isSingleLine = true
            imeOptions = EditorInfo.IME_ACTION_SEARCH
            setOnEditorActionListener { _, actionId, _ ->
                if (actionId == EditorInfo.IME_ACTION_SEARCH) {
                    debounceJob?.cancel()
                    load(text?.toString().orEmpty(), append = false)
                    true
                } else {
                    false
                }
            }
            addTextChangedListener(object : TextWatcher {
                override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) = Unit
                override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) = Unit
                override fun afterTextChanged(s: Editable?) {
                    val q = s?.toString().orEmpty()
                    if (q == currentQuery && !loading && lastError == null) return
                    debounceJob?.cancel()
                    onQueryChanged(q)
                    debounceJob = viewLifecycleOwner.lifecycleScope.launch {
                        delay(180)
                        load(q, append = false)
                    }
                }
            })
        }
        searchLayout.addView(searchInput)
        root.addView(searchLayout)

        subtitleView = TextView(ctx).apply {
            applyTextAppearance(ctx, MR.attr.textAppearanceBodySmall, MR.attr.colorOnSurfaceVariant)
            setPadding(dp(4), dp(8), dp(4), dp(4))
        }
        root.addView(subtitleView)

        readonlyBanner = TextView(ctx).apply {
            applyTextAppearance(ctx, MR.attr.textAppearanceBodySmall, androidx.appcompat.R.attr.colorError)
            setPadding(dp(4), dp(2), dp(4), dp(4))
            isVisible = false
        }
        root.addView(readonlyBanner)

        errorBanner = TextView(ctx).apply {
            applyTextAppearance(ctx, MR.attr.textAppearanceBodySmall, androidx.appcompat.R.attr.colorError)
            setPadding(dp(4), dp(2), dp(4), dp(4))
            isVisible = false
        }
        root.addView(errorBanner)
        retryButton = MaterialButton(ctx, null, MR.attr.materialButtonTonalStyle).apply {
            text = getString(R.string.suzu_deleted_retry)
            setOnClickListener { load(currentQuery, append = false) }
        }
        root.addView(retryButton)

        progressBar = LinearProgressIndicator(ctx).apply {
            isIndeterminate = true
            isVisible = false
            layoutParams = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                topMargin = dp(4)
                bottomMargin = dp(4)
            }
        }
        root.addView(progressBar)

        emptyView = TextView(ctx).apply {
            applyTextAppearance(ctx, MR.attr.textAppearanceBodyMedium, MR.attr.colorOnSurfaceVariant)
            gravity = Gravity.CENTER
            setPadding(dp(24), dp(36), dp(24), dp(36))
            isVisible = false
            layoutParams = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.MATCH_PARENT)
        }
        root.addView(emptyView)

        adapter = DeletedWordAdapter(
            onRestore = { entry -> restore(entry) },
        )
        recyclerView = RecyclerView(ctx).apply {
            layoutManager = LinearLayoutManager(ctx)
            adapter = this@DeletedWordsFragment.adapter
            clipToPadding = false
            layoutParams = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f)
        }
        root.addView(recyclerView)

        loadMoreButton = MaterialButton(ctx, null, MR.attr.materialButtonOutlinedStyle).apply {
            text = getString(R.string.suzu_deleted_load_more)
            isVisible = false
            layoutParams = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT)
            setOnClickListener { load(currentQuery, append = true) }
        }
        root.addView(loadMoreButton)

        return root
    }

    override fun onViewCreated(view: View, savedInstanceState: Bundle?) {
        super.onViewCreated(view, savedInstanceState)
        render()
        val toolbar = requireActivity().findViewById<Toolbar>(R.id.toolbar)
        toolbar.addMenuProvider(object : MenuProvider {
            override fun onCreateMenu(menu: Menu, menuInflater: MenuInflater) {
                refreshButton = menu.add(0, R.string.suzu_deleted_refresh, 0, R.string.suzu_deleted_refresh).apply {
                    icon = toolbar.context.mdi("refresh", toolbar.themeColor(MR.attr.colorOnSurfaceVariant))
                    setShowAsAction(MenuItem.SHOW_AS_ACTION_ALWAYS)
                    isEnabled = !loading && busyId == null
                }
            }

            override fun onMenuItemSelected(menuItem: MenuItem): Boolean {
                if (menuItem !== refreshButton) return false
                load(currentQuery, append = false)
                return true
            }
        }, viewLifecycleOwner, Lifecycle.State.RESUMED)
        searchInput.setText(currentQuery)
        debounceJob?.cancel()
        load(currentQuery, append = false)
    }

    override fun onDestroyView() {
        debounceJob?.cancel()
        refreshButton = null
        requestSeq++
        busyId = null
        super.onDestroyView()
    }

    private fun onQueryChanged(query: String) {
        requestSeq += 1
        currentQuery = query
        loading = true
        entries.clear()
        total = 0
        lastError = null
        render()
    }

    private fun load(query: String, append: Boolean) {
        if (append && (loading || busyId != null || query != currentQuery || !hasMore)) return
        requestSeq += 1
        val seq = requestSeq
        if (!append) currentQuery = query
        val offset = if (append) entries.size else 0
        loading = true
        lastError = null
        render()

        viewLifecycleOwner.lifecycleScope.launch {
            val rawResult = runCatching {
                (session ?: viewModel.rime).runOnReady {
                    listDeletedWords(query, offset, pageSize)
                }
            }
            if (!isAdded || seq != requestSeq) return@launch
            loading = false

            val raw = rawResult.getOrElse { e ->
                if (e is CancellationException) throw e
                Timber.e(e, "Deleted words load failed")
                lastError = getString(R.string.suzu_deleted_load_failed)
                render()
                return@launch
            }
            val parsed = DeletedWordsProtocol.parseList(raw).getOrElse {
                lastError = getString(R.string.suzu_deleted_load_failed)
                render()
                return@launch
            }
            if (parsed.status != 0) {
                Timber.w("Deleted words load failed (%d)", parsed.status)
                lastError = getString(R.string.suzu_deleted_load_failed)
                render()
                return@launch
            }
            lastError = null
            total = parsed.total
            allTotal = parsed.allTotal
            allReadonly = parsed.readonly
            anyReadonly = parsed.anyReadonly || parsed.readonly
            if (append) {
                val existing = entries.mapTo(HashSet()) { it.id }
                for (item in parsed.entries) {
                    if (existing.add(item.id)) entries.add(item)
                }
            } else {
                entries = parsed.entries.toMutableList()
            }
            render()
        }
    }

    private fun restore(entry: DeletedWordEntry) {
        if (busyId != null || loading) return
        busyId = entry.id
        lastError = null
        render()

        val seq = requestSeq
        val rawCode = entry.rawCode.ifEmpty { entry.code }
        viewLifecycleOwner.lifecycleScope.launch {
            val rawResult = runCatching {
                (session ?: viewModel.rime).runOnReady {
                    restoreDeletedWord(entry.dict, rawCode, entry.text)
                }
            }
            if (!isAdded || view == null) return@launch
            busyId = null
            if (seq != requestSeq) {
                load(currentQuery, append = false)
                return@launch
            }

            val raw = rawResult.getOrElse { e ->
                if (e is CancellationException) throw e
                Timber.e(e, "Deleted words restore failed")
                lastError = getString(R.string.suzu_deleted_restore_failed)
                render()
                return@launch
            }
            val parsed = DeletedWordsProtocol.parseRestore(raw).getOrElse {
                lastError = getString(R.string.suzu_deleted_restore_failed)
                render()
                return@launch
            }
            if (parsed.status != 0 || !parsed.restored) {
                if (parsed.readonly) anyReadonly = true
                Timber.w("Deleted words restore failed (%d)", parsed.status)
                lastError = getString(R.string.suzu_deleted_restore_failed)
                render()
                return@launch
            }
            val msg = if (parsed.alreadyRestored) {
                getString(R.string.suzu_deleted_already_restored, entry.text)
            } else {
                getString(R.string.suzu_deleted_restored, entry.text, entry.code)
            }
            view?.let { Snackbar.make(it, msg, Snackbar.LENGTH_SHORT).show() }
            load(currentQuery, append = false)
        }
    }

    private fun render() {
        subtitleView.isVisible = entries.isNotEmpty()
        subtitleView.text = when {
            allTotal == 0 -> getString(R.string.suzu_deleted_count_all, 0)
            currentQuery.trim().isEmpty() -> getString(R.string.suzu_deleted_count_all, allTotal)
            else -> getString(R.string.suzu_deleted_count_matched, total, allTotal)
        }
        refreshButton?.isEnabled = !loading && busyId == null
        progressBar.isVisible = loading

        readonlyBanner.isVisible = entries.isNotEmpty() && (allReadonly || anyReadonly)
        if (readonlyBanner.isVisible) {
            readonlyBanner.text = getString(
                if (allReadonly) R.string.suzu_deleted_readonly_all else R.string.suzu_deleted_readonly_partial,
            )
        }

        errorBanner.isVisible = !lastError.isNullOrBlank()
        retryButton.isVisible = lastError == getString(R.string.suzu_deleted_load_failed) && !loading && busyId == null
        errorBanner.text = lastError.orEmpty()

        val showEmpty = !loading && entries.isEmpty() && lastError == null
        emptyView.isVisible = showEmpty
        if (showEmpty) {
            emptyView.text = getString(
                if (allTotal == 0) R.string.suzu_deleted_empty else R.string.suzu_deleted_no_match,
            )
        }

        recyclerView.isVisible = entries.isNotEmpty()
        adapter.submit(entries.toList(), allReadonly || loading, busyId)
        loadMoreButton.isVisible = hasMore && !loading
        loadMoreButton.isEnabled = !loading && busyId == null
    }

    private class DeletedWordAdapter(
        private val onRestore: (DeletedWordEntry) -> Unit,
    ) : RecyclerView.Adapter<DeletedWordAdapter.VH>() {
        private var items: List<DeletedWordEntry> = emptyList()
        private var allReadonly: Boolean = false
        private var busyId: String? = null

        fun submit(newItems: List<DeletedWordEntry>, readonly: Boolean, busy: String?) {
            items = newItems
            allReadonly = readonly
            busyId = busy
            notifyDataSetChanged()
        }

        class VH(
            val container: LinearLayout,
            val wordView: TextView,
            val metaView: TextView,
            val restoreButton: MaterialButton,
            val divider: MaterialDivider,
        ) : RecyclerView.ViewHolder(container)

        override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): VH {
            val ctx = parent.context
            val d = ctx.resources.displayMetrics.density
            fun dp(v: Int) = (v * d).toInt()

            val outer = LinearLayout(ctx).apply {
                orientation = LinearLayout.VERTICAL
                layoutParams = RecyclerView.LayoutParams(
                    RecyclerView.LayoutParams.MATCH_PARENT,
                    RecyclerView.LayoutParams.WRAP_CONTENT,
                )
            }
            val row = LinearLayout(ctx).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                setPadding(dp(16), dp(10), dp(12), dp(10))
            }
            val textCol = LinearLayout(ctx).apply {
                orientation = LinearLayout.VERTICAL
                layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
            }
            val wordView = TextView(ctx).apply {
                applyTextAppearance(ctx, MR.attr.textAppearanceBodyLarge, MR.attr.colorOnSurface)
                setTypeface(typeface, Typeface.BOLD)
            }
            val metaView = TextView(ctx).apply {
                applyTextAppearance(ctx, MR.attr.textAppearanceBodySmall, MR.attr.colorOnSurfaceVariant)
                setPadding(0, dp(2), 0, 0)
            }
            textCol.addView(wordView)
            textCol.addView(metaView)
            row.addView(textCol)

            val restoreButton = MaterialButton(ctx, null, MR.attr.materialButtonTonalStyle).apply {
                text = ctx.getString(R.string.suzu_deleted_restore)
                minimumWidth = 0
                minWidth = 0
                setPadding(dp(14), 0, dp(14), 0)
                layoutParams = LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                ).apply {
                    marginStart = dp(8)
                }
            }
            row.addView(restoreButton)
            outer.addView(row)

            val divider = MaterialDivider(ctx).apply {
                dividerInsetStart = dp(16)
            }
            outer.addView(divider)

            return VH(outer, wordView, metaView, restoreButton, divider)
        }

        override fun onBindViewHolder(holder: VH, position: Int) {
            val item = items[position]
            val ctx = holder.container.context
            val radius = ctx.resources.getDimension(R.dimen.settings_card_radius)
            val top = if (position == 0) radius else 0f
            val bottom = if (position == items.lastIndex) radius else 0f
            holder.container.background = android.graphics.drawable.GradientDrawable().apply {
                setColor(ctx.themeColor(R.attr.suzuCardColor))
                cornerRadii = floatArrayOf(top, top, top, top, bottom, bottom, bottom, bottom)
            }
            holder.wordView.text = item.text
            holder.metaView.text = "${item.code} · ${item.dict}"
            val disabled = allReadonly || item.readonly || busyId != null
            holder.restoreButton.isEnabled = !disabled
            holder.restoreButton.setOnClickListener { onRestore(item) }
            holder.divider.isVisible = position < items.lastIndex
        }

        override fun getItemCount(): Int = items.size
    }
}

private fun TextView.applyTextAppearance(ctx: Context, appearanceAttr: Int, colorAttr: Int) {
    val tv = TypedValue()
    if (ctx.theme.resolveAttribute(appearanceAttr, tv, true)) {
        TextViewCompat.setTextAppearance(this, tv.resourceId)
    }
    setTextColor(ctx.themeColor(colorAttr))
}
