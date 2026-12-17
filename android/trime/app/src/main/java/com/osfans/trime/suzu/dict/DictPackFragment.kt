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
import androidx.navigation.fragment.findNavController
import androidx.preference.PreferenceScreen
import com.osfans.trime.R
import com.osfans.trime.ui.main.NavigationRoute
import com.osfans.trime.util.addPreference
import com.osfans.trime.util.navigateWithAnim
import com.osfans.trime.TrimeApplication
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.PaddingPreferenceFragment
import com.osfans.trime.ui.common.SheetAction
import com.osfans.trime.ui.common.SheetOption
import com.osfans.trime.ui.common.radioSheet
import kotlinx.serialization.json.JsonPrimitive
import com.osfans.trime.ui.common.actionSheet
import com.osfans.trime.ui.common.settingsSheet
import com.osfans.trime.ui.common.choiceSheet
import com.osfans.trime.ui.common.mdiIcon
import com.osfans.trime.ui.main.MainViewModel
import com.osfans.trime.util.addCategory
import com.osfans.trime.util.toast
import com.osfans.trime.util.appContext
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import android.net.Uri
import android.provider.OpenableColumns
import androidx.activity.result.contract.ActivityResultContracts
import com.osfans.trime.core.RimeApi
import java.io.File

/** 词库页：切换词库包，开关附加词库。方案只有一份，各包只差词库，用户词典共用 */
private const val SKELETON_ROWS = 4

