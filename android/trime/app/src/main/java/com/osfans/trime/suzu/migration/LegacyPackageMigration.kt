package com.osfans.trime.suzu.migration

import com.osfans.trime.suzu.AiDaemonLauncher
import com.osfans.trime.suzu.dict.ProgressDialog
import android.content.Context
import androidx.activity.ComponentActivity
import androidx.activity.result.contract.ActivityResultContracts
import androidx.core.content.edit
import androidx.lifecycle.lifecycleScope
import androidx.preference.PreferenceManager
import com.google.android.material.button.MaterialButton
import com.osfans.trime.R
import com.osfans.trime.core.RimeMaintenanceMutex
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.settingsSheet
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import timber.log.Timber

internal class LegacyPackageMigration(
    private val activity: ComponentActivity,
    private val onMigrated: () -> Unit = {},
) {
    private var replaceExisting = false

    private val prefs get() = PreferenceManager.getDefaultSharedPreferences(activity)

    // 选文件期间系统可能回收并重建界面，用户选的“覆盖”要存下来，否则回来后会悄悄变成不覆盖
    private val backupPicker = activity.registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        replaceExisting = prefs.getBoolean(PICKER_REPLACE, replaceExisting)
        prefs.edit { remove(PICKER_REPLACE) }
        if (uri == null) show(replaceExisting) else migrate { LegacyRimeFiles.fromZip(activity, uri, replaceExisting) }
    }

    companion object {
        private const val COMPLETE = "suzu_legacy_package_migration_handled"
        private const val PICKER_REPLACE = "suzu_legacy_package_migration_picker_replace"
        private val migrationLock = Mutex()

        fun shouldOffer(context: Context): Boolean =
            !PreferenceManager.getDefaultSharedPreferences(context).getBoolean(COMPLETE, false) &&
                hasLegacyPackage(context)

        @Suppress("DEPRECATION")
        fun hasLegacyPackage(context: Context): Boolean =
            context.packageName == SUZU_PACKAGE &&
                runCatching { context.packageManager.getApplicationInfo(LEGACY_SUZU_PACKAGE, 0) }.isSuccess
    }

    fun show(replaceExisting: Boolean = false) {
        this.replaceExisting = replaceExisting
        val availability = AiDaemonLauncher.availability()
        if (availability == AiDaemonLauncher.Availability.SHIZUKU_NOT_RUNNING) {
            showHelp(R.string.legacy_migration_shizuku_stopped)
            return
        }
        val needsPermission = availability == AiDaemonLauncher.Availability.NEEDS_PERMISSION
        val guide = zipImportButton()
        activity.settingsSheet(
            icon = "archive_outline",
            title = activity.getString(R.string.legacy_migration_title),
            message = activity.getString(if (needsPermission) R.string.legacy_migration_permission else R.string.legacy_migration_message),
            body = guide,
            confirm = SheetButton(activity.getString(if (needsPermission) R.string.grant_permission else R.string.legacy_migration_start)) {
                start()
            },
            extra = SheetButton(activity.getString(R.string.legacy_migration_skip), ::finish),
            cancelable = false,
        ).apply {
            guide.setOnClickListener {
                dismiss()
                openZipPicker()
            }
            show()
        }
    }

    private fun start() {
        when (AiDaemonLauncher.availability()) {
            AiDaemonLauncher.Availability.READY -> migrate { LegacyRimeFiles.fromShizuku(activity, replaceExisting) }
            AiDaemonLauncher.Availability.NEEDS_PERMISSION -> AiDaemonLauncher.requestPermission(
                onDenied = { if (!activity.isFinishing && !activity.isDestroyed) showHelp(R.string.legacy_migration_permission) },
            ) {
                if (!activity.isFinishing && !activity.isDestroyed) show(replaceExisting)
            }
            AiDaemonLauncher.Availability.SHIZUKU_NOT_RUNNING -> showHelp(R.string.legacy_migration_shizuku_stopped)
        }
    }

    private fun migrate(copyFiles: () -> Int) {
        activity.lifecycleScope.launch {
            val progress = ProgressDialog(activity, activity.getString(R.string.legacy_migration_title))
            val result = try {
                withContext(Dispatchers.IO) {
                    // 和部署、同步用户数据互斥，免得迁移中途有部署在读写用户目录
                    RimeMaintenanceMutex.withLock { migrationLock.withLock {
                        val files = copyFiles()
                        val settings = activity.importLegacySettings(replace = replaceExisting)
                        settings to files
                    } }
                }
            } catch (error: Exception) {
                if (error is CancellationException) throw error
                Timber.w(error, "Legacy migration incomplete")
                null
            } finally {
                progress.dismiss()
            }
            val (settings, files) = result ?: return@launch showHelp(R.string.legacy_migration_failed)
            PreferenceManager.getDefaultSharedPreferences(activity).edit { putBoolean(COMPLETE, true) }
            if (replaceExisting && files > 0) onMigrated()
            val summary = activity.getString(
                if (settings) R.string.legacy_migration_done else R.string.legacy_migration_done_files,
                files,
            )
            activity.settingsSheet(
                icon = "archive_outline",
                title = activity.getString(R.string.legacy_migration_title),
                message = summary,
                confirm = SheetButton(activity.getString(R.string.done)) { activity.recreate() },
                cancelable = false,
            ).show()
        }
    }

    private fun zipImportButton() =
        MaterialButton(activity, null, androidx.appcompat.R.attr.borderlessButtonStyle).apply {
            setText(R.string.legacy_migration_manual)
        }

    private fun openZipPicker() {
        prefs.edit { putBoolean(PICKER_REPLACE, replaceExisting) }
        backupPicker.launch(arrayOf("application/zip", "application/x-zip-compressed"))
    }

    private fun showHelp(message: Int) {
        val guide = zipImportButton()
        activity.settingsSheet(
            icon = "information_outline",
            title = activity.getString(R.string.legacy_migration_title),
            message = activity.getString(message),
            body = guide,
            confirm = SheetButton(activity.getString(R.string.legacy_migration_retry)) { show(replaceExisting) },
            extra = SheetButton(activity.getString(R.string.legacy_migration_skip), ::finish),
            cancelable = false,
        ).apply {
            guide.setOnClickListener {
                dismiss()
                openZipPicker()
            }
            show()
        }
    }

    private fun finish() {
        PreferenceManager.getDefaultSharedPreferences(activity).edit { putBoolean(COMPLETE, true) }
        activity.recreate()
    }
}
