/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync.webdav

import android.content.Context
import android.widget.Toast
import androidx.activity.result.contract.ActivityResultContracts
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.repeatOnLifecycle
import androidx.preference.Preference
import androidx.preference.PreferenceCategory
import androidx.preference.PreferenceGroup
import androidx.preference.PreferenceScreen
import androidx.preference.SwitchPreferenceCompat
import com.google.android.material.bottomsheet.BottomSheetDialog
import com.osfans.trime.R
import com.osfans.trime.suzu.sync.ButtonPreference
import com.osfans.trime.suzu.sync.ValuePreference
import com.osfans.trime.suzu.sync.danger
import com.osfans.trime.suzu.sync.platformIcon
import com.osfans.trime.ui.common.PaddingPreferenceFragment
import com.osfans.trime.ui.common.SheetAction
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.actionSheet
import com.osfans.trime.ui.common.decorateForCards
import com.osfans.trime.ui.common.mdiIcon
import com.osfans.trime.ui.common.settingsSheet
import kotlinx.coroutines.launch

/** 同步页里的 WebDAV 同步（ime-303）。页面整页重建时调 [render]，其余时候自己更新这一张卡片 */
internal class OfflineSection(
    private val fragment: PaddingPreferenceFragment,
    private val onOfferChanged: () -> Unit = {},
) {
    /** 决定有哪些行。只是文字和开关变了时原地更新 */
    private data class Layout(
        val loaded: Boolean,
        val joined: Boolean,
        val moved: Boolean,
        val devices: List<String>,
    )

    private val ctx: Context get() = fragment.requireContext()
    private var category: PreferenceCategory? = null
    private var layout: Layout? = null
    private var showsParts = false
    private var showsDevices = false
    private var lastNotice = SuzuOffline.view.value.notice?.seq ?: 0L
    private var sheet: BottomSheetDialog? = null
    private var afterPermission: (() -> Unit)? = null

    // 拒绝了也接着做，结果会说明没有权限
    private val askLocalNetwork =
        fragment.registerForActivityResult(ActivityResultContracts.RequestPermission()) {
            afterPermission?.invoke()
            afterPermission = null
        }

    fun onViewCreated() {
        if (!SuzuOffline.supported) return
        fragment.viewLifecycleOwner.lifecycleScope.launch {
            fragment.viewLifecycleOwner.repeatOnLifecycle(Lifecycle.State.STARTED) {
                SuzuOffline.appear(ctx.applicationContext)
                SuzuOffline.view.collect(::update)
            }
        }
    }

    fun onDestroyView() {
        category = null
        layout = null
        sheet?.dismiss()
        sheet = null
    }

    fun render(screen: PreferenceScreen) {
        if (!SuzuOffline.supported) return
        category =
            PreferenceCategory(ctx).apply {
                layoutResource = R.layout.preference_category_card
                setTitle(R.string.suzu_webdav)
                screen.addPreference(this)
            }
        layout = null
        fill(SuzuOffline.view.value)
    }

    private fun update(v: SuzuOffline.View) {
        v.notice?.takeIf { it.seq > lastNotice }?.let {
            lastNotice = it.seq
            Toast.makeText(ctx, it.text, Toast.LENGTH_LONG).show()
        }
        if (v.blocked != null) SuzuOffline.takeBlocked()?.let(::askToLose)
        if (v.offer != null) {
            SuzuOffline.takeOffer()?.let {
                sheet?.dismiss()
                sheet = OfflineSetupSheet(fragment, this, OfflineSetupSheet.Mode.JOIN, offer = it).show()
            }
        }
        onOfferChanged()
        if (category != null) fill(v)
    }

    private fun fill(v: SuzuOffline.View) {
        val cat = category ?: return
        val s = v.state
        val next = Layout(s != null, s?.joined == true, s?.phase == OfflineState.Phase.MOVED, s?.current?.map { it.slot }.orEmpty())
        if (next != layout) {
            layout = next
            cat.removeAll()
            when {
                s == null -> cat.addPreference(row("webdav_loading", R.string.suzu_webdav_loading).apply { isSelectable = false })
                s.joined -> addJoined(cat, s)
                else -> addStart(cat)
            }
            decorateForCards(cat)
        }
        if (s?.joined == true) bind(cat, v, s)
    }

    private fun row(
        name: String,
        title: Int,
        onClick: (() -> Unit)? = null,
    ) = Preference(ctx).apply {
        key = name
        isIconSpaceReserved = false
        setTitle(title)
        onClick?.let { action ->
            setOnPreferenceClickListener {
                action()
                true
            }
        }
    }

    // ---- 未开启

    private fun addStart(cat: PreferenceGroup) {
        cat.addPreference(
            ButtonPreference(ctx, ctx.getString(R.string.suzu_webdav_enable), true, prominent = true) { setUp(OfflineSetupSheet.Mode.CREATE) }.apply {
                key = "webdav_start"
                mdiIcon("cloud_outline")
                isSelectable = false
                setTitle(R.string.suzu_webdav_intro)
                setSummary(R.string.suzu_webdav_intro_summary)
            },
        )
        cat.addPreference(
            row("webdav_join", R.string.suzu_webdav_join) { setUp(OfflineSetupSheet.Mode.JOIN) }.apply {
                mdiIcon("cloud_download_outline")
                setSummary(R.string.suzu_webdav_join_summary)
            },
        )
    }

    // ---- 已开启

    private fun addJoined(
        cat: PreferenceGroup,
        s: OfflineState,
    ) {
        cat.addPreference(
            ButtonPreference(ctx, "", true, prominent = true, action = ::primary).apply {
                key = "webdav_head"
                isSelectable = false
                mdiIcon("cloud_outline")
            },
        )
        if (s.phase != OfflineState.Phase.MOVED) {
            cat.addPreference(
                switch("webdav_auto", R.string.suzu_webdav_auto) { SuzuOffline.setAuto(ctx.applicationContext, it) }.apply {
                    mdiIcon("sync")
                    setSummary(R.string.suzu_webdav_auto_summary)
                },
            )
            cat.addPreference(
                expander("webdav_parts", R.string.suzu_sync_options) {
                    showsParts = !showsParts
                    showsParts
                }.apply { mdiIcon("tune") },
            )
            for (part in OfflinePart.entries) {
                cat.addPreference(
                    switch("webdav_part_${part.key}", part.title) { SuzuOffline.set(ctx.applicationContext, part, it) }.apply {
                        isIconSpaceReserved = true
                    },
                )
            }
            cat.addPreference(
                Preference(ctx).apply {
                    key = "webdav_parts_note"
                    isIconSpaceReserved = true
                    isSelectable = false
                    setSummary(R.string.suzu_webdav_parts_note)
                },
            )
            cat.addPreference(
                ValuePreference(ctx, "", showChevron = true).apply {
                    key = "webdav_devices"
                    mdiIcon("devices")
                    setTitle(R.string.suzu_webdav_devices)
                    setOnPreferenceClickListener {
                        showsDevices = !showsDevices
                        fill(SuzuOffline.view.value)
                        true
                    }
                },
            )
            for (d in s.current) {
                cat.addPreference(
                    Preference(ctx).apply {
                        key = "webdav_device_${d.slot}"
                        mdiIcon(platformIcon(d.platform))
                        if (d.isSelf) isSelectable = false else setOnPreferenceClickListener { askToRemove(d.slot).let { true } }
                    },
                )
            }
        }
        cat.addPreference(row("webdav_more", R.string.suzu_webdav_more, ::showMore).apply { mdiIcon("dots_horizontal_circle_outline") })
    }

    private fun switch(
        name: String,
        title: Int,
        onChange: (Boolean) -> Unit,
    ) = SwitchPreferenceCompat(ctx).apply {
        key = name
        isPersistent = false
        isIconSpaceReserved = false
        setTitle(title)
        setOnPreferenceChangeListener { _, v ->
            onChange(v as Boolean)
            true
        }
    }

    private fun expander(
        name: String,
        title: Int,
        toggle: () -> Boolean,
    ) = row(name, title) {
        toggle()
        fill(SuzuOffline.view.value)
    }

    private fun bind(
        cat: PreferenceGroup,
        v: SuzuOffline.View,
        s: OfflineState,
    ) {
        val text = OfflineText(ctx)
        val idle = v.working == null
        cat.findPreference<ButtonPreference>("webdav_head")?.apply {
            title =
                when {
                    v.working != null -> progress(v.working)
                    v.incomplete -> ctx.getString(R.string.suzu_webdav_incomplete)
                    else -> text.title(s)
                }
            summary =
                when {
                    v.working != null -> text.lastCheck(s)
                    v.incomplete -> ctx.getString(R.string.suzu_webdav_incomplete_detail)
                    else -> text.detail(s, v.auto)
                }
            updateButton(
                ctx.getString(
                    when {
                        v.working != null -> android.R.string.cancel
                        v.incomplete -> R.string.suzu_webdav_fill
                        s.phase == OfflineState.Phase.MOVED -> R.string.suzu_webdav_rejoin
                        needsPassword(s) -> R.string.suzu_webdav_edit
                        else -> R.string.suzu_sync_now
                    },
                ),
                true,
            )
        }
        cat.findPreference<SwitchPreferenceCompat>("webdav_auto")?.let { if (it.isChecked != v.auto.on) it.isChecked = v.auto.on }
        cat.findPreference<Preference>("webdav_parts")?.apply {
            summary =
                OfflinePart.entries.filter { it in s.on }.joinToString("、") { ctx.getString(it.title) }
                    .ifEmpty { ctx.getString(R.string.suzu_sync_opt_none) }
        }
        for (part in OfflinePart.entries) {
            cat.findPreference<SwitchPreferenceCompat>("webdav_part_${part.key}")?.apply {
                isVisible = showsParts
                isEnabled = idle
                if (isChecked != part in s.on) isChecked = part in s.on
            }
        }
        cat.findPreference<Preference>("webdav_parts_note")?.isVisible = showsParts
        cat.findPreference<ValuePreference>("webdav_devices")?.apply {
            updateValue(ctx.getString(R.string.suzu_webdav_device_count, s.current.size))
        }
        for (d in s.current) {
            cat.findPreference<Preference>("webdav_device_${d.slot}")?.apply {
                isVisible = showsDevices
                isEnabled = idle
                title = if (d.isSelf) ctx.getString(R.string.suzu_webdav_self, text.name(d)) else text.name(d)
                summary = text.device(d)
            }
        }
        cat.findPreference<Preference>("webdav_more")?.isEnabled = idle
    }

    private fun needsPassword(s: OfflineState) = s.phase == OfflineState.Phase.WAITING && s.error == "auth"

    private fun progress(task: OfflineTask) =
        ctx.getString(
            when (task) {
                OfflineTask.Sync -> R.string.suzu_sync_running
                OfflineTask.Rotate -> R.string.suzu_webdav_rotating
                else -> R.string.suzu_webdav_cleaning
            },
        )

    /** 第一行右侧的按钮 */
    private fun primary() {
        val v = SuzuOffline.view.value
        val s = v.state ?: return
        when {
            v.working != null -> SuzuOffline.cancel()
            v.incomplete -> setUp(OfflineSetupSheet.Mode.EDIT)
            s.phase == OfflineState.Phase.MOVED -> setUp(OfflineSetupSheet.Mode.JOIN)
            needsPassword(s) -> setUp(OfflineSetupSheet.Mode.EDIT)
            else -> withLocalNetwork(v.service) { start(OfflineTask.Sync) }
        }
    }

    private fun start(
        task: OfflineTask,
        force: Boolean = false,
    ) = SuzuOffline.run(ctx.applicationContext, task, force)

    /** 连局域网前，需要时先请用户授权（Android 17 起） */
    fun withLocalNetwork(
        service: RemoteService?,
        body: () -> Unit,
    ) {
        if (service == null || !OfflineActions.lacksPermission(ctx, service)) return body()
        afterPermission = body
        askLocalNetwork.launch(OfflineActions.LOCAL_NETWORK_PERMISSION)
    }

    private fun setUp(mode: OfflineSetupSheet.Mode) {
        sheet?.dismiss()
        sheet = OfflineSetupSheet(fragment, this, mode).show()
    }

    private fun showMore() {
        val v = SuzuOffline.view.value
        val s = v.state ?: return
        val moved = s.phase == OfflineState.Phase.MOVED

        fun action(
            title: Int,
            icon: String,
            subtitle: Int? = null,
            body: () -> Unit,
        ) = SheetAction(ctx.getString(title), subtitle?.let(ctx::getString), leadingIcon = icon, onClick = body)
        ctx.actionSheet(
            icon = "cloud_outline",
            title = ctx.getString(R.string.suzu_webdav),
            actions =
                buildList {
                    if (!moved) {
                        if (v.service != null) add(action(R.string.suzu_webdav_copy_invite, "content_copy", R.string.suzu_webdav_copy_invite_summary) { copyInvite(v.service) })
                        add(action(R.string.suzu_webdav_show_code, "key_variant") { sheet = OfflineCodeSheet(fragment).show() })
                        add(action(R.string.suzu_webdav_rotate, "autorenew", body = ::askToRotate))
                        if (s.oldSpaces > 0) add(action(R.string.suzu_webdav_clean_old, "broom", body = ::askToCleanOld))
                    }
                    add(action(R.string.suzu_webdav_edit, "cog_outline") { setUp(OfflineSetupSheet.Mode.EDIT) })
                    add(SheetAction(ctx.danger(ctx.getString(R.string.suzu_webdav_leave)), leadingIcon = "link_variant_off", onClick = ::askToLeave))
                },
            closeLabel = ctx.getString(android.R.string.cancel),
        )
    }

    private fun copyInvite(service: RemoteService) {
        val app = ctx.applicationContext
        fragment.viewLifecycleOwner.lifecycleScope.launch {
            val text = SuzuOffline.secret(app) { it.core.invite(service) } ?: return@launch
            SecretClip.copy(app, text)
            Toast.makeText(app, R.string.suzu_webdav_copied, Toast.LENGTH_LONG).show()
        }
    }

    // ---- 确认

    private fun ask(
        title: String,
        message: String,
        action: Int,
        destructive: Boolean = true,
        body: () -> Unit,
    ) {
        sheet =
            ctx.settingsSheet(
                icon = if (destructive) "alert_outline" else "autorenew",
                title = title,
                message = message,
                cancel = ctx.getString(android.R.string.cancel),
                destructive = destructive,
                confirm = SheetButton(ctx.getString(action), body),
            ).also { it.show() }
    }

    private fun askToRotate() =
        ask(ctx.getString(R.string.suzu_webdav_rotate), ctx.getString(R.string.suzu_webdav_rotate_message), R.string.suzu_webdav_rotate_action, destructive = false) {
            start(OfflineTask.Rotate)
        }

    private fun askToCleanOld() =
        ask(ctx.getString(R.string.suzu_webdav_clean_old), ctx.getString(R.string.suzu_webdav_clean_old_message), R.string.suzu_webdav_clean) { start(OfflineTask.CleanOld) }

    private fun askToRemove(slot: String) {
        val d = SuzuOffline.view.value.state?.current?.firstOrNull { it.slot == slot } ?: return
        ask(
            ctx.getString(R.string.suzu_webdav_clean_device, OfflineText(ctx).name(d)),
            ctx.getString(R.string.suzu_webdav_clean_device_message),
            R.string.suzu_webdav_clean,
        ) { start(OfflineTask.Remove(slot)) }
    }

    private fun askToLeave() =
        ask(ctx.getString(R.string.suzu_webdav_leave_title), ctx.getString(R.string.suzu_webdav_leave_message), R.string.suzu_webdav_leave) {
            SuzuOffline.leave(ctx.applicationContext)
        }

    private fun askToLose(b: SuzuOffline.Blocked) {
        val rotate = b.task == OfflineTask.Rotate
        ask(
            ctx.getString(R.string.suzu_webdav_blocked),
            ctx.getString(if (rotate) R.string.suzu_webdav_blocked_rotate else R.string.suzu_webdav_blocked_clean) + "\n" + OfflineText(ctx).loss(b.devices),
            if (rotate) R.string.suzu_webdav_rotate_anyway else R.string.suzu_webdav_clean_anyway,
        ) { start(b.task, force = true) }
    }
}