internal fun PreferenceScreen.addLocalDictionaries(navigate: (NavigationRoute) -> Unit) {
    addCategory(R.string.user_dict_local) {
        addPreference(R.string.user_dictionary) { navigate(NavigationRoute.UserDict) }
        addPreference(R.string.suzu_deleted_words_title, R.string.suzu_deleted_words_summary) {
            navigate(NavigationRoute.DeletedWords)
        }
    }
}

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
            addLocalDictionaries { findNavController().navigateWithAnim(it) }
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
        val listing = DictCore.listing()
        val building = listing.build.state == "building"
        val names = (PackInstaller.catalog.map { it.name } + installed).distinct()
        val activeEntry = active?.let(DictCatalog::pack)
        preferenceScreen = preferenceManager.createPreferenceScreen(ctx).apply {
            addLocalDictionaries { findNavController().navigateWithAnim(it) }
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
            addCategory(getString(R.string.suzu_cat_builtin_dicts)) {
                for (addon in addons) {
                    val dict = DictAddons.installed(listing, addon)
                    val on = dict?.enabled == true
                    addPreference(
                        SwitchPreferenceCompat(ctx).apply {
                            isPersistent = false
                            isIconSpaceReserved = false
                            title = addon.title
                            isChecked = on
                            isEnabled = !building
                            summary = if (dict != null) {
                                getString(R.string.suzu_addon_installed_summary, ctx.count(dict.counts.total), addon.license)
                            } else {
                                addon.remote?.let { getString(R.string.suzu_addon_download_summary, sizeText(it.size), addon.license) }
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
            val external = listing.dicts.filter { !DictAddons.isAddonId(it.id) }.reversed()
            val category = ActionCategory(ctx).apply {
                title = getString(R.string.suzu_cat_external)
                // 有词库时导入入口在标题右侧；没有时由空状态里的按钮承担
                if (external.isNotEmpty()) {
                    actionText = getString(R.string.suzu_udict_import_short)
                    actionIcon = "plus"
                    actionEnabled = !building
                    onAction = { pickFile.launch(arrayOf("*/*")) }
                }
            }
            addPreference(category)
            if (external.isEmpty()) {
                category.addPreference(
                    EmptyStatePreference(ctx).apply {
                        title = getString(R.string.suzu_udict_empty_title)
                        summary = getString(R.string.suzu_udict_empty_formats)
                        actionText = getString(R.string.suzu_udict_import_button)
                        actionEnabled = !building
                        onAction = { pickFile.launch(arrayOf("*/*")) }
                    },
                )
            }
            for (dict in external) {
                category.addPreference(
                    // 点行打开操作菜单（排序策略、校对、重命名、详情、删除），只有行尾开关切换启用
                    SwitchRowPreference(ctx).apply {
                        title = dict.name
                        summary = ctx.dictSummary(dict)
                        mdiIcon(if (dict.format == "txt") "file_document_outline" else "book_outline")
                        checked = dict.enabled
                        isEnabled = !building
                        onToggle = { on -> changeDict(dict.name, dict.id, "{\"enabled\":$on}") }
                        setOnPreferenceClickListener {
                            dictActions(dict)
                            true
                        }
                    },
                )
            }
            statusPreference(ctx, listing, external)?.let(category::addPreference)
            addCategory(getString(R.string.suzu_cat_storage)) {
                addPreference(
                    Preference(ctx).apply {
                        title = getString(R.string.suzu_manage_dicts)
                        val n = installed.size + listing.dicts.size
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


    // ---------------------------------------------------------------- 外部词库（ime-151）

    private val pickFile = registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) importPicked(uri)
    }

    private val uiPrefs get() = requireContext().getSharedPreferences("suzu_dicts_ui", Context.MODE_PRIVATE)

    /**
     * 外部词库卡片下方的状态：编译中显示进度；出错用错误色、可关闭（同一次失败关掉后不再显示）；
     * 生效时一行小字，只统计外部导入的词库（不含内置词库）。没有可说的就不显示。
     */
    private fun statusPreference(ctx: Context, listing: DictCore.Listing, external: List<DictCore.Dict>): DictStatusPreference? {
        val b = listing.build
        val pref = DictStatusPreference(ctx)
        val errorKey = "${b.last}:${b.time}:${b.message}:${b.compose_error}"
        val dismiss = {
            uiPrefs.edit().putString("dismissed_error", errorKey).apply()
            if (isAdded) build()
        }
        val dismissed = uiPrefs.getString("dismissed_error", null) == errorKey
        when {
            b.compose_error.isNotEmpty() -> {
                if (dismissed) return null
                pref.kind = DictStatusPreference.Kind.ERROR
                pref.heading = getString(R.string.suzu_udict_error_compose_title)
                pref.detail = UserDicts.describe(b.compose_error) ?: b.compose_error
                pref.onDismiss = dismiss
            }
            b.state == "building" -> {
                pref.kind = DictStatusPreference.Kind.PROGRESS
                pref.heading = getString(R.string.suzu_udict_status_building)
            }
            b.state == "waiting" && b.last == "failed" -> {
                if (dismissed) return null
                pref.kind = DictStatusPreference.Kind.ERROR
                pref.heading = getString(R.string.suzu_udict_error_build_title)
                // 编译类失败的原因就是标题本身，不再重复
                pref.detail = if (b.message.isEmpty() || b.message.startsWith("table_")) {
                    getString(R.string.suzu_udict_error_keep)
                } else {
                    getString(R.string.suzu_udict_error_keep_reason, UserDicts.describe(b.message) ?: b.message)
                }
                pref.onDismiss = dismiss
            }
            b.state == "waiting" -> {
                if (external.none { it.enabled }) return null
                pref.heading = getString(R.string.suzu_udict_status_waiting)
            }
            else -> {
                if (external.none { it.enabled } || b.active_user_entries <= 0) return null
                pref.heading = getString(R.string.suzu_udict_status_ok_external, ctx.count(b.active_user_entries))
            }
        }
        return pref
    }

    /** 选好文件：复制到缓存目录（保留文件名，核心按扩展名认格式），解析后弹导入窗口 */
    private fun importPicked(uri: Uri) {
        val ctx = requireContext()
        val resolver = ctx.contentResolver
        lifecycleScope.launch {
            val result = withContext(Dispatchers.IO) {
                runCatching {
                    val name = resolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { c ->
                        if (c.moveToFirst()) c.getString(0) else null
                    }?.substringAfterLast('/')?.takeIf { it.isNotBlank() } ?: "dict.txt"
                    val dir = File(ctx.cacheDir, "suzu-import").apply { deleteRecursively(); mkdirs() }
                    val file = File(dir, name)
                    resolver.openInputStream(uri)!!.use { input -> file.outputStream().use { input.copyTo(it) } }
                    val r = DictCore.preview(file.absolutePath)
                    dir.deleteRecursively()
                    Triple(name, r, DictCore.parsePreview(r))
                }
            }
            whenAttached { c ->
                val (name, r, preview) = result.getOrElse { e ->
                    showError(c, c.getString(R.string.suzu_udict_read_failed), e.message ?: e.toString())
                    return@whenAttached
                }
                if (!r.ok || preview == null) {
                    showError(c, c.getString(R.string.suzu_udict_read_failed), UserDicts.describe(DictCore.errorOf(r)) ?: c.getString(R.string.suzu_udict_read_failed))
                    return@whenAttached
                }
                c.importDictSheet(name, preview) { dictName, mode, pending ->
                    val opts = "{\"name\":${JsonPrimitive(dictName)},\"mode\":\"$mode\",\"enabled\":true," +
                        "\"pending\":\"${if (pending == "include") "include" else "skip"}\"}"
                    var newId: String? = null
                    runDictJob(dictName, then = {
                        if (pending == "review") newId?.let { id -> DictCore.listing().dicts.firstOrNull { it.id == id } }?.let(::review)
                    }) { stage ->
                        val res = withContext(Dispatchers.IO) { DictCore.commit(preview.token, opts) }
                        check(res.ok) { UserDicts.describe(DictCore.errorOf(res)) ?: appContext.getString(R.string.suzu_udict_failed) }
                        newId = DictCore.committedDict(res)?.id
                        stage(appContext.getString(R.string.suzu_compiling_dict), null)
                        UserDicts.deploy(this)
                    }
                }
            }
        }
    }

    /** 改一个词库（启用、排序策略、名称、删除）并部署 */
    private fun changeDict(title: String, id: String, changes: String) {
        runDictJob(title) { stage ->
            val res = withContext(Dispatchers.IO) { DictCore.update(id, changes) }
            check(res.ok) { UserDicts.describe(DictCore.errorOf(res)) ?: appContext.getString(R.string.suzu_udict_failed) }
            stage(appContext.getString(R.string.suzu_compiling_dict), null)
            UserDicts.deploy(this)
        }
    }

    /** 行的操作菜单：排序策略常用，其次校对（有待确认时）、重命名、详情，删除放最后 */
    private fun dictActions(dict: DictCore.Dict) {
        val ctx = requireContext()
        val actions = buildList {
            add(SheetAction(getString(R.string.suzu_udict_mode_row, ctx.modeLabel(dict.mode)), leadingIcon = "sort") { chooseMode(dict) })
            if (dict.pendingReview > 0) {
                add(SheetAction(getString(R.string.suzu_udict_review_n, ctx.count(dict.pendingReview)), leadingIcon = "spellcheck") { review(dict) })
            }
            add(SheetAction(getString(R.string.suzu_udict_rename), leadingIcon = "rename_box") {
                ctx.renameDictSheet(dict) { name -> changeDict(name, dict.id, "{\"name\":${JsonPrimitive(name)}}") }
            })
            add(SheetAction(getString(R.string.suzu_udict_details), leadingIcon = "information_outline") { ctx.dictDetailsSheet(dict) })
            add(SheetAction(getString(R.string.suzu_udict_delete), leadingIcon = "delete_outline") { confirmDeleteDict(dict) })
        }
        ctx.actionSheet(if (dict.format == "txt") "file_document_outline" else "book_outline", dict.name, actions, getString(R.string.suzu_done))
    }

    private fun chooseMode(dict: DictCore.Dict) {
        val modes = listOf("supplement", "common")
        requireContext().radioSheet(
            icon = "sort",
            title = getString(R.string.suzu_udict_mode),
            options = listOf(
                SheetOption(getString(R.string.suzu_udict_mode_supplement), getString(R.string.suzu_udict_mode_supplement_desc)),
                SheetOption(getString(R.string.suzu_udict_mode_common), getString(R.string.suzu_udict_mode_common_desc)),
            ),
            selected = modes.indexOf(dict.mode).coerceAtLeast(0),
        ) { i -> if (modes[i] != dict.mode) changeDict(dict.name, dict.id, "{\"mode\":\"${modes[i]}\"}") }
    }

    private fun confirmDeleteDict(dict: DictCore.Dict) {
        requireContext().settingsSheet(
            icon = "delete_outline",
            title = getString(R.string.suzu_udict_delete_title, dict.name),
            message = getString(R.string.suzu_udict_delete_message),
            cancel = getString(android.R.string.cancel),
            destructive = true,
            confirm = SheetButton(getString(R.string.suzu_delete)) { changeDict(dict.name, dict.id, "{\"delete\":true}") },
        ).show()
    }

    private fun review(dict: DictCore.Dict) {
        requireContext().reviewReadingsSheet(
            dict,
            onFinish = { edited -> if (edited) changeDict(dict.name, dict.id, "{}") else if (isAdded) build() },
            onAcceptAll = { changeDict(dict.name, dict.id, "{\"pending\":\"include\"}") },
        )
    }

    private fun showError(ctx: Context, title: String, message: String) {
        ctx.settingsSheet(
            icon = "alert_circle_outline",
            title = title,
            message = message,
            confirm = SheetButton(ctx.getString(android.R.string.ok)),
        ).show()
    }

    /**
     * 词库改动的公共流程：进度弹窗 + 在 Rime 上执行；放在应用级协程里，离开页面也会做完。
     * 失败时弹出原因，结束后重建页面，成功时再执行 then。
     */
    private fun runDictJob(
        title: String,
        then: (() -> Unit)? = null,
        job: suspend RimeApi.(stage: (String, Int?) -> Unit) -> Unit,
    ) {
        val ctx = requireContext()
        val dialog = ProgressDialog(ctx, title)
        val failTitle = ctx.getString(R.string.suzu_dict_update_failed)
        val rime = viewModel.rime
        TrimeApplication.getInstance().coroutineScope.launch {
            val result = runCatching {
                rime.runOnReady {
                    job { text, percent -> lifecycleScope.launch(Dispatchers.Main) { dialog.update(text, percent) } }
                }
            }
            withContext(Dispatchers.Main) {
                runCatching { dialog.dismiss() }
                result.onFailure { e -> whenAttached { showError(it, failTitle, e.message ?: e.toString()) } }
                if (isAdded) build()
                if (result.isSuccess && isAdded) then?.invoke()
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
            val listing = DictCore.listing()
            for (addon in DictAddons.options()) {
                val dict = DictAddons.installed(listing, addon) ?: continue
                val on = dict.enabled
                add(
                    SheetAction(
                        title = getString(R.string.suzu_addon_item, addon.title),
                        subtitle = if (on) getString(R.string.suzu_addon_on_cannot_delete) else getString(R.string.suzu_addon_off_entries, ctx.count(dict.counts.total)),
                        leadingIcon = "book_open_outline",
                        trailingIcon = if (on) null else "delete_outline",
                        trailingOnly = true,
                    ) { confirmDelete(addon.title) { DictAddons.delete(addon) } },
                )
            }
            // 导入的外部词库：开着也能删，删除后重新编译
            for (dict in listing.dicts.filter { !DictAddons.isAddonId(it.id) }.reversed()) {
                add(
                    SheetAction(
                        title = dict.name,
                        subtitle = getString(if (dict.enabled) R.string.suzu_udict_local_on else R.string.suzu_addon_off_entries, ctx.count(dict.counts.total)),
                        leadingIcon = if (dict.format == "txt") "file_document_outline" else "book_outline",
                        trailingIcon = "delete_outline",
                        trailingOnly = true,
                    ) { confirmDeleteDict(dict) },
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

/** 行尾带开关、点行另有操作的设置项：只有点开关才切换，[onToggle] 收到新状态，由调用方改完后重建页面 */
internal class SwitchRowPreference(context: Context) : Preference(context) {
    var checked = false
    var onToggle: ((Boolean) -> Unit)? = null

    init {
        widgetLayoutResource = R.layout.preference_material_switch
        isPersistent = false
    }

    override fun onBindViewHolder(holder: PreferenceViewHolder) {
        super.onBindViewHolder(holder)
        val sw = holder.findViewById(R.id.switchWidget) as? androidx.appcompat.widget.SwitchCompat ?: return
        sw.setOnCheckedChangeListener(null)
        sw.isChecked = checked
        sw.isEnabled = isEnabled
        sw.isClickable = true
        sw.isFocusable = true
        sw.setOnCheckedChangeListener { button, on ->
            // 先恢复原状，改动成功后页面重建会显示新状态
            button.setOnCheckedChangeListener(null)
            button.isChecked = checked
            onToggle?.invoke(on)
            notifyChanged()
        }
    }
}
