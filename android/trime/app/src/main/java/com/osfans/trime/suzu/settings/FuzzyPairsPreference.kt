// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.settings

import android.content.Context
import android.widget.CheckBox
import android.widget.TextView
import androidx.preference.Preference
import androidx.preference.PreferenceViewHolder
import com.osfans.trime.R
import com.osfans.trime.suzu.settings.FuzzyDeployQueue.State
import com.osfans.trime.suzu.settings.RankSettings.Field
import com.osfans.trime.util.toast

/** 声母组合独立于 AI 开关，无模型时也可使用。 */
internal class FuzzyPairsPreference(context: Context) : Preference(context) {
    private var state = SettingsDeploy.fuzzy.state.value

    init {
        layoutResource = R.layout.preference_fuzzy_pairs
        isSelectable = false
        isPersistent = false
    }

    fun showState(next: State) {
        if (state == next) return
        state = next
        notifyChanged()
    }

    override fun onBindViewHolder(holder: PreferenceViewHolder) {
        super.onBindViewHolder(holder)
        val values = RankSettings.load()
        fun bind(id: Int, field: Field) {
            val box = holder.findViewById(id) as CheckBox
            box.text = RankSettings.pairs.getValue(field)
            box.isChecked = RankSettings.value(field, values) == 1.0
            box.setOnClickListener {
                val change = field to if (box.isChecked) 1.0 else 0.0
                runCatching { RankSettings.saveFuzzy(mapOf(change)) }
                    .onSuccess { SettingsDeploy.fuzzy.request() }
                    .onFailure {
                        box.isChecked = !box.isChecked
                        context.toast(context.getString(R.string.suzu_save_failed, it.message))
                    }
            }
        }
        bind(R.id.fuzzy_nl, Field.NL)
        bind(R.id.fuzzy_rl, Field.RL)
        bind(R.id.fuzzy_fh, Field.FH)

        val note = holder.findViewById(R.id.fuzzy_note) as TextView
        note.setText(
            when (state) {
                State.Idle -> R.string.suzu_fuzzy_deploy
                State.Pending -> R.string.suzu_fuzzy_pending
                State.Deploying -> R.string.suzu_fuzzy_deploying
                State.Failed -> R.string.suzu_fuzzy_retry
            },
        )
        note.setOnClickListener { SettingsDeploy.fuzzy.request() }
        note.isClickable = state == State.Failed
        note.isFocusable = note.isClickable
    }
}
