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
import android.text.format.DateUtils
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
import androidx.preference.SwitchPreferenceCompat
import com.google.android.material.bottomsheet.BottomSheetDialog
import androidx.navigation.fragment.findNavController
import com.osfans.trime.R
import com.osfans.trime.ui.main.NavigationRoute
import com.osfans.trime.util.navigateWithAnim
import com.osfans.trime.suzu.migration.LegacyPackageMigration
import com.osfans.trime.suzu.migration.RimeMigrationArchive
import com.osfans.trime.suzu.sync.webdav.OfflineSection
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
    private val offline = OfflineSection(this) { peerSheet?.update(SuzuSync.state.value) }
    private var promptDialog: BottomSheetDialog? = null
    private var promptPeer: String? = null
    private var peerSheet: PeerDetailSheet? = null
    private var lastNotice = 0L
    private var rows: Rows? = null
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
        offline.onViewCreated()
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
        peerSheet?.update(s)
        val rows = rows ?: build(s).also { rows = it }
        val nearbyIds = s.nearby.map { it.id }.toSet()
        rows.paired.show(
            s.peers.map { p -> "peer_head_${p.id}" to { peerRow(p) } }
                .ifEmpty { listOf("peers_empty" to ::emptyRow) },
        )
        for (p in s.peers) {
            rows.paired.findPreference<ButtonPreference>("peer_head_${p.id}")?.apply {
                val near = p.id in nearbyIds
                title = p.name.ifEmpty { p.id }
                summary = status(p, near)
                updateButton(syncButton(s.busy[p.id]), enabled = near && p.id !in s.busy)
            }
        }

        rows.switch.isChecked = s.nearbyOn
        rows.name.updateValue(if (s.running) s.myName else getString(R.string.suzu_sync_not_running))
        rows.footer.isVisible = s.nearbyOn
        val pairedIds = s.peers.map { it.id }.toSet()
        val unpaired = if (s.nearbyOn) s.nearby.filter { it.id !in pairedIds } else emptyList()
        val hint = if (s.nearbyOn) nearbyHint(s, unpaired.isEmpty()) else null
        rows.nearby.show(
            unpaired.map { n -> "nearby_${n.id}" to { nearbyRow(n) } } +
                listOfNotNull(hint?.let { h -> "$HINT${h.name}" to { hintRow(h) } }),
            keep = setOf(rows.switch, rows.name),
        )
        for (n in unpaired) {
            rows.nearby.findPreference<ValuePreference>("nearby_${n.id}")?.apply {
                title = n.name
                updateValue(getString(if (s.pairing) R.string.suzu_sync_pairing else R.string.suzu_sync_pair))
                isEnabled = !s.pairing
            }
        }
    }

    /** 页面上一直都在的几行。状态变化时不重建，重建会让整页闪一下 */
    private class Rows(
        val paired: PreferenceCategory,
        val nearby: PreferenceCategory,
        val switch: SwitchPreferenceCompat,
        val name: ValuePreference,
        val footer: Preference,
    )

    /** 只增减有变化的行，其余的原样留着 */
    private fun PreferenceCategory.show(
        wanted: List<Pair<String, () -> Preference>>,
        keep: Set<Preference> = emptySet(),
    ) {
        val keys = wanted.map { it.first }.toSet()
        (0 until preferenceCount).map(::getPreference).filter { it !in keep && it.key !in keys }.forEach(::removePreference)
        var added = false
        for ((name, make) in wanted) {
            if (findPreference<Preference>(name) != null) continue
            // 提示总在最后，新发现的设备排在它前面
            addPreference(make().apply { key = name; order = if (name.startsWith(HINT)) Int.MAX_VALUE - 1 else nextOrder++ })
            added = true
        }
        if (added) decorateForCards(this)
    }

    private var nextOrder = 10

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

    private fun build(s: SuzuSync.State): Rows {
        val ctx = requireContext()
        val screen = preferenceScreen
        screen.removeAll()
        offline.render(screen)

        // 已配对的设备：所有设备收在同一张卡片，每台一行；点右侧同步，点整行打开详情弹窗
        val paired = category(screen, R.string.suzu_sync_paired)

        // 附近的设备：开关、本机名称、查找状态、未配对的设备
        val nearby = category(screen, R.string.suzu_sync_nearby)
        val switch =
            SwitchPreferenceCompat(ctx).apply {
                key = "sync_nearby_switch"
                order = 0
                isPersistent = false
                mdiIcon("bluetooth")
                title = getString(R.string.suzu_sync_nearby_switch)
                summary = getString(R.string.suzu_sync_nearby_switch_summary)
                isChecked = s.nearbyOn
                setOnPreferenceChangeListener { _, v ->
                    SuzuSync.setNearby(ctx, v as Boolean)
                    if (v && SuzuSync.needsPermission(ctx)) askPermission.launch(SuzuSync.permissions)
                    true
                }
            }
        nearby.addPreference(switch)
        val name =
            ValuePreference(ctx, "", showChevron = false).apply {
                key = "sync_self_name"
                order = 1
                mdiIcon("cellphone")
                isSelectable = false
                title = getString(R.string.suzu_sync_device_name)
            }
        nearby.addPreference(name)
        val footer = footer(getString(R.string.suzu_sync_footer))
        screen.addPreference(footer)

        renderMigration(screen)
        decorateForCards(screen)
        return Rows(paired, nearby, switch, name, footer)
    }

    private fun emptyRow(): Preference =
        Preference(requireContext()).apply {
            layoutResource = R.layout.preference_centered_hint
            isSelectable = false
            title = getString(R.string.suzu_sync_paired_empty)
        }

    private fun peerRow(p: SuzuSync.Peer): Preference {
        val ctx = requireContext()
        return ButtonPreference(ctx, "", enabled = false) {
            if (!SuzuSync.syncNow(p.id)) Toast.makeText(ctx, R.string.suzu_sync_not_nearby, Toast.LENGTH_LONG).show()
        }.apply {
            mdiIcon(platformIcon(p.platform))
            setOnPreferenceClickListener {
                openPeerSheet(p.id)
                true
            }
        }
    }

    private fun nearbyRow(n: SuzuSync.Nearby): Preference =
        ValuePreference(requireContext(), "").apply {
            mdiIcon(platformIcon(n.platform))
            setOnPreferenceClickListener {
                pickRole(n)
                true
            }
        }

    private fun openPeerSheet(peerId: String) {
        peerSheet?.dismiss()
        val sheet =
            PeerDetailSheet(
                ctx = requireContext(),
                peerId = peerId,
                onForget = ::confirmForget,
                onDismissed = { peerSheet = null },
            )
        peerSheet = sheet
        if (sheet.show(SuzuSync.state.value) == null) peerSheet = null
    }

    /** 附近设备列表下面的一行：缺权限、蓝牙没开，或正在等 */
    private enum class Hint { PERMISSION_SETTINGS, PERMISSION, BLUETOOTH_OFF, LOCATION_OFF, UNSUPPORTED, SEARCHING }

    private fun nearbyHint(
        s: SuzuSync.State,
        waiting: Boolean,
    ): Hint? =
        when {
            SuzuSync.needsPermission(requireContext()) -> if (permissionBlocked) Hint.PERMISSION_SETTINGS else Hint.PERMISSION
            s.radio == SyncBluetooth.Radio.DISABLED -> Hint.BLUETOOTH_OFF
            waiting && SuzuSync.needsLocation(requireContext()) -> Hint.LOCATION_OFF
            s.radio == SyncBluetooth.Radio.UNSUPPORTED -> Hint.UNSUPPORTED
            waiting -> Hint.SEARCHING
            else -> null
        }

    private fun hintRow(h: Hint): Preference {
        val pref = Preference(requireContext()).apply { isIconSpaceReserved = false }

        fun onClick(action: () -> Unit) =
            pref.setOnPreferenceClickListener {
                action()
                true
            }
        when (h) {
            Hint.PERMISSION_SETTINGS, Hint.PERMISSION -> {
                val blocked = h == Hint.PERMISSION_SETTINGS
                pref.title = getString(if (blocked) R.string.suzu_sync_permission_settings else R.string.suzu_sync_permission_grant)
                pref.summary = getString(R.string.suzu_sync_permission)
                onClick { if (blocked) openAppSettings() else askPermission.launch(SuzuSync.permissions) }
            }
            Hint.BLUETOOTH_OFF -> {
                pref.title = getString(R.string.suzu_sync_bluetooth_off)
                onClick { turnOnBluetooth.launch(Intent(BluetoothAdapter.ACTION_REQUEST_ENABLE)) }
            }
            Hint.LOCATION_OFF -> {
                pref.title = getString(R.string.suzu_sync_location_off)
                pref.summary = getString(R.string.suzu_sync_location_off_summary)
                onClick { openSettings(Intent(Settings.ACTION_LOCATION_SOURCE_SETTINGS)) }
            }
            Hint.UNSUPPORTED -> {
                pref.title = getString(R.string.suzu_sync_bluetooth_unsupported)
                pref.isSelectable = false
            }
            Hint.SEARCHING -> {
                pref.layoutResource = R.layout.preference_progress_row
                pref.isSelectable = false
                pref.title = getString(R.string.suzu_sync_searching)
            }
        }
        return pref
    }

    private companion object {
        const val HINT = "nearby_hint_"
    }

    private fun openAppSettings() =
        openSettings(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", requireContext().packageName, null)))

    private fun openSettings(intent: Intent) {
        runCatching { startActivity(intent) }.onFailure { Timber.w(it, "sync: cannot open system settings") }
    }

    // 迁移：配置与备份、旧版数据（装过旧包名时）、导出 Rime 数据（给没装 Shizuku 的设备迁移用）
    private fun renderMigration(screen: PreferenceGroup) {
        val ctx = requireContext()
        val cat = category(screen, R.string.suzu_sync_migration)
        cat.addPreference(
            Preference(ctx).apply {
                mdiIcon("backup_restore")
                title = getString(R.string.profile)
                setOnPreferenceClickListener {
                    findNavController().navigateWithAnim(NavigationRoute.Profile)
                    true
                }
            },
        )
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
            if (n.offer) {
                if (n.ok) getString(R.string.suzu_webdav_offer_sent) else getString(R.string.suzu_webdav_offer_failed, n.text)
            } else if (n.ok) {
                if (n.text.isEmpty()) getString(R.string.suzu_sync_done) else n.text
            } else if (s.peers.none { it.id == n.peer }) {
                getString(R.string.suzu_sync_pair_failed, n.text)
            } else {
                getString(R.string.suzu_sync_failed, n.text)
            }
        Toast.makeText(requireContext(), text, Toast.LENGTH_SHORT).show()
    }

    override fun onDestroyView() {
        rows = null
        offline.onDestroyView()
        peerSheet?.dismiss()
        peerSheet = null
        promptDialog?.setOnDismissListener(null)
        promptDialog?.dismiss()
        promptDialog = null
        promptPeer = null
        super.onDestroyView()
    }
}
