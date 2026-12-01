// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd.android

import android.content.ClipboardManager
import android.content.Context
import android.inputmethodservice.InputMethodService
import android.os.Build
import android.view.inputmethod.ExtractedTextRequest
import android.view.inputmethod.InputConnection
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.ime.keyboard.EditorOp
import com.osfans.trime.suzu.kbd.HostActions
import com.osfans.trime.util.AppUtils
import com.osfans.trime.util.customFormatDateTime
import timber.log.Timber

class AndroidHostActions(
    private val context: Context,
    private val connection: () -> InputConnection?,
    private val prefs: AppPrefs = AppPrefs.defaultInstance(),
    private val clipboardManager: ClipboardManager =
        context.getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager,
    private val hideSelf: () -> Unit,
    private val launchSettings: () -> Unit = { AppUtils.launchMainActivity(context) },
    private val sdkInt: Int = Build.VERSION.SDK_INT,
) : HostActions {
    constructor(
        service: InputMethodService,
        prefs: AppPrefs = AppPrefs.defaultInstance(),
    ) : this(
        context = service,
        connection = { service.currentInputConnection },
        prefs = prefs,
        hideSelf = { service.requestHideSelf(0) },
    )

    override fun clipboardText(): String? {
        val clip = clipboardManager.primaryClip ?: return null
        if (clip.itemCount <= 0) return null
        return clip.getItemAt(0)?.coerceToText(context)?.toString()?.takeIf { it.isNotEmpty() }
    }

    override fun editorShortcut(op: EditorOp): Boolean {
        val ic = connection() ?: return false
        return when (op) {
            EditorOp.Undo -> {
                sdkInt >= Build.VERSION_CODES.M &&
                    prefs.keyboard.hookCtrlZY.getValue() &&
                    ic.performContextMenuAction(android.R.id.undo)
            }
            EditorOp.SelectAll -> {
                prefs.keyboard.hookCtrlA.getValue() &&
                    ic.performContextMenuAction(android.R.id.selectAll)
            }
            EditorOp.Cut -> {
                if (prefs.keyboard.hookCtrlCV.getValue()) {
                    val et = ic.getExtractedText(ExtractedTextRequest().apply { token = 0 }, 0)
                    if (et != null && et.selectionStart != et.selectionEnd) {
                        return ic.performContextMenuAction(android.R.id.cut)
                    }
                }
                Timber.w("editorShortcut cut fail")
                false
            }
            EditorOp.Copy -> {
                if (prefs.keyboard.hookCtrlCV.getValue()) {
                    val et = ic.getExtractedText(ExtractedTextRequest().apply { token = 0 }, 0)
                    if (et != null && et.selectionStart != et.selectionEnd) {
                        val result = ic.performContextMenuAction(android.R.id.copy)
                        if (result) {
                            clearTextSelection(ic)
                        }
                        return result
                    }
                }
                Timber.w("editorShortcut copy fail")
                false
            }
            EditorOp.Paste -> {
                if (prefs.keyboard.hookCtrlCV.getValue()) {
                    val et = ic.getExtractedText(ExtractedTextRequest().apply { token = 0 }, 0)
                    if (et == null) {
                        val text = clipboardManager.primaryClip
                            ?.takeIf { it.itemCount > 0 }
                            ?.getItemAt(0)
                            ?.coerceToText(context)
                        if (text != null && ic.commitText(text, 1)) {
                            return true
                        }
                    } else if (ic.performContextMenuAction(android.R.id.paste)) {
                        return true
                    }
                    Timber.w("editorShortcut paste fail")
                }
                false
            }
        }
    }

    override fun openSettings() {
        launchSettings()
    }

    override fun hideKeyboard() {
        hideSelf()
    }

    override fun formattedNow(): String = customFormatDateTime("yyyy-MM-dd HH:mm")

    private fun clearTextSelection(ic: InputConnection) {
        val et = ic.getExtractedText(ExtractedTextRequest().apply { token = 0 }, 0)
        if (et != null && et.selectionStart != et.selectionEnd) {
            ic.setSelection(et.selectionEnd, et.selectionEnd)
        }
    }
}
