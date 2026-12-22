/*
 * SPDX-FileCopyrightText: 2015 - 2025 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ui.main.settings

import com.osfans.trime.R
import android.content.ComponentName
import android.content.Context
import android.content.pm.PackageManager
import android.os.Bundle
import androidx.annotation.Keep
import androidx.fragment.app.activityViewModels
import androidx.lifecycle.lifecycleScope
import androidx.preference.Preference
import androidx.preference.PreferenceScreen
import androidx.preference.SwitchPreferenceCompat
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.prefs.PreferenceDelegate
import com.osfans.trime.data.prefs.PreferenceDelegateFragment
import com.osfans.trime.suzu.settings.SettingsDeploy
import com.osfans.trime.suzu.SuzuFeatures
import com.osfans.trime.ui.main.MainViewModel
import com.osfans.trime.util.addCategory
import com.osfans.trime.util.toast
import kotlinx.coroutines.launch

class AdvancedSettingsFragment : PreferenceDelegateFragment(AppPrefs.defaultInstance().advanced) {

    private val showAppIcon = AppPrefs.defaultInstance().advanced.showAppIcon

    @Keep
    private val onShowAppIconChange = PreferenceDelegate.OnChangeListener<Boolean> { _, v ->
        showAppIcon(requireContext(), v)
    }

    private val viewModel: MainViewModel by activityViewModels()

    private val maintenanceControls = mutableListOf<Preference>()

    // 诊断记录：用户目录里的 .enabled 文件。原生管线在部署时读取，所以改完重新部署一次。
    // 部署期间这几个开关都不可用（离开页面再回来也一样），部署结束或超时后恢复，见 SettingsDeploy
    override fun onPreferenceUiCreated(screen: PreferenceScreen) {
        // 界面模式由“外观与键盘”管理
        screen.findPreference<androidx.preference.Preference>(AppPrefs.Advanced.UI_MODE)?.let { it.parent?.removePreference(it) }
        screen.addCategory(screen.context.getString(R.string.suzu_cat_setup)) {
            addPreference(
                androidx.preference.Preference(context).apply {
                    isIconSpaceReserved = false
                    title = context.getString(R.string.suzu_reopen_setup)
                    summary = context.getString(R.string.suzu_reopen_setup_summary)
                    setOnPreferenceClickListener {
                        context.startActivity(android.content.Intent(context, com.osfans.trime.ui.setup.SetupActivity::class.java))
                        true
                    }
                },
            )
        }
        maintenanceControls.clear()
        screen.addCategory(screen.context.getString(R.string.suzu_maintenance)) {
            addPreference(
                Preference(context).also(maintenanceControls::add).apply {
                    isIconSpaceReserved = false
                    setTitle(R.string.suzu_rebuild_index)
                    setSummary(R.string.suzu_rebuild_index_summary)
                    setOnPreferenceClickListener {
                        val app = context.applicationContext
                        SettingsDeploy.start(viewModel.rime, rebuildIndex = true) { ok ->
                            val msg = if (ok) R.string.suzu_rebuild_index_done else R.string.suzu_rebuild_index_failed
                            app.toast(app.getString(msg))
                        }
                        true
                    }
                },
            )
        }
        screen.addCategory(screen.context.getString(R.string.suzu_cat_diagnostics)) {
            for (d in SuzuFeatures.Diag.entries) {
                addPreference(
                    SwitchPreferenceCompat(context).also(maintenanceControls::add).apply {
                        isPersistent = false
                        isIconSpaceReserved = false
                        title = d.title
                        summary = context.getString(R.string.suzu_diag_local_only, d.summary)
                        isChecked = SuzuFeatures.isOn(d)
                        isEnabled = !SettingsDeploy.running.value
                        setOnPreferenceChangeListener { _, v ->
                            if (SettingsDeploy.running.value) return@setOnPreferenceChangeListener false
                            if (!SuzuFeatures.set(d, v as Boolean)) {
                                context.toast(context.getString(R.string.suzu_diag_toggle_failed, d.title))
                                return@setOnPreferenceChangeListener false
                            }
                            val app = context.applicationContext
                            SettingsDeploy.start(viewModel.rime) { ok ->
                                if (!ok) app.toast(app.getString(R.string.suzu_redeploy_failed))
                            }
                            true
                        }
                    },
                )
            }
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        lifecycleScope.launch {
            SettingsDeploy.running.collect { busy -> maintenanceControls.forEach { it.isEnabled = !busy } }
        }
        showAppIcon.registerOnChangeListener(onShowAppIconChange)
    }

    override fun onDestroy() {
        showAppIcon.unregisterOnChangeListener(onShowAppIconChange)
        super.onDestroy()
    }

    companion object {
        private const val SETTINGS_ACTIVITY_NAME = "com.osfans.trime.MainLauncherAlias"

        fun showAppIcon(context: Context, enable: Boolean) {
            val state = if (enable) {
                PackageManager.COMPONENT_ENABLED_STATE_ENABLED
            } else {
                PackageManager.COMPONENT_ENABLED_STATE_DISABLED
            }
            context.packageManager.setComponentEnabledSetting(
                ComponentName(context, SETTINGS_ACTIVITY_NAME),
                state,
                PackageManager.DONT_KILL_APP,
            )
        }
    }
}
