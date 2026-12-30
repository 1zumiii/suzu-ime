/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync.webdav

import android.content.ActivityNotFoundException
import android.content.Intent
import android.content.res.ColorStateList
import android.graphics.Typeface
import android.net.Uri
import android.text.Editable
import android.text.InputType
import android.text.TextUtils
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.WindowManager
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import androidx.core.view.ViewCompat
import androidx.core.view.isVisible
import androidx.core.widget.NestedScrollView
import androidx.core.widget.doAfterTextChanged
import androidx.fragment.app.Fragment
import androidx.lifecycle.lifecycleScope
import com.google.android.material.bottomsheet.BottomSheetBehavior
import com.google.android.material.bottomsheet.BottomSheetDialog
import com.google.android.material.bottomsheet.BottomSheetDragHandleView
import com.google.android.material.button.MaterialButton
import com.google.android.material.materialswitch.MaterialSwitch
import com.osfans.trime.R
import com.osfans.trime.suzu.sync.SyncSheet
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.mdi
import com.osfans.trime.ui.common.settingsSheet
import com.osfans.trime.ui.common.themeColor
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import com.google.android.material.R as MR

/** 开启、加入或修改 WebDAV 设置（方案 A：紧凑单行头部 + 柔和填充卡片输入框 + 对称双按钮） */
internal class OfflineSetupSheet(
    private val fragment: Fragment,
    private val section: OfflineSection,
    private var mode: Mode,
    private var draft: OfflineDraft = OfflineDraft(),
    /** 接着上一张表单填，不重新读已存的设置 */
    private val keepsDraft: Boolean = false,
    /** 另一台设备经蓝牙发来的，已经填好，不用粘贴 */
    private val offer: OfflineOffer? = null,
) : SyncSheet(fragment.requireContext()) {
    enum class Mode { CREATE, JOIN, EDIT }

    private val app = ctx.applicationContext
    private val saved = SuzuOffline.view.value.service
    private val savedPassword = SuzuOffline.view.value.hasPassword
    private val adapters = RemoteNative.adapters
    private var invite: OfflineInvite? = offer?.run { OfflineInvite(service.service, service.address, service.account, code) }

    /** 已经找过的地址，免得每次都重新找 */
    private var checked = ""
    private var job: Job? = null

    @Volatile private var stop: (() -> Unit)? = null
    private var filling = false

    private lateinit var dialog: BottomSheetDialog
    private lateinit var confirm: MaterialButton

    private val pasted = SoftField(R.string.suzu_webdav_paste)
    private val server = SoftField(R.string.suzu_webdav_server, InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_URI)
    private val port = SoftField(R.string.suzu_webdav_port, InputType.TYPE_CLASS_NUMBER, monospace = true)
    private val account = SoftField(R.string.suzu_webdav_account, InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_EMAIL_ADDRESS)
    private val password = SoftField(R.string.suzu_webdav_password, InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD, isPassword = true)

    private val address =
        LinearLayout(ctx).apply {
            orientation = LinearLayout.HORIZONTAL
            addView(server.view, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
            addView(port.view, LinearLayout.LayoutParams(dp(96), WRAP_CONTENT).apply { marginStart = dp(10) })
        }

    private val httpSwitch = MaterialSwitch(ctx)
    private val httpCard =
        LinearLayout(ctx).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(14), dp(10), dp(14), dp(10))
            val bgFill = if (isNight) 0xFF352C24.toInt() else 0xFFFFF8E1.toInt()
            val bgStroke = if (isNight) 0x40F59E0B else 0x59F59E0B
            val titleColor = if (isNight) 0xFFFCD34D.toInt() else 0xFF92400E.toInt()
            val bodyColor = if (isNight) 0xFFD4B98C.toInt() else 0xFFB45309.toInt()
            background = rounded(bgFill, 14, bgStroke, 1f)
            val texts =
                LinearLayout(ctx).apply {
                    orientation = LinearLayout.VERTICAL
                    addView(
                        TextView(ctx).apply {
                            setText(R.string.suzu_webdav_http)
                            setTextAppearance(MR.style.TextAppearance_Material3_LabelLarge)
                            setTextColor(titleColor)
                        },
                    )
                    addView(
                        TextView(ctx).apply {
                            setText(R.string.suzu_webdav_http_summary)
                            setTextAppearance(MR.style.TextAppearance_Material3_BodySmall)
                            setTextColor(bodyColor)
                            setPadding(0, dp(2), 0, 0)
                        },
                    )
                }
            addView(texts, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply { marginEnd = dp(12) })
            addView(httpSwitch)
        }

    private val folderDot = View(ctx)
    private val folderText =
        TextView(ctx).apply {
            setTextAppearance(MR.style.TextAppearance_Material3_BodySmall)
            setTextColor(ctx.themeColor(MR.attr.colorOnSurfaceVariant))
            typeface = Typeface.MONOSPACE
            maxLines = 1
            ellipsize = TextUtils.TruncateAt.MIDDLE
        }
    private val folderBar =
        LinearLayout(ctx).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(12), dp(9), dp(12), dp(9))
            background = rounded(ctx.themeColor(MR.attr.colorSurfaceContainerLow), 12, subtleStroke, 0.75f)
            addView(folderDot, LinearLayout.LayoutParams(dp(8), dp(8)).apply { marginEnd = dp(8) })
            addView(folderText, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
        }

    private val help =
        TextView(ctx).apply {
            setText(R.string.suzu_webdav_app_password_help)
            setTextAppearance(MR.style.TextAppearance_Material3_BodySmall)
            setTextColor(ctx.themeColor(androidx.appcompat.R.attr.colorPrimary))
            setPadding(dp(4), dp(4), dp(4), dp(4))
        }

    private val setupNote =
        TextView(ctx).apply {
            setText(R.string.suzu_webdav_setup_note)
            setTextAppearance(MR.style.TextAppearance_Material3_BodySmall)
            setTextColor(ctx.themeColor(MR.attr.colorOnSurfaceVariant))
            setPadding(dp(4), 0, dp(4), 0)
        }

    private val serviceButtons = mutableMapOf<String, TextView>()
    private val servicesBar =
        LinearLayout(ctx).apply {
            orientation = LinearLayout.HORIZONTAL
            setPadding(dp(4), dp(4), dp(4), dp(4))
            background = rounded(ctx.themeColor(MR.attr.colorSurfaceContainerLow), 12, subtleStroke, 0.75f)
        }

    private val resultView =
        TextView(ctx).apply {
            setTextAppearance(MR.style.TextAppearance_Material3_BodySmall)
            setPadding(dp(4), 0, dp(4), 0)
            maxLines = 2
            isVisible = false
        }

    private val test =
        MaterialButton(ctx, null, MR.attr.materialButtonTonalStyle).apply {
            setText(R.string.suzu_webdav_test)
            minHeight = dp(46)
            val primary = ctx.themeColor(androidx.appcompat.R.attr.colorPrimary)
            backgroundTintList = ColorStateList.valueOf(withAlpha(primary, if (isNight) 0x26 else 0x1A))
            setTextColor(primary)
        }

    private val form = LinearLayout(ctx).apply { orientation = LinearLayout.VERTICAL }

    private val preset: String get() = adapters.firstOrNull { it.id == draft.service }?.preset.orEmpty()

    fun show(): BottomSheetDialog {
        load()
        build()
        val titleText =
            offer?.let { ctx.getString(R.string.suzu_webdav_setup_offer, it.from) } ?: ctx.getString(
                when (mode) {
                    Mode.CREATE -> R.string.suzu_webdav_setup_create
                    Mode.JOIN -> R.string.suzu_webdav_setup_join
                    Mode.EDIT -> R.string.suzu_webdav_edit
                },
            )
        val confirmLabel =
            ctx.getString(
                when (mode) {
                    Mode.CREATE -> R.string.suzu_webdav_enable
                    Mode.JOIN -> R.string.suzu_webdav_join_action
                    Mode.EDIT -> R.string.suzu_webdav_save
                },
            )
        confirm =
            MaterialButton(ctx).apply {
                text = confirmLabel
                minHeight = dp(46)
                setOnClickListener { submit() }
            }

        dialog = BottomSheetDialog(ctx)
        val primary = ctx.themeColor(androidx.appcompat.R.attr.colorPrimary)
        val header =
            LinearLayout(ctx).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                val iconTile =
                    FrameLayout(ctx).apply {
                        background = rounded(withAlpha(primary, if (isNight) 0x26 else 0x1A), 10)
                        addView(
                            ImageView(ctx).apply {
                                setImageDrawable(ctx.mdi("cloud_outline", primary, 20))
                            },
                            FrameLayout.LayoutParams(dp(20), dp(20), Gravity.CENTER),
                        )
                    }
                val titleView =
                    TextView(ctx).apply {
                        text = titleText
                        setTextAppearance(MR.style.TextAppearance_Material3_TitleMedium)
                        setTypeface(typeface, Typeface.BOLD)
                        setTextColor(ctx.themeColor(MR.attr.colorOnSurface))
                        ViewCompat.setAccessibilityHeading(this, true)
                    }
                val closeBtn =
                    ImageView(ctx).apply {
                        scaleType = ImageView.ScaleType.CENTER
                        setImageDrawable(ctx.mdi("close", withAlpha(ctx.themeColor(MR.attr.colorOnSurfaceVariant), 0xB3), 16))
                        contentDescription = ctx.getString(android.R.string.cancel)
                        val tv = TypedValue()
                        ctx.theme.resolveAttribute(android.R.attr.selectableItemBackgroundBorderless, tv, true)
                        setBackgroundResource(tv.resourceId)
                        setOnClickListener { dialog.dismiss() }
                    }
                addView(iconTile, LinearLayout.LayoutParams(dp(36), dp(36)).apply { marginEnd = dp(12) })
                addView(titleView, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply { marginEnd = dp(8) })
                addView(closeBtn, LinearLayout.LayoutParams(dp(32), dp(32)))
            }

        val actionsRow =
            LinearLayout(ctx).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                addView(test, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply { marginEnd = dp(10) })
                addView(confirm, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
            }

        val content =
            LinearLayout(ctx).apply {
                orientation = LinearLayout.VERTICAL
                setPadding(dp(20), 0, dp(20), dp(20))
                addView(header, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
                addView(form, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = dp(14) })
                addView(actionsRow, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = dp(16) })
            }

        val root =
            LinearLayout(ctx).apply {
                orientation = LinearLayout.VERTICAL
                isFocusableInTouchMode = true
                addView(BottomSheetDragHandleView(ctx))
                addView(
                    NestedScrollView(ctx).apply {
                        clipToPadding = false
                        addView(content)
                    },
                    LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT),
                )
            }

        dialog.setContentView(root)
        dialog.window?.setSoftInputMode(
            WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE or WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN,
        )
        dialog.behavior.state = BottomSheetBehavior.STATE_EXPANDED
        dialog.behavior.skipCollapsed = true
        dialog.setOnDismissListener {
            job?.cancel()
            stop?.invoke()
        }
        render()
        dialog.show()
        return dialog
    }

    private fun load() {
        if (keepsDraft) return
        if (offer != null) {
            draft = offer.draft
            checked = draft.address
            return
        }
        val service = saved
        draft =
            if (service != null) {
                OfflineDraft(service.service, account = service.account, allowsHttp = service.allowsHttp).at(service.address)
            } else {
                OfflineDraft(adapters.firstOrNull()?.id.orEmpty()).let { d ->
                    draft = d
                    d.at(preset)
                }
            }
        checked = draft.address
    }

    private fun build() {
        fun add(
            v: View,
            top: Int = 10,
        ) = form.addView(v, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = dp(top) })

        if (mode == Mode.JOIN && offer == null) add(pasted.view, 0)

        for (a in adapters) {
            val tab =
                TextView(ctx).apply {
                    text = a.name
                    gravity = Gravity.CENTER
                    setTextAppearance(MR.style.TextAppearance_Material3_LabelLarge)
                    setPadding(dp(8), dp(8), dp(8), dp(8))
                    setOnClickListener {
                        if (filling || draft.service == a.id) return@setOnClickListener
                        val before = preset
                        val old = draft.address
                        draft = draft.copy(service = a.id)
                        if (preset.isNotEmpty() || old == before) draft = draft.at(preset)
                        checked = draft.address
                        clear()
                        render()
                    }
                }
            serviceButtons[a.id] = tab
            servicesBar.addView(tab, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
        }
        add(servicesBar, if (mode == Mode.JOIN && offer == null) 10 else 0)
        add(address, 10)
        add(httpCard, 10)
        add(account.view, 10)
        add(password.view, 10)
        add(folderBar, 10)
        add(help, 6)
        if (mode != Mode.EDIT) add(setupNote, 8)
        add(resultView, 8)

        pasted.edit.doAfterTextChanged { if (!filling) paste(it?.toString().orEmpty()) }
        // 粘贴整段网址时把端口拆过去，手打时等离开这一栏再拆
        server.edit.doAfterTextChanged { e ->
            if (filling || e == null) return@doAfterTextChanged
            clean(e, RemoteAddress.clean(e.toString()))
            val grown = e.length - draft.server.length
            draft = draft.copy(server = e.toString())
            if (grown > 1) splitPort()
            edited()
        }
        server.setOnFocusChange { on ->
            if (on) return@setOnFocusChange
            splitPort()
            draft.problem(hasPassword = true, beforeFinding = true)?.takeIf { it.first == OfflineDraft.Field.SERVER && draft.server.isNotBlank() }?.let(::showProblem)
        }
        port.edit.doAfterTextChanged { e ->
            if (filling || e == null) return@doAfterTextChanged
            clean(e, e.filter { it in '0'..'9' }.take(5).toString())
            draft = draft.copy(port = e.toString())
            edited()
            if (RemoteAddress.check("a", draft.port) == RemoteAddress.Problem.PORT) port.error = ctx.getString(R.string.suzu_webdav_bad_port)
        }
        account.edit.doAfterTextChanged {
            if (filling) return@doAfterTextChanged
            draft = draft.copy(account = it?.toString().orEmpty())
            account.error = null
            say("")
            hint()
        }
        password.edit.doAfterTextChanged {
            if (filling) return@doAfterTextChanged
            draft = draft.copy(password = it?.toString().orEmpty())
            password.error = null
            say("")
        }
        httpSwitch.setOnCheckedChangeListener { _, on ->
            if (filling) return@setOnCheckedChangeListener
            draft = draft.copy(allowsHttp = on)
            say("")
        }
        help.setOnClickListener {
            val url = adapters.firstOrNull { it.id == draft.service }?.passwordHelp.orEmpty()
            try {
                fragment.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url)))
            } catch (_: ActivityNotFoundException) {
                Toast.makeText(ctx, url, Toast.LENGTH_LONG).show()
            }
        }
        test.setOnClickListener { submit(testing = true) }
    }

    private fun clean(
        e: Editable,
        to: String,
    ) {
        if (e.toString() == to) return
        filling = true
        e.replace(0, e.length, to)
        filling = false
    }

    private fun splitPort() {
        val typed = RemoteAddress.split(draft.server)
        if (typed.port.isEmpty()) return
        draft = draft.copy(server = typed.server, port = typed.port)
        render()
    }

    private fun edited() {
        if (draft.address != checked) clear() // 用户改的，不是自动补全的
        details()
    }

    private fun clear() {
        listOf(server, port, account, password).forEach { it.error = null }
        say("")
    }

    private fun paste(text: String) {
        val a = SuzuOffline.actions(app)
        invite = if (text.isBlank()) null else a?.core?.parseInvite(text)
        pasted.error = if (text.isNotBlank() && invite == null) ctx.getString(R.string.suzu_webdav_paste_bad) else null
        invite?.takeIf { it.address.isNotEmpty() }?.let { v ->
            val service = v.service.takeIf { id -> adapters.any { it.id == id } } ?: draft.service
            val next = draft.copy(service = service, account = v.account).at(v.address)
            draft = if (next.address == draft.address) next else next.copy(allowsHttp = false) // 每台设备各自确认
            checked = draft.address
            clear()
        }
        render()
    }

    /** 把草稿写回各栏，并决定显示哪些 */
    private fun render() {
        filling = true
        for ((id, tab) in serviceButtons) {
            val selected = id == draft.service
            tab.background = if (selected) rounded(ctx.themeColor(MR.attr.colorSecondaryContainer), 9) else null
            tab.setTextColor(ctx.themeColor(if (selected) MR.attr.colorOnSecondaryContainer else MR.attr.colorOnSurfaceVariant))
        }
        for ((f, v) in listOf(server to draft.server, port to draft.port, account to draft.account, password to draft.password)) {
            if (f.edit.text?.toString() != v) f.edit.setText(v)
        }
        filling = false
        pasted.helper = ctx.getString(R.string.suzu_webdav_paste_help)
        port.setPlaceholder(ctx.getString(R.string.suzu_webdav_port_default))
        details()
    }

    private fun details() {
        val ready = mode != Mode.JOIN || invite != null
        for (i in 0 until form.childCount) form.getChildAt(i).takeIf { it !== pasted.view && it !== resultView }?.isVisible = ready
        servicesBar.isVisible = ready && adapters.size > 1 // 只有一种时不用选
        val adapter = adapters.firstOrNull { it.id == draft.service }
        // 地址固定的服务不必显示
        address.isVisible = ready && (preset.isEmpty() || draft.address != preset)
        httpCard.isVisible = ready && draft.offersHttp
        filling = true
        httpSwitch.isChecked = draft.allowsHttp
        filling = false
        val root = draft.remote.root?.let { u -> runCatching { Uri.decode(u.toString()) }.getOrNull() }
        folderBar.isVisible = ready && root != null
        folderText.text = root.orEmpty()
        val isHttpUrl = root?.startsWith("http://", ignoreCase = true) == true
        folderDot.background = rounded(if (isHttpUrl) 0xFFF59E0B.toInt() else 0xFF34D399.toInt(), 99)
        help.isVisible = ready && !adapter?.passwordHelp.isNullOrEmpty()
        password.setLabel(ctx.getString(if (help.isVisible) R.string.suzu_webdav_app_password else R.string.suzu_webdav_password))
        hint()
        test.isVisible = ready
        if (::confirm.isInitialized) confirm.isEnabled = ready && job?.isActive != true
    }

    private fun hint() {
        password.setPlaceholder(if (hasPassword) ctx.getString(R.string.suzu_webdav_password_keep) else null)
    }

    private val hasPassword: Boolean get() = savedPassword && saved?.secretKey == draft.remote.secretKey

    private fun showProblem(p: Pair<OfflineDraft.Field, Int>) {
        val text = ctx.getString(p.second)
        when (p.first) {
            OfflineDraft.Field.SERVER -> if (address.isVisible) server.error = text else say(text, bad = true)
            OfflineDraft.Field.PORT -> port.error = text
            OfflineDraft.Field.ACCOUNT -> account.error = text
            OfflineDraft.Field.PASSWORD -> password.error = text
            OfflineDraft.Field.HTTP -> say(text, bad = true)
        }
    }

    private fun say(
        text: String,
        bad: Boolean = false,
        ok: Boolean = false,
    ) {
        resultView.text = text
        resultView.isVisible = text.isNotEmpty()
        val color =
            when {
                bad -> ctx.themeColor(androidx.appcompat.R.attr.colorError)
                ok -> if (isNight) 0xFF34D399.toInt() else 0xFF059669.toInt()
                else -> ctx.themeColor(MR.attr.colorOnSurfaceVariant)
            }
        resultView.setTextColor(color)
    }

    private fun setWorking(on: Boolean) {
        listOf(pasted, server, port, account, password).forEach { it.isEnabled = !on }
        serviceButtons.values.forEach { it.isEnabled = !on }
        httpSwitch.isEnabled = !on
        test.isEnabled = !on
        confirm.isEnabled = !on
    }

    private fun submit(
        testing: Boolean = false,
        evenIfFound: Boolean = false,
    ) {
        if (job?.isActive == true) return
        splitPort()
        clear()
        draft.problem(hasPassword, beforeFinding = true)?.let { return showProblem(it) }
        section.withLocalNetwork(draft.remote) { begin(testing, evenIfFound) }
    }

    private fun begin(
        testing: Boolean,
        evenIfFound: Boolean,
    ) {
        setWorking(true)
        say(ctx.getString(R.string.suzu_webdav_checking))
        job =
            fragment.viewLifecycleOwner.lifecycleScope.launch {
                var failed: String? = null
                var found = false
                try {
                    failed = locate()
                    if (failed != null) return@launch
                    draft.problem(hasPassword)?.let {
                        failed = ctx.getString(it.second)
                        return@launch
                    }
                    val typed = draft
                    val a = withContext(Dispatchers.IO) { SuzuOffline.actions(app) }
                    if (a == null) {
                        failed = ctx.getString(R.string.suzu_sync_not_running)
                        return@launch
                    }
                    if (testing) {
                        failed = withContext(Dispatchers.IO) { a.test(typed) { r -> stop = r::cancel } }
                        return@launch
                    }
                    val kind =
                        when (mode) {
                            Mode.CREATE -> OfflineActions.Setup.Create(evenIfFound)
                            Mode.JOIN -> OfflineActions.Setup.Join(invite?.code.orEmpty())
                            Mode.EDIT -> OfflineActions.Setup.Edit
                        }
                    when (val r = withContext(Dispatchers.IO) { a.setUp(typed, kind) { r -> stop = r::cancel }.also { SuzuOffline.refresh(app) } }) {
                        is OfflineActions.Result.Done -> {
                            stop = null
                            dialog.dismiss()
                            r.note?.let { Toast.makeText(app, it, Toast.LENGTH_LONG).show() }
                            SuzuOffline.run(app, OfflineTask.Sync) // 开启后马上同步一次
                        }
                        OfflineActions.Result.Found -> found = true
                        is OfflineActions.Result.Failed -> failed = r.why
                    }
                } finally {
                    stop = null
                    setWorking(false)
                    val why = failed
                    if (why != null) {
                        say(why, bad = true)
                    } else if (testing) {
                        say(ctx.getString(R.string.suzu_webdav_test_ok), ok = true)
                    } else {
                        say("")
                    }
                    if (found) askFound()
                }
            }
    }

    /** 只写了主机时先找到完整的地址。返回问题 */
    private suspend fun locate(): String? {
        if (checked == draft.address || !RemoteFinder.needed(draft.address)) return null
        val typed = draft.address
        val found = withContext(Dispatchers.IO) { RemoteFinder.find(typed) { h -> stop = h::cancel } }
        return when (found) {
            is RemoteFinder.Found.Failed -> OfflineText(ctx).reason(found.error)
            is RemoteFinder.Found.Address -> {
                draft = draft.at(found.url.toString())
                checked = draft.address
                render()
                null
            }
        }
    }

    private fun askFound() {
        ctx.settingsSheet(
            icon = "cloud_outline",
            title = ctx.getString(R.string.suzu_webdav_found),
            message = ctx.getString(R.string.suzu_webdav_found_message),
            cancel = ctx.getString(android.R.string.cancel),
            extra = SheetButton(ctx.getString(R.string.suzu_webdav_create_anyway)) { submit(evenIfFound = true) },
            confirm =
                SheetButton(ctx.getString(R.string.suzu_webdav_join)) {
                    dialog.dismiss()
                    val next = OfflineSetupSheet(fragment, section, Mode.JOIN, draft, keepsDraft = true)
                    next.checked = checked
                    next.show()
                },
        ).show()
    }
}
