/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync

import android.bluetooth.BluetoothAdapter
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.graphics.drawable.GradientDrawable
import android.location.LocationManager
import android.net.Uri
import android.os.Bundle
import android.provider.Settings
import android.text.SpannableString
import android.text.Spanned
import android.text.format.DateUtils
import android.text.style.ForegroundColorSpan
import android.view.Gravity
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import androidx.activity.result.contract.ActivityResultContracts
import androidx.core.content.ContextCompat
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.repeatOnLifecycle
import androidx.preference.Preference
import androidx.preference.PreferenceCategory
import androidx.preference.PreferenceGroup
import androidx.preference.PreferenceViewHolder
import androidx.preference.SwitchPreferenceCompat
import com.google.android.material.bottomsheet.BottomSheetDialog
import com.google.android.material.button.MaterialButton
import androidx.navigation.fragment.findNavController
import com.osfans.trime.R
import com.osfans.trime.ui.main.NavigationRoute
import com.osfans.trime.util.addPreference
import com.osfans.trime.util.navigateWithAnim
import com.osfans.trime.suzu.migration.LegacyPackageMigration
import com.osfans.trime.suzu.migration.RimeMigrationArchive
import com.osfans.trime.ui.common.FullBleed
import com.osfans.trime.ui.common.PaddingPreferenceFragment
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.SheetAction
import com.osfans.trime.ui.common.decorateForCards
import com.osfans.trime.ui.common.mdiIcon
import com.osfans.trime.ui.common.actionSheet
import com.osfans.trime.ui.common.settingsSheet
import com.osfans.trime.ui.common.themeColor
import com.osfans.trime.ui.common.withLoadingDialog
import com.osfans.trime.ui.main.MainActivity
import com.osfans.trime.util.toast
import com.google.android.material.R as MR
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import timber.log.Timber

/**
 * “同步与迁移”页：本机、已配对的设备（立即同步、同步内容、解除配对）、附近的设备（开关、点按配对）、迁移。
 * 只在页面打开时接通蓝牙，离开就断开。
 */
class SyncFragment : PaddingPreferenceFragment() {
    private data class StructureKey(
        val needsPermission: Boolean,
        val peers: List<Pair<String, Boolean>>,
        val nearbyOn: Boolean,
        val unpairedIds: List<String>,
        val radio: SyncBluetooth.Radio,
        val permissionBlocked: Boolean,
        val needsLocation: Boolean,
    )

    private var promptDialog: BottomSheetDialog? = null
    private var promptPeer: String? = null
    private var lastNotice = 0L
    private val expandedPeers = mutableSetOf<String>()
    private var lastStructure: StructureKey? = null
    private var askedPermission = false

    /** 系统不再弹权限框（拒绝过两次，或选了不再询问），只能去系统设置里开 */
    private var permissionBlocked = false

