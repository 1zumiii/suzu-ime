/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import android.content.Context
import androidx.preference.Preference
import com.osfans.trime.R
import com.osfans.trime.suzu.voice.VoiceModels
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.mdiIcon
import com.osfans.trime.ui.common.settingsSheet

/** “模型”页里的语音模型：点按下载、取消或删除，说明写当前状态 */
internal class VoiceModelPreference(context: Context) : Preference(context) {
    init {
        isPersistent = false
        title = context.getString(R.string.suzu_voice_title)
        mdiIcon("microphone_outline")
        setOnPreferenceClickListener {
            when (VoiceModels.state.value) {
                is VoiceModels.State.Downloading -> VoiceModels.cancelDownload()
                VoiceModels.State.Ready -> confirmDelete()
                else -> VoiceModels.download()
            }
            true
        }
        render()
    }

    fun render() {
        summary = when (val state = VoiceModels.state.value) {
            is VoiceModels.State.Downloading -> context.getString(R.string.suzu_voice_downloading, state.percent)
            VoiceModels.State.Ready -> context.getString(R.string.suzu_voice_ready, VoiceModels.usedMb())
            VoiceModels.State.Missing -> context.getString(R.string.suzu_voice_missing, VoiceModels.downloadMb())
            is VoiceModels.State.Failed -> context.getString(R.string.suzu_voice_failed)
        }
    }

    private fun confirmDelete() {
        context.settingsSheet(
            icon = "delete_outline",
            title = context.getString(R.string.suzu_voice_delete_title),
            message = context.getString(R.string.suzu_voice_delete_message),
            cancel = context.getString(android.R.string.cancel),
            destructive = true,
            confirm = SheetButton(context.getString(R.string.suzu_delete)) {
                VoiceModels.delete()
                render()
            },
        ).show()
    }
}
