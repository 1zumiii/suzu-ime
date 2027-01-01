/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.ai

import com.osfans.trime.R
import android.app.ActivityManager
import android.app.ApplicationExitInfo
import android.app.Service
import android.content.Context
import android.content.Intent
import android.os.Build
import android.os.IBinder
import android.os.Handler
import android.os.Looper
import android.os.Message
import android.os.Messenger
import android.os.Process
import android.os.SystemClock
import java.io.File

/**
 * 应用自己的推理服务：在独立进程 :suzu_ai 里跑与 suzud 相同的工作进程（libsuzu_ai_service.so，core/daemon/embedded.h）。
 *
 * - 输入法进程以 BIND_AUTO_CREATE 绑定它。进程被系统回收或被看门狗杀掉后，只要绑定还在，Android 会重新创建服务，
 *   不需要 Shizuku，也不需要监督进程。不在应用里 fork 子进程：Android 12 起幽灵进程会被系统清掉。
 * - 线路协议、令牌与状态文件和 suzud 相同，客户端库不区分两种方案。
 * - 本进程不跑 TrimeApplication 的初始化（见 TrimeApplication.onCreate），所以路径都由绑定的 Intent 带过来。
 * - 所有绑定都解除时结束整个进程：推理线程停不下来，留着就一直占着模型内存和端口。
 */
class AppAiService : Service() {
    private val main = Handler(Looper.getMainLooper())
    private var startupState = PREPARING
    private var startupError = ""
    private var boosted = false
    private var client: Messenger? = null
    private val endpoint = Messenger(Handler(Looper.getMainLooper()) { msg ->
        if (msg.what == SUBSCRIBE) {
            client = msg.replyTo
            notifyClient()
        }
        true
    })

    private fun notifyClient() {
        val message = Message.obtain(null, startupState, Process.myPid(), if (boosted) 1 else 0)
        message.data.putString("error", startupError)
        runCatching { client?.send(message) }
    }

    private fun publish(state: Int, error: String = "") = main.post {
        startupState = state
        startupError = error
        notifyClient()
    }

    override fun onBind(intent: Intent): IBinder {
        startOnce(intent)
        return endpoint.binder
    }

    override fun onUnbind(intent: Intent?): Boolean = false

    override fun onDestroy() {
        AiEvents.append(this, "service destroyed (unbound), exiting process")
        super.onDestroy()
        Process.killProcess(Process.myPid())
    }

    private fun startOnce(intent: Intent) {
        synchronized(lock) {
            if (started) return
            started = true
        }
        val rimeDir = intent.getStringExtra(EXTRA_RIME_DIR)
        boosted = intent.getBooleanExtra(EXTRA_BOOSTED, false)
        val pleroma = PleromaCore.decodeLoad(intent.getStringExtra(EXTRA_PLEROMA))
        val ctx = applicationContext
        Thread({
            if (boosted) runCatching { Process.setThreadPriority(Process.THREAD_PRIORITY_DISPLAY) }
                .onFailure { AiEvents.append(ctx, "thread priority: ${it.javaClass.simpleName}") }
            val restarts = bumpRestarts(ctx)
            val lastExit = lastExitReason(ctx)
            AiEvents.append(ctx, "service start pid=${Process.myPid()} restarts=$restarts boosted=$boosted last_exit=$lastExit")
            val args = buildArgs(ctx, rimeDir, restarts, lastExit, pleroma)
            if (args == null) {
                AiEvents.append(ctx, "service: model files missing or copy failed")
                publish(FAILED, ctx.getString(R.string.suzu_ai_model_missing))
                return@Thread
            }
            val code =
                try {
                    System.loadLibrary("suzu_ai_service")
                    publish(SERVING)
                    nativeRun(args)
                } catch (e: Throwable) {
                    AiEvents.append(ctx, "service: native failed ${e.javaClass.simpleName}: ${e.message?.take(100)}")
                    -1
                }
            AiEvents.append(ctx, "service: native exited with $code")
            publish(FAILED, ctx.getString(R.string.suzu_ai_service_failed, code))
        }, "suzu-ai-worker").start()
    }