    private val askPermission =
        registerForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) { result ->
            // 结果为空是这次询问被打断，不算拒绝
            permissionBlocked = result.isNotEmpty() &&
                result.any { !it.value } &&
                result.none { !it.value && shouldShowRequestPermissionRationale(it.key) }
            SuzuSync.openPage(requireContext())
            render(SuzuSync.state.value)
        }

    private val turnOnBluetooth = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) {}

    private val locationState =
        object : BroadcastReceiver() {
            override fun onReceive(
                c: Context,
                i: Intent,
            ) = render(SuzuSync.state.value)
        }

    private val exportRimeData =
        registerForActivityResult(ActivityResultContracts.CreateDocument("application/zip")) { uri ->
            if (uri == null) return@registerForActivityResult
            val ctx = requireContext()
            viewLifecycleOwner.lifecycleScope.launch {
                withLoadingDialog(ctx) {
                    val result = withContext(Dispatchers.IO) { runCatching { RimeMigrationArchive.export(ctx, uri) } }
                    ctx.toast(if (result.isSuccess) R.string.rime_export_success else R.string.rime_export_failure)
                }
            }
        }

    override fun onCreatePreferences(
        savedInstanceState: Bundle?,
        rootKey: String?,
    ) {
        preferenceScreen = preferenceManager.createPreferenceScreen(requireContext())
        lastNotice = SuzuSync.state.value.notice?.seq ?: 0L
    }

    override fun onStart() {
        super.onStart()
        val ctx = requireContext()
        ContextCompat.registerReceiver(
            ctx,
            locationState,
            IntentFilter(LocationManager.PROVIDERS_CHANGED_ACTION),
            ContextCompat.RECEIVER_NOT_EXPORTED,
        )
        if (!SuzuSync.openPage(ctx)) {
            Toast.makeText(ctx, R.string.suzu_sync_not_running, Toast.LENGTH_LONG).show()
        } else if (SuzuSync.state.value.nearbyOn && !askedPermission && SuzuSync.needsPermission(ctx)) {
            askedPermission = true
            askPermission.launch(SuzuSync.permissions)
        }
    }

    override fun onStop() {
        // 旋转屏幕会马上重建页面，不断开
        if (activity?.isChangingConfigurations != true) SuzuSync.closePage()
        requireContext().unregisterReceiver(locationState)
        super.onStop()
    }

    override fun onViewCreated(
        view: android.view.View,
        savedInstanceState: Bundle?,
    ) {
        super.onViewCreated(view, savedInstanceState)
        viewLifecycleOwner.lifecycleScope.launch {
            viewLifecycleOwner.repeatOnLifecycle(Lifecycle.State.STARTED) {
                SuzuSync.state.collect { render(it) }
            }
        }
    }

    private fun render(s: SuzuSync.State) {
        if (!isAdded) return
        val ctx = requireContext()
        showNotice(s)
        showPrompt(s.prompt)
        view?.keepScreenOn = s.pairing || s.busy.isNotEmpty() // 熄屏会离开页面，连接就断了
        val screen = preferenceScreen
        val needsPerm = s.nearbyOn && SuzuSync.needsPermission(ctx)
        val pairedIds = s.peers.map { it.id }.toSet()
        expandedPeers.retainAll(pairedIds)
        val unpaired = if (s.nearbyOn) s.nearby.filter { it.id !in pairedIds } else emptyList()
        val key =
            StructureKey(
                needsPermission = needsPerm,
                peers = s.peers.map { it.id to it.host },
                nearbyOn = s.nearbyOn,
                unpairedIds = unpaired.map { it.id },
                radio = s.radio,
                permissionBlocked = permissionBlocked,
                needsLocation = s.nearbyOn && SuzuSync.needsLocation(ctx),
            )

        // 结构没变时只原地更新属性，不清空重建整页（避免切换开关时页面闪烁）
        if (key == lastStructure) {
            updateInPlace(screen, s, unpaired)
            return
        }
        lastStructure = key
        screen.removeAll()

        renderSync(screen, s, unpaired, needsPerm)
        renderMigration(screen)
        decorateForCards(screen)
    }

    private fun syncButton(stage: String?): String =
        getString(
            when (stage) {
                null -> R.string.suzu_sync_now
                "connect" -> R.string.suzu_sync_connect
                "prepare" -> R.string.suzu_sync_prepare
                "transfer" -> R.string.suzu_sync_transfer
                "merge" -> R.string.suzu_sync_merge
                "wait" -> R.string.suzu_sync_wait
                else -> R.string.suzu_sync_running
            },
        )

    private fun updateInPlace(
        screen: PreferenceGroup,
        s: SuzuSync.State,
        unpaired: List<SuzuSync.Nearby>,
    ) {
        screen.findPreference<ValuePreference>("sync_self_name")
            ?.updateValue(if (s.running) s.myName else getString(R.string.suzu_sync_not_running))

        val nearbyIds = s.nearby.map { it.id }.toSet()
        for (p in s.peers) {
            val near = p.id in nearbyIds
            val busy = p.id in s.busy
            screen.findPreference<ButtonPreference>("peer_head_${p.id}")?.apply {
                val newTitle = p.name.ifEmpty { p.id }
                val newSummary = status(p, near)
                if (title != newTitle) title = newTitle
                if (summary != newSummary) summary = newSummary
                updateButton(syncButton(s.busy[p.id]), enabled = near && !busy)
            }
            screen.findPreference<Preference>("peer_toggle_${p.id}")?.apply {
                val optSum = peerOptionsSummary(p)
                if (summary != optSum) summary = optSum
            }
            val expanded = p.id in expandedPeers
            screen.findPreference<SwitchPreferenceCompat>("peer_userdb_${p.id}")?.apply {
                if (isVisible != expanded) isVisible = expanded
                if (isChecked != p.userdb) isChecked = p.userdb
            }
            screen.findPreference<SwitchPreferenceCompat>("peer_cold_${p.id}")?.apply {
                if (isVisible != expanded) isVisible = expanded
                if (isChecked != p.cold) isChecked = p.cold
            }
            screen.findPreference<SwitchPreferenceCompat>("peer_recent_${p.id}")?.apply {
                if (isVisible != expanded) isVisible = expanded
                if (isChecked != p.recent) isChecked = p.recent
            }
            screen.findPreference<SwitchPreferenceCompat>("peer_mapping_${p.id}")?.apply {
                if (isVisible != expanded) isVisible = expanded
                if (isChecked != p.mapping) isChecked = p.mapping
            }
            screen.findPreference<Preference>("peer_config_${p.id}")?.apply {
                if (isVisible != expanded) isVisible = expanded
                if (p.host && this is SwitchPreferenceCompat && isChecked != p.config) isChecked = p.config
            }
        }

        screen.findPreference<SwitchPreferenceCompat>("sync_nearby_switch")?.apply {
            if (isChecked != s.nearbyOn) isChecked = s.nearbyOn
        }
        for (n in unpaired) {
            screen.findPreference<ValuePreference>("nearby_${n.id}")?.apply {
                updateValue(getString(if (s.pairing) R.string.suzu_sync_pairing else R.string.suzu_sync_pair))
                if (isEnabled != !s.pairing) isEnabled = !s.pairing
            }
        }
    }

    private fun renderSync(
        screen: PreferenceGroup,
        s: SuzuSync.State,
        unpaired: List<SuzuSync.Nearby>,
        needsPerm: Boolean,
    ) {
        val ctx = requireContext()
        // 本机
        category(screen, R.string.suzu_sync_this_device).addPreference(
            ValuePreference(ctx, if (s.running) s.myName else getString(R.string.suzu_sync_not_running)).apply {
                key = "sync_self_name"
                isIconSpaceReserved = false
                isSelectable = false
                title = getString(R.string.suzu_sync_device_name)
            },
        )

        // 已配对的设备：无设备时保留标题与空卡片，有设备时每台一张卡片（选项默认折叠）
        val nearbyIds = s.nearby.map { it.id }.toSet()
        if (s.peers.isEmpty()) {
            category(screen, R.string.suzu_sync_paired).addPreference(
                Preference(ctx).apply {
                    layoutResource = R.layout.preference_centered_hint
                    isSelectable = false
                    title = getString(R.string.suzu_sync_paired_empty)
                },
            )
        }
        s.peers.forEachIndexed { i, p ->
            val cat = PreferenceCategory(ctx).apply {
                layoutResource = R.layout.preference_category_card
                title = if (i == 0) getString(R.string.suzu_sync_paired) else ""
            }
            screen.addPreference(cat)
            val near = p.id in nearbyIds
            val busy = p.id in s.busy
            val expanded = p.id in expandedPeers
            cat.addPreference(
                ButtonPreference(ctx, syncButton(s.busy[p.id]), enabled = near && !busy) {
                    if (!SuzuSync.syncNow(p.id)) Toast.makeText(ctx, R.string.suzu_sync_not_nearby, Toast.LENGTH_LONG).show()
                }.apply {
                    key = "peer_head_${p.id}"
                    mdiIcon(platformIcon(p.platform))
                    isSelectable = false
                    title = p.name.ifEmpty { p.id }
                    summary = status(p, near)
                },
            )
            cat.addPreference(
                Preference(ctx).apply {
                    key = "peer_toggle_${p.id}"
                    widgetLayoutResource = R.layout.preference_widget_none
                    mdiIcon(if (expanded) "chevron_up" else "chevron_down")
                    title = getString(R.string.suzu_sync_options)
                    summary = peerOptionsSummary(p)
                    setOnPreferenceClickListener { pref ->
                        val nowExpanded = if (p.id in expandedPeers) {
                            expandedPeers.remove(p.id)
                            false
                        } else {
                            expandedPeers.add(p.id)
                            true
                        }
                        pref.mdiIcon(if (nowExpanded) "chevron_up" else "chevron_down")
                        pref.icon?.mutate()?.setTint(ctx.themeColor(androidx.appcompat.R.attr.colorPrimary))
                        listOf("peer_userdb_${p.id}", "peer_cold_${p.id}", "peer_recent_${p.id}", "peer_mapping_${p.id}", "peer_config_${p.id}")
                            .forEach { k -> screen.findPreference<Preference>(k)?.isVisible = nowExpanded }
                        true
                    }
                },
            )
            cat.addPreference(
                SwitchPreferenceCompat(ctx).apply {
                    key = "peer_userdb_${p.id}"
                    isVisible = expanded
                    isPersistent = false
                    isIconSpaceReserved = false
                    title = getString(R.string.suzu_sync_userdb)
                    isChecked = p.userdb
                    setOnPreferenceChangeListener { _, v ->
                        SuzuSync.setUserdb(p.id, v as Boolean)
                        true
                    }
                },
            )
            cat.addPreference(
                SwitchPreferenceCompat(ctx).apply {
                    key = "peer_cold_${p.id}"
                    isVisible = expanded
                    isPersistent = false
                    isIconSpaceReserved = false
                    title = getString(R.string.suzu_sync_cold)
                    summary = getString(R.string.suzu_sync_cold_summary)
                    isChecked = p.cold
                    setOnPreferenceChangeListener { _, v ->
                        SuzuSync.setCold(p.id, v as Boolean)
                        true
                    }
                },
            )
            cat.addPreference(
                SwitchPreferenceCompat(ctx).apply {
                    key = "peer_recent_${p.id}"
                    isVisible = expanded
                    isPersistent = false
                    isIconSpaceReserved = false
                    title = getString(R.string.suzu_sync_recent)
                    isChecked = p.recent
                    setOnPreferenceChangeListener { _, v ->
                        SuzuSync.setRecent(p.id, v as Boolean)
                        true
                    }
                },
            )
            cat.addPreference(
                SwitchPreferenceCompat(ctx).apply {
                    key = "peer_mapping_${p.id}"
                    isVisible = expanded
                    isPersistent = false
                    isIconSpaceReserved = false
                    title = getString(R.string.suzu_sync_mapping)
                    summary = getString(R.string.suzu_sync_mapping_summary)
                    isChecked = p.mapping
                    setOnPreferenceChangeListener { _, v ->
                        SuzuSync.setMapping(p.id, v as Boolean)
                        true
                    }
                },
            )
            // 配置只从主机流向连接方：开关在主机上，连接方只看
            cat.addPreference(
                if (p.host) {
                    SwitchPreferenceCompat(ctx).apply {
                        key = "peer_config_${p.id}"
                        isVisible = expanded
                        isPersistent = false
                        isIconSpaceReserved = false
                        title = getString(R.string.suzu_sync_config_send_to)
                        summary = getString(R.string.suzu_sync_config_host_summary, p.name)
                        isChecked = p.config
                        setOnPreferenceChangeListener { _, v ->
                            SuzuSync.setConfig(p.id, v as Boolean)
                            true
                        }
                    }
                } else {
                    Preference(ctx).apply {
                        key = "peer_config_${p.id}"
                        isVisible = expanded
                        isIconSpaceReserved = false
                        isSelectable = false
                        title = getString(R.string.suzu_sync_config)
                        summary = getString(R.string.suzu_sync_config_client_summary, p.name)
                    }
                },
            )
            cat.addPreference(
                Preference(ctx).apply {
                    key = "peer_forget_${p.id}"
                    isIconSpaceReserved = false
                    widgetLayoutResource = R.layout.preference_widget_none
                    title = danger(getString(R.string.suzu_sync_forget))
                    setOnPreferenceClickListener {
                        confirmForget(p)
                        true
                    }
                },
            )
        }

        // 附近的设备：开关、查找状态、未配对的设备
        val cat = category(screen, R.string.suzu_sync_nearby)
        cat.addPreference(
            SwitchPreferenceCompat(ctx).apply {
                key = "sync_nearby_switch"
                isPersistent = false
                isIconSpaceReserved = false
                title = getString(R.string.suzu_sync_nearby_switch)
                summary = getString(R.string.suzu_sync_nearby_switch_summary)
                isChecked = s.nearbyOn
                setOnPreferenceChangeListener { _, v ->
                    SuzuSync.setNearby(ctx, v as Boolean)
                    if (v && SuzuSync.needsPermission(ctx)) askPermission.launch(SuzuSync.permissions)
                    true
                }
            },
        )
        if (s.nearbyOn) {
            for (n in unpaired) {
                cat.addPreference(
                    ValuePreference(ctx, getString(if (s.pairing) R.string.suzu_sync_pairing else R.string.suzu_sync_pair)).apply {
                        key = "nearby_${n.id}"
                        mdiIcon(platformIcon(n.platform))
                        title = n.name
                        isEnabled = !s.pairing
                        setOnPreferenceClickListener {
                            pickRole(n)
                            true
                        }
                    },
                )
            }
            nearbyStatus(s, unpaired.isEmpty(), needsPerm)?.let { cat.addPreference(it) }
            screen.addPreference(footer(getString(R.string.suzu_sync_footer)))
        }
    }

    /** 附近设备列表下面的一行：缺权限、蓝牙没开，或正在等 */
    private fun nearbyStatus(
        s: SuzuSync.State,
        waiting: Boolean,
        needsPerm: Boolean,
    ): Preference? {
        val pref = Preference(requireContext()).apply { isIconSpaceReserved = false }
        when {
            needsPerm -> {
                pref.title = getString(if (permissionBlocked) R.string.suzu_sync_permission_settings else R.string.suzu_sync_permission_grant)
                pref.summary = getString(R.string.suzu_sync_permission)
                pref.setOnPreferenceClickListener {
                    if (permissionBlocked) openAppSettings() else askPermission.launch(SuzuSync.permissions)
                    true
                }
            }
            s.radio == SyncBluetooth.Radio.DISABLED -> {
                pref.title = getString(R.string.suzu_sync_bluetooth_off)
                pref.setOnPreferenceClickListener {
                    turnOnBluetooth.launch(Intent(BluetoothAdapter.ACTION_REQUEST_ENABLE))
                    true
                }
            }
            waiting && SuzuSync.needsLocation(requireContext()) -> {
                pref.title = getString(R.string.suzu_sync_location_off)
                pref.summary = getString(R.string.suzu_sync_location_off_summary)
                pref.setOnPreferenceClickListener {
                    openSettings(Intent(Settings.ACTION_LOCATION_SOURCE_SETTINGS))
                    true
                }
            }
            s.radio == SyncBluetooth.Radio.UNSUPPORTED -> {
                pref.title = getString(R.string.suzu_sync_bluetooth_unsupported)
                pref.isSelectable = false
            }
            waiting -> {
                pref.layoutResource = R.layout.preference_progress_row
                pref.isSelectable = false
                pref.title = getString(R.string.suzu_sync_searching)
            }
            else -> return null
        }
        return pref
    }

    private fun openAppSettings() =
        openSettings(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", requireContext().packageName, null)))

    private fun openSettings(intent: Intent) {
        runCatching { startActivity(intent) }.onFailure { Timber.w(it, "sync: cannot open system settings") }
    }

    private fun peerOptionsSummary(p: SuzuSync.Peer): String {
        val items = mutableListOf<String>()
        if (p.userdb) items += getString(R.string.suzu_sync_opt_userdb)
        if (p.cold) items += getString(R.string.suzu_sync_opt_cold)
        if (p.recent) items += getString(R.string.suzu_sync_opt_recent)
        if (p.mapping) items += getString(R.string.suzu_sync_opt_mapping)
        if (p.host && p.config) items += getString(R.string.suzu_sync_opt_config)
        return if (items.isEmpty()) getString(R.string.suzu_sync_opt_none) else items.joinToString("、")
    }

    // 迁移：旧版数据（装过旧包名时）、导出 Rime 数据（给没装 Shizuku 的设备迁移用）
    private fun renderMigration(screen: PreferenceGroup) {
        val ctx = requireContext()
        val cat = category(screen, R.string.suzu_sync_migration)
        cat.addPreference(R.string.profile) { findNavController().navigateWithAnim(NavigationRoute.Profile) }
        val host = activity as? MainActivity
        if (host != null && LegacyPackageMigration.hasLegacyPackage(host)) {
            cat.addPreference(
                Preference(ctx).apply {
                    mdiIcon("archive_outline")
                    title = getString(R.string.legacy_migration_title)
                    setOnPreferenceClickListener {
                        host.showLegacyMigration(replaceExisting = true)
                        true
                    }
                },
            )
        }
        cat.addPreference(
            Preference(ctx).apply {
                mdiIcon("archive_arrow_down_outline")
                title = getString(R.string.rime_export)
                summary = getString(R.string.rime_export_summary)
                setOnPreferenceClickListener {
                    exportRimeData.launch("suzu-rime-backup.zip")
                    true
                }
            },
        )
    }

    private fun category(
        screen: PreferenceGroup,
        title: Int,
    ): PreferenceCategory =
        PreferenceCategory(requireContext()).apply {
            layoutResource = R.layout.preference_category_card
            setTitle(title)
            screen.addPreference(this)
        }

    private fun footer(text: String) =
        object : Preference(requireContext()), FullBleed {}.apply {
            layoutResource = R.layout.preference_footer_note
            isSelectable = false
            summary = text
        }

    private fun danger(text: String): CharSequence {
        val color = requireContext().themeColor(androidx.appcompat.R.attr.colorError)
        return SpannableString(text).apply { setSpan(ForegroundColorSpan(color), 0, text.length, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE) }
    }

    private fun status(
        p: SuzuSync.Peer,
        near: Boolean,
    ): String {
        val head =
            when {
                p.lastMs <= 0 -> getString(R.string.suzu_sync_never)
                p.lastOk -> getString(R.string.suzu_sync_last_ok, ago(p.lastMs))
                else -> getString(R.string.suzu_sync_last_failed, ago(p.lastMs), p.lastError)
            }
        return if (near) head else head + " · " + getString(R.string.suzu_sync_offline)
    }

    private fun ago(ms: Long): String {
        val now = System.currentTimeMillis()
        if (now - ms < DateUtils.MINUTE_IN_MILLIS) return getString(R.string.suzu_sync_just_now)
        return DateUtils.getRelativeTimeSpanString(ms, now, DateUtils.MINUTE_IN_MILLIS).toString()
    }

    private fun platformIcon(platform: String) =
        when (platform) {
            "android" -> "cellphone"
            "macos", "windows" -> "laptop"
            else -> "devices"
        }

    // 发起配对前选角色：配置只从主机同步到连接方，配对后不变
    private fun pickRole(n: SuzuSync.Nearby) {
        val ctx = requireContext()
        ctx.actionSheet(
            icon = "link_variant",
            title = getString(R.string.suzu_sync_pick_host, n.name),
            actions =
                listOf(
                    SheetAction(getString(R.string.suzu_sync_role_host_tag), getString(R.string.suzu_sync_me_host_summary), leadingIcon = "cellphone") {
                        SuzuSync.pair(n, asHost = true)
                    },
                    SheetAction(getString(R.string.suzu_sync_role_client_tag), getString(R.string.suzu_sync_peer_host_summary), leadingIcon = platformIcon(n.platform)) {
                        SuzuSync.pair(n, asHost = false)
                    },
                ),
            closeLabel = getString(android.R.string.cancel),
        )
    }

    private fun confirmForget(p: SuzuSync.Peer) {
        requireContext()
            .settingsSheet(
                icon = "link_variant_off",
                title = getString(R.string.suzu_sync_forget),
                message = getString(R.string.suzu_sync_forget_confirm, p.name),
                cancel = getString(android.R.string.cancel),
                destructive = true,
                confirm = SheetButton(getString(R.string.suzu_sync_forget)) { context?.let { SuzuSync.forget(it, p.id) } },
            ).show()
    }

    // 核对配对码：两端都点“确认配对”才配对；关掉弹窗视为拒绝
    private fun showPrompt(prompt: SuzuSync.PairPrompt?) {
        if (prompt == null) {
            promptDialog?.dismiss()
            promptDialog = null
            promptPeer = null
            return
        }
        if (promptPeer == prompt.peer && promptDialog?.isShowing == true) return
        promptDialog?.dismiss()
        val ctx = requireContext()
        var accepted = false
        val dp = resources.displayMetrics.density
        val body =
            LinearLayout(ctx).apply {
                orientation = LinearLayout.VERTICAL
                gravity = Gravity.CENTER_HORIZONTAL
                addView(
                    TextView(ctx).apply {
                        text = getString(if (prompt.host) R.string.suzu_sync_role_host_tag else R.string.suzu_sync_role_client_tag)
                        setTextAppearance(MR.style.TextAppearance_Material3_LabelMedium)
                        setTextColor(
                            ctx.themeColor(
                                if (prompt.host) MR.attr.colorOnPrimaryContainer else MR.attr.colorOnSurfaceVariant,
                            ),
                        )
                        background =
                            GradientDrawable().apply {
                                cornerRadius = 999f * dp
                                setColor(
                                    ctx.themeColor(
                                        if (prompt.host) MR.attr.colorPrimaryContainer else MR.attr.colorSurfaceVariant,
                                    ),
                                )
                            }
                        setPadding((12 * dp).toInt(), (4 * dp).toInt(), (12 * dp).toInt(), (4 * dp).toInt())
                    },
                    LinearLayout.LayoutParams(
                        LinearLayout.LayoutParams.WRAP_CONTENT,
                        LinearLayout.LayoutParams.WRAP_CONTENT,
                    ).apply { bottomMargin = (12 * dp).toInt() },
                )
                addView(
                    TextView(ctx).apply {
                        text = prompt.code.chunked(3).joinToString(" ")
                        gravity = Gravity.CENTER
                        setTextAppearance(MR.style.TextAppearance_Material3_DisplayMedium)
                        setTypeface(typeface, android.graphics.Typeface.BOLD)
                        letterSpacing = 0.08f
                        setTextColor(ctx.themeColor(MR.attr.colorOnSurface))
                    },
                )
                addView(
                    TextView(ctx).apply {
                        text = getString(R.string.suzu_sync_pair_message, prompt.name)
                        gravity = Gravity.CENTER
                        setTextAppearance(MR.style.TextAppearance_Material3_BodyMedium)
                        setTextColor(ctx.themeColor(MR.attr.colorOnSurfaceVariant))
                        setPadding(0, (16 * dp).toInt(), 0, 0)
                    },
                )
            }
        val dialog =
            ctx.settingsSheet(
                icon = "shield_lock_outline",
                title = getString(R.string.suzu_sync_pair_title),
                body = body,
                cancel = getString(android.R.string.cancel),
                confirm =
                    SheetButton(getString(R.string.suzu_sync_pair_confirm)) {
                        accepted = true
                        SuzuSync.confirm(true)
                    },
            )
        dialog.setOnDismissListener { if (!accepted) SuzuSync.confirm(false) }
        promptDialog = dialog
        promptPeer = prompt.peer
        dialog.show()
    }

    private fun showNotice(s: SuzuSync.State) {
        val n = s.notice ?: return
        if (n.seq <= lastNotice) return
        lastNotice = n.seq
        val text =
            if (n.ok) {
                if (n.text.isEmpty()) getString(R.string.suzu_sync_done) else n.text
            } else if (s.peers.none { it.id == n.peer }) {
                getString(R.string.suzu_sync_pair_failed, n.text)
            } else {
                getString(R.string.suzu_sync_failed, n.text)
            }
        Toast.makeText(requireContext(), text, Toast.LENGTH_SHORT).show()
    }

    override fun onDestroyView() {
        lastStructure = null
        promptDialog?.setOnDismissListener(null)
        promptDialog?.dismiss()
        promptDialog = null
        promptPeer = null
        super.onDestroyView()
    }

    /** 右侧显示当前值和箭头的一行，如“同步配置　不同步 >” */
    private class ValuePreference(
        ctx: android.content.Context,
        private var value: CharSequence,
    ) : Preference(ctx) {
        init {
            widgetLayoutResource = R.layout.preference_widget_value_chevron
        }

        fun updateValue(newValue: CharSequence) {
            if (value == newValue) return
            value = newValue
            notifyChanged()
        }

        override fun onBindViewHolder(holder: PreferenceViewHolder) {
            super.onBindViewHolder(holder)
            (holder.findViewById(R.id.suzu_pref_value) as? TextView)?.text = value
        }
    }

    /** 右侧带浅色按钮的一行，如已配对设备的“立即同步” */
    private class ButtonPreference(
        ctx: android.content.Context,
        private var label: CharSequence,
        private var enabled: Boolean,
        private val onClick: () -> Unit,
    ) : Preference(ctx) {
        init {
            widgetLayoutResource = R.layout.preference_widget_tonal_button
        }

        fun updateButton(
            newLabel: CharSequence,
            enabled: Boolean,
        ) {
            if (label == newLabel && this.enabled == enabled) return
            label = newLabel
            this.enabled = enabled
            notifyChanged()
        }

        override fun onBindViewHolder(holder: PreferenceViewHolder) {
            super.onBindViewHolder(holder)
            (holder.findViewById(R.id.suzu_pref_button) as? MaterialButton)?.apply {
                text = label
                isEnabled = enabled
                setOnClickListener { onClick() }
            }
        }
    }
}
