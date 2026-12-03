/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.dict

import android.content.Context
import android.os.Bundle
import androidx.preference.PreferenceViewHolder
import android.view.animation.Animation
import android.view.animation.AlphaAnimation
import com.google.android.material.R as MR
import com.google.android.material.divider.MaterialDivider
import com.google.android.material.color.MaterialColors
import androidx.core.widget.TextViewCompat
import android.util.TypedValue
import android.text.format.Formatter
import android.view.View
import android.widget.LinearLayout
import android.widget.TextView
import androidx.core.view.isVisible
import androidx.fragment.app.activityViewModels
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.repeatOnLifecycle
import androidx.preference.Preference
import androidx.preference.SwitchPreferenceCompat
import com.google.android.material.progressindicator.LinearProgressIndicator
import com.osfans.trime.R
import com.osfans.trime.TrimeApplication
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.PaddingPreferenceFragment
import com.osfans.trime.ui.common.SheetAction
import com.osfans.trime.ui.common.SheetOption
import com.osfans.trime.ui.common.actionSheet
import com.osfans.trime.ui.common.settingsSheet
import com.osfans.trime.ui.common.choiceSheet
import com.osfans.trime.ui.common.mdiIcon
import com.osfans.trime.ui.main.MainViewModel
import com.osfans.trime.util.addCategory
import com.osfans.trime.util.toast
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/** 词库页：切换词库包，开关附加词库。方案只有一份，各包只差词库，用户词典共用 */
private const val SKELETON_ROWS = 4

class DictPackFragment : PaddingPreferenceFragment() {
    private val viewModel: MainViewModel by activityViewModels()

    override fun onCreatePreferences(
        savedInstanceState: Bundle?,
        rootKey: String?,
    ) {
        // 本地缓存只是一个小 JSON，先同步读进来，页面一次建好；读不到时 build 显示骨架屏
        runCatching { DictCatalog.loadCache() }
        build()
    }

    override fun onViewCreated(view: View, savedInstanceState: Bundle?) {
        super.onViewCreated(view, savedInstanceState)
        viewLifecycleOwner.lifecycleScope.launch {
            viewLifecycleOwner.repeatOnLifecycle(Lifecycle.State.STARTED) {
                // 收集时会立刻收到当前值，联网后多半也和缓存相同，内容没变就不重建，免得整页闪一下
                DictCatalog.state.collect { if (it != null && it != builtWith) build() }
            }
        }
        viewLifecycleOwner.lifecycleScope.launch(Dispatchers.IO) { DictCatalog.refresh() }
    }

    // 按系统语言格式化，小文件显示 KB，不会四舍五入成 0 MB
    private fun sizeText(bytes: Long) = Formatter.formatShortFileSize(requireContext(), bytes)

    /** 名录还没读到时的占位页，读到后 [build] 整页换成正式内容 */
    private fun buildSkeleton(ctx: Context) {
        preferenceScreen = preferenceManager.createPreferenceScreen(ctx).apply {
            repeat(SKELETON_ROWS) { addPreference(SkeletonPreference(ctx)) }
        }
    }

    private class SkeletonPreference(context: Context) : Preference(context) {
        init {
            layoutResource = R.layout.preference_skeleton
            isSelectable = false
            isIconSpaceReserved = false
        }

        override fun onBindViewHolder(holder: PreferenceViewHolder) {
            super.onBindViewHolder(holder)
            holder.itemView.startAnimation(AlphaAnimation(1f, 0.4f).apply {
                duration = 700
                repeatMode = Animation.REVERSE
                repeatCount = Animation.INFINITE
            })
        }
    }

    /** 上次建页面时用的名录 */
    private var builtWith: DictCatalog.Snapshot? = null