    /**
     * 推理服务的启动参数，模型先复制到本应用的内部存储。缺任一文件就返回 null。
     * pleroma 不为空时（组合推理，或模型库里的单个模型）用它给的模型代替 suzu.gguf，组合时再加上模型 B 与权重
     */
    private fun buildArgs(ctx: Context, rimeDir: String?, restarts: Int, lastExit: String, pleroma: PleromaCore.Load?): Array<String>? {
        if (rimeDir.isNullOrEmpty()) return null
        val src = File(rimeDir)
        val dst = File(ctx.noBackupFilesDir, "suzu_ai").also { it.mkdirs() }
        // 模型复制到内部存储：/sdcard 是 FUSE，mmap 读模型比内部存储慢
        val fused = mutableListOf<String>()
        val model: File
        val vocab: File
        if (pleroma != null) {
            val lib = File(dst, "pleroma").also { it.mkdirs() }
            val keep = mutableSetOf<String>()
            fun copy(path: String): File? = File(path).let { f -> keep += f.name; syncCopy(f, File(lib, f.name)) }
            model = copy(pleroma.model) ?: return null
            vocab = copy(pleroma.vocab) ?: return null
            if (pleroma.fused) {
                val mb = copy(pleroma.model_b) ?: return null
                val vb = copy(pleroma.vocab_b) ?: return null
                fused += listOf(
                    "--model-b", mb.path, "--vocab-b", vb.path,
                    "--weight-a", pleroma.weight_a.toString(), "--fusion-schedule", pleroma.schedule.toString(),
                )
                // 精排复制不了就只用组合
                if (pleroma.refiner.isNotEmpty()) copy(pleroma.refiner)?.let {
                    fused += listOf("--refiner", it.path)
                    if (pleroma.refine_weight >= 0) fused += listOf("--refine-weight", pleroma.refine_weight.toString())
                }
            }
            // 换下来的模型副本不留：每个 50～100 MB。旁边的 .r8-v2 是推理核心的权重缓存，由它自己清理
            lib.listFiles()?.filter { it.isFile && it.name !in keep }?.forEach { it.delete() }
            AiEvents.append(ctx, "service: pleroma fused=${pleroma.fused} a=${model.name} b=${pleroma.model_b.substringAfterLast('/')} w=${pleroma.weight_a} refiner=${"--refiner" in fused}")
        } else {
            model = syncCopy(File(src, MODEL), File(dst, MODEL)) ?: return null
            vocab = syncCopy(File(src, VOCAB), File(dst, VOCAB)) ?: return null
            File(dst, "pleroma").deleteRecursively()
        }
        return arrayOf(
            "--model", model.path, "--student-vocab", vocab.path,
            *fused.toTypedArray(),
            "--n-seq-max", "17", "--gen-beam", "10",
            "--rime-dir", rimeDir, "--log-dir", AiEvents.dir(ctx).path,
            "--port", PortProbe.PORT.toString(), "--idle-sec", "0",
            "--restarts", restarts.toString(), "--last-exit", lastExit,
        )
    }

    private fun syncCopy(from: File, to: File): File? {
        if (!from.isFile) return null
        if (to.isFile && to.length() == from.length() && to.lastModified() == from.lastModified()) return to
        val tmp = File(to.path + ".tmp")
        return try {
            from.inputStream().use { i -> tmp.outputStream().use { o -> i.copyTo(o, 1 shl 20) } }
            if (!tmp.renameTo(to)) return null
            to.setLastModified(from.lastModified())
            to
        } catch (e: Exception) {
            tmp.delete()
            null
        }
    }

    /** 本次开机以来推理服务进程启动的次数减一（第一次启动为 0），与 suzud 的 restarts 口径相同 */
    private fun bumpRestarts(ctx: Context): Int {
        val f = File(ctx.noBackupFilesDir, "suzu_ai/restarts.txt")
        f.parentFile?.mkdirs()
        val boot = (System.currentTimeMillis() - SystemClock.elapsedRealtime()) / 60000   // 开机时刻（分钟），换了就是重启过手机
        val parts = runCatching { f.readText().trim().split(' ') }.getOrNull()
        val n = if (parts?.size == 2 && parts[0].toLongOrNull() == boot) (parts[1].toIntOrNull() ?: -1) + 1 else 0
        runCatching { f.writeText("$boot $n") }
        return n
    }

