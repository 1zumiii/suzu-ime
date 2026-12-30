/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync.webdav

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.graphics.Typeface
import android.os.Build
import android.os.PersistableBundle
import android.view.Gravity
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import androidx.fragment.app.Fragment
import androidx.lifecycle.lifecycleScope
import com.google.android.material.bottomsheet.BottomSheetDialog
import com.google.android.material.button.MaterialButton
import com.osfans.trime.R
import com.osfans.trime.suzu.sync.webdav.SuzuOffline
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.settingsSheet
import com.osfans.trime.ui.common.themeColor
import kotlinx.coroutines.launch
import com.google.android.material.R as MR

/** 查看同步码：默认遮住 */
internal class OfflineCodeSheet(
    private val fragment: Fragment,
) {
    fun show(): BottomSheetDialog {
        val ctx = fragment.requireContext()
        val app = ctx.applicationContext
        val scope = fragment.viewLifecycleOwner.lifecycleScope
        val hidden = List(5) { "•••••" }.joinToString("-")
        var shown = false
        val code =
            TextView(ctx).apply {
                text = hidden
                typeface = Typeface.MONOSPACE
                setTextAppearance(MR.style.TextAppearance_Material3_BodyLarge)
                setTextColor(ctx.themeColor(MR.attr.colorOnSurface))
            }
        val toggle = MaterialButton(ctx, null, androidx.appcompat.R.attr.borderlessButtonStyle).apply { setText(R.string.suzu_webdav_show) }
        toggle.setOnClickListener {
            scope.launch {
                val text = if (shown) hidden else SuzuOffline.secret(app) { it.core.code() } ?: return@launch
                shown = !shown
                code.text = text
                toggle.setText(if (shown) R.string.suzu_webdav_hide else R.string.suzu_webdav_show)
            }
        }
        val body =
            LinearLayout(ctx).apply {
                gravity = Gravity.CENTER_VERTICAL
                addView(code, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
                addView(toggle)
            }
        return ctx.settingsSheet(
            icon = "key_variant",
            title = ctx.getString(R.string.suzu_webdav_code),
            message = ctx.getString(R.string.suzu_webdav_code_note),
            body = body,
            cancel = ctx.getString(android.R.string.cancel),
            confirm =
                SheetButton(ctx.getString(android.R.string.copy)) {
                    scope.launch {
                        SecretClip.copy(app, SuzuOffline.secret(app) { it.core.code() } ?: return@launch)
                        Toast.makeText(app, R.string.suzu_webdav_copied, Toast.LENGTH_LONG).show()
                    }
                },
        ).also { it.show() }
    }
}

/** 复制同步码和加入信息。标成敏感内容，系统不显示预览，Suzu 自己的剪贴板记录也不收 */
internal object SecretClip {
    const val LABEL = "suzu-secret"

    fun copy(
        ctx: Context,
        text: String,
    ) {
        val clip = ClipData.newPlainText(LABEL, text)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
            clip.description.extras = PersistableBundle().apply { putBoolean("android.content.extra.IS_SENSITIVE", true) }
        }
        (ctx.getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager).setPrimaryClip(clip)
    }
}