    private fun build() {
        val ctx = requireContext()
        if (DictCatalog.state.value == null) {
            buildSkeleton(ctx)
            return
        }
        builtWith = DictCatalog.current
        val active = DictPacks.active()
        val installed = DictPacks.installed()
        val addons = DictAddons.options()
        val names = (PackInstaller.catalog.map { it.name } + installed).distinct()
        val activeEntry = active?.let(DictCatalog::pack)
        preferenceScreen = preferenceManager.createPreferenceScreen(ctx).apply {
            addCategory(getString(R.string.suzu_cat_dict_pack)) {
                addPreference(
                    Preference(ctx).apply {
                        title = active?.let(PackInstaller::title) ?: getString(R.string.suzu_no_pack)
                        summary = getString(if (active != null) R.string.suzu_in_use else R.string.suzu_tap_to_choose)
                        mdiIcon("bookshelf")
                        widgetLayoutResource = R.layout.preference_widget_unfold
                        setOnPreferenceClickListener {
                            choosePack(names, active, installed)
                            true
                        }
                    },
                )
                val pendingUpdate = active?.let(PackInstaller::updateAvailable)
                if (pendingUpdate != null) {
                    addPreference(
                        Preference(ctx).apply {
                            title = getString(R.string.suzu_update_dict)
                            summary = getString(R.string.suzu_dict_update_available, sizeText(pendingUpdate.size))
                            mdiIcon("update")
                            setOnPreferenceClickListener {
                                confirmUpdate(pendingUpdate)
                                true
                            }
                        },
                    )
                }
            }
            addCategory(getString(R.string.suzu_cat_addons)) {
                for (addon in addons) {
                    val on = DictAddons.isEnabled(addon)
                    addPreference(
                        SwitchPreferenceCompat(ctx).apply {
                            isPersistent = false
                            isIconSpaceReserved = false
                            title = addon.title
                            isChecked = on
                            if (!on) {
                                summary = if (DictAddons.isDownloaded(addon)) getString(R.string.suzu_downloaded)
                                    else addon.remote?.let { getString(R.string.suzu_addon_needs_download, sizeText(it.size)) }
                            }
                            // 开关只发起确认，真正改完后整页重建
                            setOnPreferenceChangeListener { _, value ->
                                confirmAddon(addon, value as Boolean)
                                false
                            }
                        },
                    )
                }
            }
            addCategory(getString(R.string.suzu_cat_storage)) {
                addPreference(
                    Preference(ctx).apply {
                        title = getString(R.string.suzu_manage_dicts)
                        val n = installed.size + addons.count(DictAddons::isDownloaded)
                        summary = if (n == 0) getString(R.string.suzu_no_dicts) else resources.getQuantityString(R.plurals.suzu_items_count, n, n)
                        mdiIcon("harddisk")
                        setOnPreferenceClickListener {
                            manageDownloaded()
                            true
                        }
                    },
                )
            }
            addCategory(getString(R.string.suzu_cat_dict_info)) {
                addPreference(
                    Preference(ctx).apply {
                        title = getString(R.string.suzu_version_license)
                        summary = activeEntry?.license ?: getString(R.string.suzu_unknown)
                        mdiIcon("information_outline")
                        setOnPreferenceClickListener {
                            showPackInfo(active, activeEntry)
                            true
                        }
                    },
                )
            }
        }
    }

    private fun choosePack(
        names: List<String>,
        active: String?,
        installed: Collection<String>,
    ) {
        val current = names.indexOf(active).takeIf { it >= 0 }
        val entries = names.map { n -> PackInstaller.catalog.firstOrNull { it.name == n } }
        requireContext().choiceSheet(
            icon = "bookshelf",
            title = getString(R.string.suzu_switch_dict),
            message = getString(R.string.suzu_switch_dict_message),
            options = names.mapIndexed { i, n ->
                val entry = entries[i]
                SheetOption(
                    PackInstaller.title(n),
                    when {
                        n == active -> getString(R.string.suzu_in_use)
                        n in installed -> getString(R.string.suzu_downloaded)
                        entry != null -> getString(R.string.suzu_needs_download_size_s, sizeText(entry.size))
                        else -> null
                    },
                )
            },
            current = current,
            initial = names.indices.firstOrNull { it != current } ?: 0,
            confirmLabel = { i -> getString(if (names[i] in installed) R.string.suzu_switch else R.string.suzu_download_and_switch) },
        ) { i -> switch(names[i]) }
    }

    /** 已下载的词库包和附加词库，正在用的不能删（附加词库要先关掉开关） */
    private fun manageDownloaded() {
        val ctx = requireContext()
        val active = DictPacks.active()
        val actions = buildList {
            for (name in DictPacks.installed()) {
                val inUse = name == active
                add(
                    SheetAction(
                        title = PackInstaller.title(name),
                        subtitle = if (inUse) getString(R.string.suzu_in_use) else getString(R.string.suzu_downloaded_size, sizeText(DictPacks.sizeOf(name))),
                        leadingIcon = "bookshelf",
                        trailingIcon = if (inUse) null else "delete_outline",
                        trailingOnly = true,
                    ) { confirmDelete(PackInstaller.title(name)) { DictPacks.delete(name) } },
                )
            }
            for (addon in DictAddons.options().filter(DictAddons::isDownloaded)) {
                val on = DictAddons.isEnabled(addon)
                add(
                    SheetAction(
                        title = getString(R.string.suzu_addon_item, addon.title),
                        subtitle = if (on) getString(R.string.suzu_addon_on_cannot_delete) else getString(R.string.suzu_addon_off_size, sizeText(DictAddons.downloadedBytes(addon))),
                        leadingIcon = "book_open_outline",
                        trailingIcon = if (on) null else "delete_outline",
                        trailingOnly = true,
                    ) { confirmDelete(addon.title) { DictAddons.deleteDownloaded(addon) } },
                )
            }
        }
        ctx.actionSheet("harddisk", getString(R.string.suzu_downloaded_dicts), actions, getString(R.string.suzu_done), emptyText = getString(R.string.suzu_no_dicts_period))
    }

