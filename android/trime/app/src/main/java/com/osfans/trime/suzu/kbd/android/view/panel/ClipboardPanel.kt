/*
 * SPDX-FileCopyrightText: 2015 - 2025 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.kbd.android.view.panel

import android.app.Dialog
import android.content.Context
import android.content.Intent
import android.graphics.Typeface
import android.view.View
import androidx.appcompat.app.AppCompatDelegate
import androidx.paging.Pager
import androidx.paging.PagingConfig
import androidx.viewpager2.widget.ViewPager2
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.osfans.trime.R
import com.osfans.trime.data.db.ClipboardHelper
import com.osfans.trime.data.db.CollectionHelper
import com.osfans.trime.data.db.DatabaseBean
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.theme.Theme
import com.osfans.trime.data.theme.ThemeScope
import com.osfans.trime.ime.clipboard.ClipboardAdapter
import com.osfans.trime.ime.clipboard.ClipboardLayout
import com.osfans.trime.ime.clipboard.ClipboardPageUi
import com.osfans.trime.ime.clipboard.ClipboardPagesAdapter
import com.osfans.trime.ime.core.InputTabLayout
import com.osfans.trime.suzu.kbd.KeyboardActions
import com.osfans.trime.suzu.kbd.Panel
import com.osfans.trime.suzu.kbd.android.view.createKeyboardThemeContext
import com.osfans.trime.ui.main.ClipEditActivity
import com.osfans.trime.util.AppUtils
import com.osfans.trime.util.ColorUtils
import kotlinx.coroutines.Job
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.launch
import splitties.views.recyclerview.verticalLayoutManager

internal class ClipboardPanel(
    private val context: Context,
    private val scope: ThemeScope,
    private val actions: () -> KeyboardActions,
    private val host: PanelHost,
    initialTab: Int,
) : KeyboardPanel {
    private val theme: Theme get() = scope.theme

    private lateinit var clipboardLayout: ClipboardLayout
    private lateinit var clipboardPagesAdapter: ClipboardPagesAdapter
    private var tab = initialTab
    private val tabListener = object : ViewPager2.OnPageChangeCallback() {
        override fun onPageSelected(position: Int) {
            if (tab != position) actions().showPanel(Panel.Clipboard(position))
        }
    }

    private val prefs = AppPrefs.defaultInstance().clipboard
    private val clipboardReturnAfterPaste by prefs.clipboardReturnAfterPaste

    private val clipboardBeansPager by lazy {
        Pager(PagingConfig(pageSize = 16)) { ClipboardHelper.allBeans() }
    }
    private val collectionBeansPager by lazy {
        Pager(PagingConfig(pageSize = 16)) { CollectionHelper.allBeans() }
    }
    private var clipboardBeansSubmitJob: Job? = null
    private var collectionBeansSubmitJob: Job? = null

    private val clipboardBeansAdapter by lazy {
        object : ClipboardAdapter(scope) {
            override fun onPaste(bean: DatabaseBean) {
                val text = bean.text ?: return
                actions().commitText(text)
                if (clipboardReturnAfterPaste) {
                    actions().closePanel()
                }
            }

            override fun onPin(id: Int) {
                host.scope.launch { ClipboardHelper.pin(id) }
            }

            override fun onUnpin(id: Int) {
                host.scope.launch { ClipboardHelper.unpin(id) }
            }

            override fun onEdit(id: Int) {
                AppUtils.launchClipEdit(context, id, ClipEditActivity.FROM_CLIPBOARD)
            }

            override fun onShare(bean: DatabaseBean) {
                val text = bean.text ?: return
                launchTextSharing(text)
            }

            override fun onSegment(bean: DatabaseBean) {
                val text = bean.text ?: return
                actions().showPanel(Panel.Segments(text))
            }

            override fun onCollect(bean: DatabaseBean) {
                host.scope.launch {
                    CollectionHelper.addNewBean(bean.text ?: "")
                }
            }

            override fun onDelete(id: Int) {
                host.scope.launch { ClipboardHelper.delete(id) }
            }

            override val enableCollection: Boolean = true
        }
    }

    private val collectionBeansAdapter by lazy {
        object : ClipboardAdapter(scope) {
            override fun onPaste(bean: DatabaseBean) {
                val text = bean.text ?: return
                actions().commitText(text)
                if (clipboardReturnAfterPaste) {
                    actions().closePanel()
                }
            }

            override fun onEdit(id: Int) {
                AppUtils.launchClipEdit(context, id, ClipEditActivity.FROM_COLLECTION)
            }

            override fun onShare(bean: DatabaseBean) {
                val text = bean.text ?: return
                launchTextSharing(text)
            }

            override fun onSegment(bean: DatabaseBean) {
                val text = bean.text ?: return
                actions().showPanel(Panel.Segments(text))
            }

            override fun onDelete(id: Int) {
                host.scope.launch { CollectionHelper.delete(id) }
            }

            override val enableCollection: Boolean = false
        }
    }

    private val clipboardPage by lazy {
        ClipboardPageUi(context).apply {
            recyclerView.apply {
                layoutManager = verticalLayoutManager()
                adapter = clipboardBeansAdapter
            }
        }
    }

    private val collectionPage by lazy {
        ClipboardPageUi(context).apply {
            recyclerView.apply {
                layoutManager = verticalLayoutManager()
                adapter = collectionBeansAdapter
            }
        }
    }

    override val view: View by lazy { createView() }

    private fun createView() = ClipboardLayout(context, scope).apply {
        clipboardLayout = this
        clipboardPagesAdapter = object : ClipboardPagesAdapter() {
            override fun getItemCount(): Int = 2
            override fun onCreatePage(position: Int): ClipboardPageUi = when (position) {
                0 -> clipboardPage
                else -> collectionPage
            }
        }
        viewPager.apply {
            adapter = clipboardPagesAdapter
        }
        titleUi.apply {
            tabLayout.onConfigureTab(viewPager) { tabUi, position ->
                configureTab(tabUi, position)
            }
            deleteAllButton.setOnClickListener {
                val currentItem = viewPager.currentItem
                when (currentItem) {
                    0 -> promptDeleteAll {
                        ClipboardHelper.deleteAll(ClipboardHelper.haveUnpinned())
                    }

                    else -> promptDeleteAll {
                        CollectionHelper.deleteAll(CollectionHelper.haveUnpinned())
                    }
                }
            }
        }
    }

    private fun launchTextSharing(text: String) {
        val target = Intent(Intent.ACTION_SEND).apply {
            type = "text/plain"
            putExtra(Intent.EXTRA_TEXT, text)
        }
        val chooser = Intent.createChooser(target, null).apply {
            addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        }
        host.startActivity(chooser)
    }

    private var deleteAllDialog: Dialog? = null

    private fun promptDeleteAll(action: suspend () -> Unit) {
        val dark = ColorUtils.isContrastedDark(scope.colors.backColor)
        val dialogContext = createKeyboardThemeContext(context, dark)
        val dialog = MaterialAlertDialogBuilder(dialogContext, R.style.ThemeOverlay_Trime_MaterialAlertDialog)
            .setTitle(R.string.delete_all)
            .setMessage(R.string.ask_to_delete_all)
            .setPositiveButton(R.string.ok) { _, _ ->
                host.scope.launch {
                    action()
                }
            }.setNegativeButton(R.string.cancel, null)
            .create()
        // AppCompat 对话框默认按应用级夜间模式重设 uiMode，这里固定为键盘当前深浅色，否则深色背景配浅色字色
        dialog.delegate.localNightMode =
            if (dark) AppCompatDelegate.MODE_NIGHT_YES else AppCompatDelegate.MODE_NIGHT_NO
        deleteAllDialog?.dismiss()
        deleteAllDialog = dialog
        host.showDialog(dialog)
    }

    private fun configureTab(
        tabUi: InputTabLayout.TabUi,
        position: Int,
    ) {
        val label =
            when (position) {
                0 -> R.string.clipboard
                else -> R.string.collection
            }
        tabUi.label.apply {
            setText(label)
            textSize = theme.style.candidateTextSize
            setTypeface(theme.fonts.candidate, Typeface.BOLD)
            setTextColor(scope.colors.keyTextColor)
        }
    }

    fun showTab(position: Int) {
        tab = position
        clipboardLayout.viewPager.setCurrentItem(position, false)
    }

    override fun onOpen() {
        showTab(tab)
        clipboardLayout.viewPager.registerOnPageChangeCallback(tabListener)
        clipboardBeansSubmitJob = host.scope.launch {
            clipboardBeansPager.flow.collectLatest {
                clipboardBeansAdapter.submitData(it)
            }
        }
        collectionBeansSubmitJob = host.scope.launch {
            collectionBeansPager.flow.collectLatest {
                collectionBeansAdapter.submitData(it)
            }
        }
    }

    override fun onClose() {
        clipboardLayout.viewPager.unregisterOnPageChangeCallback(tabListener)
        clipboardBeansAdapter.dismissPopupMenu()
        collectionBeansAdapter.dismissPopupMenu()
        deleteAllDialog?.dismiss()
        deleteAllDialog = null
        clipboardBeansSubmitJob?.cancel()
        collectionBeansSubmitJob?.cancel()
    }

    override fun refreshColors() {
        clipboardLayout.titleUi.deleteAllButton.refreshColors()
        clipboardLayout.titleUi.tabLayout.reconfigureTabs { tabUi, position ->
            configureTab(tabUi, position)
        }
        clipboardBeansAdapter.refreshColors()
        collectionBeansAdapter.refreshColors()
    }

    override val barView: View get() = clipboardLayout.titleUi.root
}
