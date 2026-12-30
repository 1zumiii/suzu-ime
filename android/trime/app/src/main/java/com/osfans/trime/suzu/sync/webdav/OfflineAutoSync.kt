/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync.webdav

import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.job.JobInfo
import android.app.job.JobParameters
import android.app.job.JobScheduler
import android.app.job.JobService
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.os.Build
import android.os.PowerManager
import android.os.SystemClock
import androidx.annotation.RequiresApi
import androidx.core.app.NotificationCompat
import com.osfans.trime.R
import com.osfans.trime.ui.main.MainActivity
import com.osfans.trime.ui.main.NavigationRoute
import timber.log.Timber
import java.util.concurrent.Executors
import kotlin.concurrent.thread

/**
 * 自动同步的时机（ime-303）：熄屏时如果有新内容，登记一个有网络才运行的系统任务，多次熄屏合并成一个。
 * 间隔、失败后的等待和当天次数见 [OfflineAuto]。亮着屏正在打字时不做。
 */
internal object OfflineAutoSync {
    private const val JOB = 30_303
    private const val CHANNEL = "suzu-webdav"
    private const val MESSAGE = 30_303

    /** 刚输入过这么久以内，算正在打字 */
    private const val TYPING_MS = 30_000L

    // 进程刚启动时不知道之前有没有没传的，当作有
    @Volatile private var dirty = true

    @Volatile private var lastCommit = 0L

    @Volatile private var running: OfflineRunner? = null

    @Volatile private var busy = false

    private val worker by lazy { Executors.newSingleThreadExecutor { r -> thread(start = false, name = "suzu-webdav") { r.run() } } }

    /** 每次上屏都会调用，只记一个标记 */
    fun onCommitted() {
        dirty = true
        lastCommit = SystemClock.elapsedRealtime()
    }

    fun onScreenOff(ctx: Context) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.M || !dirty) return
        val app = ctx.applicationContext
        worker.execute { schedule(app) }
    }

    @RequiresApi(Build.VERSION_CODES.M)
    private fun schedule(app: Context) {
        val files = OfflineFiles(app)
        if (busy || RemoteService.load(files) == null) return // 正在做时重新登记会把它取消
        val delay = OfflineAuto.load(files).delay(System.currentTimeMillis()) ?: return
        val job =
            JobInfo
                .Builder(JOB, ComponentName(app, OfflineJobService::class.java))
                .setRequiredNetworkType(JobInfo.NETWORK_TYPE_ANY)
                .setMinimumLatency(delay)
                .build()
        runCatching { app.getSystemService(JobScheduler::class.java).schedule(job) }.onFailure { Timber.w(it, "sync: cannot schedule") }
    }

    /** 停用或关掉自动同步后，登记过的也不再运行 */
    fun cancel(ctx: Context) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.M) return
        ctx.applicationContext.getSystemService(JobScheduler::class.java)?.cancel(JOB)
    }

    /** 在后台线程上做一次。返回后任务就结束 */
    @RequiresApi(Build.VERSION_CODES.M)
    fun run(ctx: Context) {
        val app = ctx.applicationContext
        val power = app.getSystemService(PowerManager::class.java)
        if (power.isInteractive && SystemClock.elapsedRealtime() - lastCommit < TYPING_MS) return // 下次熄屏再登记
        val actions = SuzuOffline.actions(app) ?: return
        busy = true
        dirty = false
        val result =
            try {
                actions.background { running = it }
            } catch (e: Exception) {
                Timber.w(e, "sync: background sync failed")
                OfflineActions.Background.FAILED
            } finally {
                running = null
                busy = false
            }
        if (result != OfflineActions.Background.DONE) dirty = true
        when (result) {
            OfflineActions.Background.FAILED -> schedule(app)
            OfflineActions.Background.NEEDS_USER -> notifyUser(app, OfflineAuto.load(OfflineFiles(app)).failure)
            else -> Unit
        }
        SuzuOffline.refresh(app)
    }

    /** 系统要停下任务，例如断网了 */
    fun stop() {
        running?.cancel()
    }

    /** 要用户处理时才通知。之后不再自动同步，所以同一个问题只会通知一次 */
    private fun notifyUser(
        app: Context,
        failure: String,
    ) {
        val manager = app.getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            manager.createNotificationChannel(
                NotificationChannel(CHANNEL, app.getString(R.string.suzu_webdav), NotificationManager.IMPORTANCE_DEFAULT),
            )
        }
        val text = if (failure == "moved") app.getString(R.string.suzu_webdav_moved_detail) else OfflineText(app).reason(failure)
        val open =
            PendingIntent.getActivity(
                app,
                MESSAGE,
                Intent(app, MainActivity::class.java)
                    .setAction(Intent.ACTION_RUN)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TOP)
                    .putExtra(MainActivity.EXTRA_SETTINGS_ROUTE, NavigationRoute.Sync),
                PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE,
            )
        runCatching {
            manager.notify(
                MESSAGE,
                NotificationCompat
                    .Builder(app, CHANNEL)
                    .setSmallIcon(R.drawable.ic_baseline_warning_24)
                    .setContentTitle(app.getString(R.string.suzu_webdav_stopped))
                    .setContentText(text)
                    .setContentIntent(open)
                    .setAutoCancel(true)
                    .build(),
            )
        }
    }
}

/** 由系统在有网络时启动 */
class OfflineJobService : JobService() {
    override fun onStartJob(params: JobParameters): Boolean {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.M) return false
        thread(name = "suzu-webdav-job") {
            OfflineAutoSync.run(this)
            jobFinished(params, false)
        }
        return true
    }

    override fun onStopJob(params: JobParameters): Boolean {
        OfflineAutoSync.stop()
        return true
    }
}