    private fun confirmDelete(
        title: String,
        delete: () -> Boolean,
    ) {
        requireContext().settingsSheet(
            icon = "delete_outline",
            title = getString(R.string.suzu_delete_title_nospace, title),
            message = getString(R.string.suzu_redownload_needed),
            cancel = getString(android.R.string.cancel),
            destructive = true,
            confirm = SheetButton(getString(R.string.suzu_delete)) {
                lifecycleScope.launch {
                    val ok = withContext(Dispatchers.IO) { runCatching(delete).getOrDefault(false) }
                    whenAttached { if (!ok) it.toast(it.getString(R.string.suzu_delete_failed)) }
                    if (isAdded) build()
                }
            },
        ).show()
    }

    private fun showPackInfo(
        active: String?,
        entry: PackInstaller.Entry?,
    ) {
        val ctx = requireContext()
        val commit = active?.let { DictPacks.info(it)["commit"] } ?: entry?.commit
        val sections = buildList {
            val packLines = listOfNotNull(
                entry?.license?.let { getString(R.string.suzu_info_license, it) },
                commit?.let { getString(R.string.suzu_info_commit, it.take(7)) },
            )
            add(
                if (active != null) PackInstaller.title(active) to packLines
                else getString(R.string.suzu_no_pack_info) to emptyList(),
            )
            for (addon in DictAddons.options()) {
                val lines = listOf(addon.source, addon.license).filter(String::isNotBlank)
                if (lines.isNotEmpty()) add(addon.title to lines)
            }
        }
        ctx.settingsSheet(
            icon = "information_outline",
            title = getString(R.string.suzu_version_license),
            body = infoBody(ctx, sections),
            confirm = SheetButton(getString(R.string.suzu_done)),
        ).show()
    }