    /** 本进程上一次退出的原因（Android 11 起有 ApplicationExitInfo），如 LOW_MEMORY、SIGNALED(9)、FREEZER */
    private fun lastExitReason(ctx: Context): String {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) return "unknown"
        return try {
            val am = ctx.getSystemService(Context.ACTIVITY_SERVICE) as ActivityManager
            val me = "${ctx.packageName}$PROCESS_SUFFIX"
            val info = am.getHistoricalProcessExitReasons(ctx.packageName, 0, 16).firstOrNull { it.processName == me }
                ?: return "none"
            val ageS = (System.currentTimeMillis() - info.timestamp) / 1000
            "${reasonName(info.reason)}(${info.status}) ${info.description?.take(60) ?: ""} ${ageS}s ago".trim()
        } catch (e: Exception) {
            "unknown"
        }
    }

    private fun reasonName(r: Int): String =
        when (r) {
            ApplicationExitInfo.REASON_LOW_MEMORY -> "LOW_MEMORY"
            ApplicationExitInfo.REASON_SIGNALED -> "SIGNALED"
            ApplicationExitInfo.REASON_CRASH_NATIVE -> "CRASH_NATIVE"
            ApplicationExitInfo.REASON_CRASH -> "CRASH"
            ApplicationExitInfo.REASON_ANR -> "ANR"
            ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE -> "EXCESSIVE_RESOURCE_USAGE"
            ApplicationExitInfo.REASON_USER_REQUESTED -> "USER_REQUESTED"
            ApplicationExitInfo.REASON_USER_STOPPED -> "USER_STOPPED"
            ApplicationExitInfo.REASON_DEPENDENCY_DIED -> "DEPENDENCY_DIED"
            ApplicationExitInfo.REASON_OTHER -> "OTHER"
            ApplicationExitInfo.REASON_EXIT_SELF -> "EXIT_SELF"
            ApplicationExitInfo.REASON_PERMISSION_CHANGE -> "PERMISSION_CHANGE"
            ApplicationExitInfo.REASON_INITIALIZATION_FAILURE -> "INITIALIZATION_FAILURE"
            else -> "REASON_$r"
        }

    companion object {
        const val SUBSCRIBE = 1
        const val PREPARING = 2
        const val SERVING = 3
        const val FAILED = 4
        const val PROCESS_SUFFIX = ":suzu_ai"
        const val EXTRA_RIME_DIR = "rime_dir"
        const val EXTRA_BOOSTED = "boosted"
        const val EXTRA_PLEROMA = "pleroma"
        private const val MODEL = "suzu.gguf"
        private const val VOCAB = "suzu.vocab.txt"
        private val lock = Any()

        /** 从 2.x 升级：旧目录都叫 rimellm。日志和事件记录搬到新目录，复制的模型（每个 50～100 MB）删掉，要用时会重新复制。只由主进程调用 */
        fun removeLegacyDirs(ctx: Context) {
            for (parent in listOfNotNull(ctx.getExternalFilesDir(null), ctx.filesDir)) {
                val old = File(parent, "rimellm")
                val new = File(parent, "suzu_ai")
                old.listFiles()?.forEach { f ->
                    new.mkdirs()
                    val to = File(new, f.name)
                    // 新版先写了同名文件时，旧的换个名字留着
                    f.renameTo(if (to.exists()) File(new, "${f.name}.old") else to)
                }
                old.delete() // 没搬完就不是空的，删不掉，下次启动再来
            }
            File(ctx.noBackupFilesDir, "rimellm").deleteRecursively()
        }

        @Volatile
        private var started = false

        @JvmStatic
        private external fun nativeRun(args: Array<String>): Int
    }
}
