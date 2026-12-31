/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu

import android.content.pm.PackageManager
import android.os.Handler
import android.os.Looper
import android.util.Log
import kotlinx.coroutines.CancellationException
import rikka.shizuku.Shizuku

/**
 * Shizuku 的授权状态。只用来读宿主应用的深浅色（[HostAppearance]）、迁移旧包名的数据，
 * 以及停掉旧版留下的守护进程；AI 推理不经过它
 */
object ShizukuAccess {
    enum class Availability { SHIZUKU_NOT_RUNNING, NEEDS_PERMISSION, READY }

    private const val REQUEST_CODE = 7301
    private const val TAG = "SuzuAi"
    private val main = Handler(Looper.getMainLooper())
    private val shell = BoundedCalls("SuzuShell", workers = 1)
    private val checks = BoundedCalls("SuzuShizukuCheck")

    internal suspend fun readyWithin(timeoutMs: Long = 1500): Boolean =
        checks.run(timeoutMs) { availability() }?.getOrNull() == Availability.READY

    fun availability(): Availability =
        try {
            when {
                !Shizuku.pingBinder() -> Availability.SHIZUKU_NOT_RUNNING
                Shizuku.checkSelfPermission() == PackageManager.PERMISSION_GRANTED -> Availability.READY
                else -> Availability.NEEDS_PERMISSION
            }
        } catch (e: Throwable) {
            Availability.SHIZUKU_NOT_RUNNING
        }

    /** 弹出 Shizuku 的授权请求；授权后回调 [onGranted]。 */
    fun requestPermission(onDenied: () -> Unit = {}, onGranted: () -> Unit) {
        val listener =
            object : Shizuku.OnRequestPermissionResultListener {
                override fun onRequestPermissionResult(requestCode: Int, grantResult: Int) {
                    if (requestCode != REQUEST_CODE) return
                    Shizuku.removeRequestPermissionResultListener(this)
                    main.post(if (grantResult == PackageManager.PERMISSION_GRANTED) onGranted else onDenied)
                }
            }
        Shizuku.addRequestPermissionResultListener(listener)
        try {
            Shizuku.requestPermission(REQUEST_CODE)
        } catch (e: Throwable) {
            Shizuku.removeRequestPermissionResultListener(listener)
            main.post(onDenied)
        }
    }

    // 3.6.0 及以前可以经 Shizuku 启动守护进程（2.x 时叫 rimellmd）。程序和模型复制在 /data/local/tmp 下，
    // 停掉之后一并删除：只删本应用放进去的文件，目录空了才移除
    private const val DAEMON_NAMES = "suzud rimellmd"
    private val stopScript =
        """
        kill ${'$'}(pidof $DAEMON_NAMES) 2>/dev/null
        i=0; while pidof $DAEMON_NAMES >/dev/null 2>&1 && [ ${'$'}i -lt 50 ]; do sleep 0.1; i=${'$'}((i+1)); done
        pidof $DAEMON_NAMES >/dev/null 2>&1 && { kill -9 ${'$'}(pidof $DAEMON_NAMES) 2>/dev/null; sleep 0.5; }
        pidof $DAEMON_NAMES >/dev/null 2>&1 && exit 16
        for D in /data/local/tmp/suzu_ai /data/local/tmp/rimellm; do
          for F in suzud suzud.new rimellmd rimellmd.new suzu.gguf suzu.gguf.new suzu.vocab.txt suzu.vocab.txt.new model.gguf \
                   args daemon.log daemon.log.1 suzu_ai_log.txt suzu_ai_log.txt.old rime_llm_log.txt rime_llm_log.txt.old; do
            rm -f ${'$'}D/${'$'}F
          done
          rmdir ${'$'}D 2>/dev/null
        done
        exit 0
        """.trimIndent()

    /** 停掉旧版经 Shizuku 启动的守护进程，并删掉它的程序与模型副本。须先确认 Shizuku 可用 */
    internal suspend fun stopLegacyDaemon(): Boolean {
        val ok =
            try {
                shell.run(10_000) { track -> execute(stopScript, track) }?.getOrThrow() == 0
            } catch (e: CancellationException) {
                throw e
            } catch (e: Throwable) {
                Log.w(TAG, "停止旧守护进程失败：${e.javaClass.simpleName}")
                false
            }
        Log.i(TAG, "停止旧守护进程：$ok")
        return ok
    }

    private fun execute(script: String, track: (Process) -> Unit): Int {
        val method =
            Shizuku::class.java.getDeclaredMethod(
                "newProcess",
                Array<String>::class.java,
                Array<String>::class.java,
                String::class.java,
            )
        method.isAccessible = true
        val proc = method.invoke(null, arrayOf("sh", "-c", script), null, null) as Process
        track(proc)
        proc.inputStream.use { it.readBytes() }
        return proc.waitFor()
    }
}