    /** 来源与许可：每个词库一段，段与段之间用分隔线隔开 */
    private fun infoBody(ctx: Context, sections: List<Pair<String, List<String>>>) = LinearLayout(ctx).apply {
        orientation = LinearLayout.VERTICAL
        val gap = ctx.resources.displayMetrics.density.let { (16 * it).toInt() }
        sections.forEachIndexed { index, (title, lines) ->
            if (index > 0) {
                addView(MaterialDivider(ctx), LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                    topMargin = gap
                    bottomMargin = gap
                })
            }
            addView(infoText(ctx, title, MR.attr.textAppearanceTitleMedium, MR.attr.colorOnSurface))
            for (line in lines) {
                addView(infoText(ctx, line, MR.attr.textAppearanceBodyMedium, MR.attr.colorOnSurfaceVariant).apply {
                    setPadding(0, gap / 4, 0, 0)
                })
            }
        }
    }

    private fun infoText(ctx: Context, s: String, appearance: Int, color: Int) = TextView(ctx).apply {
        text = s
        val tv = TypedValue()
        if (ctx.theme.resolveAttribute(appearance, tv, true)) TextViewCompat.setTextAppearance(this, tv.resourceId)
        setTextColor(MaterialColors.getColor(ctx, color, 0))
    }

    private fun confirmAddon(addon: DictAddon, enable: Boolean) {
        val ctx = requireContext()
        ctx.settingsSheet(
            icon = "bookshelf",
            title = getString(if (enable) R.string.suzu_addon_enable_title else R.string.suzu_addon_disable_title, addon.title),
            message = getString(R.string.suzu_addon_message),
            cancel = getString(android.R.string.cancel),
            confirm = SheetButton(getString(if (enable) R.string.suzu_turn_on else R.string.suzu_turn_off)) {
                val dialog = ProgressDialog(ctx, addon.title)
                val ok = ctx.getString(android.R.string.ok)
                val failTitle = ctx.getString(R.string.suzu_dict_update_failed)
                val rime = viewModel.rime
                // 编译放在应用级协程里，离开页面也会做完；结束时页面已关闭就不再弹窗
                TrimeApplication.getInstance().coroutineScope.launch {
                    val result = runCatching {
                        rime.runOnReady {
                            DictAddons.setEnabled(this, addon, enable) { text, percent ->
                                lifecycleScope.launch(Dispatchers.Main) { dialog.update(text, percent) }
                            }
                        }
                    }
                    withContext(Dispatchers.Main) {
                        runCatching { dialog.dismiss() }
                        result.onFailure { e ->
                            whenAttached {
                                it.settingsSheet(
                                    icon = "alert_circle_outline",
                                    title = failTitle,
                                    message = e.message ?: e.toString(),
                                    confirm = SheetButton(ok),
                                ).show()
                            }
                        }
                        if (isAdded) build()
                    }
                }
            },
        ).show()
    }

    /** 后台任务结束时页面可能已经关了，只在页面还在时弹窗 */
    private inline fun whenAttached(block: (Context) -> Unit) {
        val c = context
        if (isAdded && c != null) block(c)
    }

    private fun confirmUpdate(entry: PackInstaller.Entry) {
        val ctx = requireContext()
        ctx.settingsSheet(
            icon = "update",
            title = getString(R.string.suzu_update_dict_title, entry.title),
            message = getString(R.string.suzu_switch_dict_message),
            cancel = getString(android.R.string.cancel),
            confirm = SheetButton(getString(R.string.suzu_update_dict)) {
                val dialog = ProgressDialog(ctx, entry.title)
                val ok = ctx.getString(android.R.string.ok)
                val failTitle = ctx.getString(R.string.suzu_dict_update_failed)
                val doneText = ctx.getString(R.string.suzu_dict_updated, entry.title)
                val rime = viewModel.rime
                TrimeApplication.getInstance().coroutineScope.launch {
                    val result = runCatching {
                        rime.runOnReady {
                            PackInstaller.update(this, entry) { text, percent ->
                                lifecycleScope.launch(Dispatchers.Main) { dialog.update(text, percent) }
                            }
                        }
                    }
                    withContext(Dispatchers.Main) {
                        runCatching { dialog.dismiss() }
                        result
                            .onSuccess { ctx.applicationContext.toast(doneText) }
                            .onFailure { e ->
                                whenAttached {
                                    it.settingsSheet(
                                        icon = "alert_circle_outline",
                                        title = failTitle,
                                        message = e.message ?: e.toString(),
                                        confirm = SheetButton(ok),
                                    ).show()
                                }
                            }
                        if (isAdded) build()
                    }
                }
            },
        ).show()
    }

    private fun switch(name: String) {
        val ctx = requireContext()
        val dialog = ProgressDialog(ctx, PackInstaller.title(name))
        val ok = ctx.getString(android.R.string.ok)
        val failTitle = ctx.getString(R.string.suzu_dict_switch_failed)
        val doneText = ctx.getString(R.string.suzu_switched_to, PackInstaller.title(name))
        val rime = viewModel.rime
        TrimeApplication.getInstance().coroutineScope.launch {
            val result = runCatching {
                rime.runOnReady {
                    PackInstaller.switchTo(this, name) { text, percent ->
                        lifecycleScope.launch(Dispatchers.Main) { dialog.update(text, percent) }
                    }
                }
            }
            withContext(Dispatchers.Main) {
                runCatching { dialog.dismiss() }
                result
                    .onSuccess { ctx.applicationContext.toast(doneText) }
                    .onFailure { e ->
                        whenAttached {
                            it.settingsSheet(
                                icon = "alert_circle_outline",
                                title = failTitle,
                                message = e.message ?: e.toString(),
                                confirm = SheetButton(ok),
                            ).show()
                        }
                    }
                if (isAdded) build()
            }
        }
    }
}

/** 词库下载和编译时的弹窗：知道进度时显示百分比，不知道时显示滚动的进度条 */
internal class ProgressDialog(context: Context, title: String) {
    private val text = TextView(context).apply { text = context.getString(R.string.suzu_preparing) }
    private val waiting = LinearProgressIndicator(context).apply { isIndeterminate = true }
    private val progress = LinearProgressIndicator(context).apply {
        max = 100
        isVisible = false
    }
    private val dialog = context.settingsSheet(
        icon = "download_outline",
        title = title,
        body = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            addView(text)
            addView(waiting)
            addView(progress)
        },
        cancelable = false,
    ).apply { show() }

    fun update(message: String, percent: Int?) {
        text.text = if (percent != null) "$message（$percent%）" else message
        waiting.isVisible = percent == null
        progress.isVisible = percent != null
        if (percent != null) progress.setProgressCompat(percent, false)
    }

    fun dismiss() = dialog.dismiss()
}
