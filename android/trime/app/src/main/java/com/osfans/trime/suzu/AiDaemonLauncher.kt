/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu

import com.osfans.trime.util.appContext
import com.osfans.trime.R
import android.content.Context
import android.content.pm.PackageManager
import android.os.Handler
import android.os.Looper
import android.util.Log
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.suzu.ai.AiBackend
import com.osfans.trime.suzu.ai.AiBackends
import com.osfans.trime.suzu.ai.AppAiConnection
import rikka.shizuku.Shizuku
import java.io.File
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.MainScope
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.launch

/**
 * 通过 Shizuku 在手机上直接拉起 AI 重排守护进程 suzud（不依赖电脑）。
 * 二进制随 APK 打包为 libsuzud.so；这里以 shell 身份把它复制到 /data/local/tmp/suzu_ai/ 再启动。
 * 模型只用 Suzu：Trime 用户目录里的 suzu.gguf 与 suzu.vocab.txt，每次启动复制到 /data/local/tmp/suzu_ai/；缺任一文件就不启动（不再回退 Qwen）。
 */
object AiDaemonLauncher {
    enum class Availability { SHIZUKU_NOT_RUNNING, NEEDS_PERMISSION, READY }

    sealed class Result {
        data object Started : Result()
        data object AlreadyRunning : Result()
        data class Failed(val reason: String) : Result()
    }

    private const val REQUEST_CODE = 7301
    private const val STUDENT_MODEL = "suzu.gguf"          // 放在 Trime 用户目录里即启用 Suzu 学生模型（需配套词表）
    private const val STUDENT_VOCAB = "suzu.vocab.txt"
    private val main = Handler(Looper.getMainLooper())
    private val scope = MainScope()
    private val shell = BoundedCalls("SuzuShell", workers = 1)
    private val checks = BoundedCalls("SuzuShizukuCheck")

    internal suspend fun readyWithin(timeoutMs: Long = 1500): Boolean =
        checks.run(timeoutMs) { availability() }?.getOrNull() == Availability.READY

    @Volatile
    var lastAttemptMs = 0L
        private set

    @Volatile
    var lastResult: String = "尚未启动"
        private set

    private const val TAG = "SuzuAi"

    // 从 2.x 升级：旧守护进程叫 rimellmd，目录是 /data/local/tmp/rimellm。pidof 接受多个名字，新旧一起查、一起停
    private const val DAEMON_NAMES = "suzud rimellmd"

    // 旧进程确认不在了才删：只删本应用放进去的文件，目录空了才移除。整段写成一行，不影响脚本的 trimIndent
    private val removeLegacyDir =
        "pidof rimellmd >/dev/null 2>&1 || { L=/data/local/tmp/rimellm; " +
            listOf(
                "rimellmd", "rimellmd.new", "suzu.gguf", "suzu.gguf.new", "suzu.vocab.txt", "suzu.vocab.txt.new",
                "model.gguf", "args", "daemon.log", "daemon.log.1", "rime_llm_log.txt", "rime_llm_log.txt.old",
            ).joinToString(" ", "rm -f ") { "\$L/$it" } +
            "; rmdir \$L 2>/dev/null || true; }"

    @Volatile
    private var checked = false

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

    private fun shellScript(libDir: String, rimeDir: String, onlyIfRunning: Boolean = false): String =
        """
        D=/data/local/tmp/suzu_ai
        mkdir -p ${'$'}D || exit 11
        # --repack：CPU 权重重排。手机离线回放 5671 条选词，首位只变 3 条，打分快约 45%，常驻内存多约 41 MiB
        ARGS="--model ${'$'}D/suzu.gguf --student-vocab ${'$'}D/suzu.vocab.txt --n-seq-max 17 --gen-beam 10 --repack"
        TAIL="--rime-dir $rimeDir --log-dir ${'$'}D --port 17920 --idle-sec 0"
        ${if (onlyIfRunning) "pidof $DAEMON_NAMES >/dev/null 2>&1 || { echo NOT_RUNNING; exit 0; }" else ""}
        if pidof $DAEMON_NAMES >/dev/null 2>&1; then
          ! pidof rimellmd >/dev/null 2>&1 && cmp -s "$libDir/libsuzud.so" ${'$'}D/suzud && cmp -s "$rimeDir/$STUDENT_MODEL" ${'$'}D/suzu.gguf &&
            cmp -s "$rimeDir/$STUDENT_VOCAB" ${'$'}D/suzu.vocab.txt &&
            [ "${'$'}(cat ${'$'}D/args 2>/dev/null)" = "${'$'}ARGS ${'$'}TAIL" ] && { echo RUNNING; exit 0; }
          # 程序、模型或启动参数与这次的不同（APK 升级、换了模型、改了参数，或早先用 adb 推的）：
          # 停掉所有守护进程（监督进程和工作进程，包括父进程已不在的），确认都退出了再换上新的
          kill ${'$'}(pidof $DAEMON_NAMES) 2>/dev/null
          i=0; while pidof $DAEMON_NAMES >/dev/null 2>&1 && [ ${'$'}i -lt 50 ]; do sleep 0.1; i=${'$'}((i+1)); done
          # 5 秒还没退出（卡死、不响应 SIGTERM）：强制结束
          pidof $DAEMON_NAMES >/dev/null 2>&1 && { kill -9 ${'$'}(pidof $DAEMON_NAMES) 2>/dev/null; sleep 0.5; }
          pidof $DAEMON_NAMES >/dev/null 2>&1 && { echo KILL_FAIL; exit 16; }
          echo REPLACED
        fi
        $removeLegacyDir
        cp "$libDir/libsuzud.so" ${'$'}D/suzud.new && chmod 755 ${'$'}D/suzud.new && mv -f ${'$'}D/suzud.new ${'$'}D/suzud || { echo COPY_FAIL; exit 12; }
        [ -f "$rimeDir/$STUDENT_MODEL" ] && [ -f "$rimeDir/$STUDENT_VOCAB" ] || { echo NO_MODEL; exit 13; }
        # 先复制成临时文件再改名，复制到一半失败也不会留下半截的模型
        cp "$rimeDir/$STUDENT_MODEL" ${'$'}D/suzu.gguf.new && cp "$rimeDir/$STUDENT_VOCAB" ${'$'}D/suzu.vocab.txt.new &&
          mv -f ${'$'}D/suzu.gguf.new ${'$'}D/suzu.gguf && mv -f ${'$'}D/suzu.vocab.txt.new ${'$'}D/suzu.vocab.txt ||
          { rm -f ${'$'}D/suzu.gguf.new ${'$'}D/suzu.vocab.txt.new; echo MODEL_COPY_FAIL; exit 14; }
        cd ${'$'}D
        echo "${'$'}ARGS ${'$'}TAIL" > ${'$'}D/args
        ( setsid nohup ./suzud --supervise ${'$'}ARGS --rime-dir "$rimeDir" --log-dir ${'$'}D \
            --port 17920 --idle-sec 0 >> ${'$'}D/daemon.log 2>&1 < /dev/null & ) > /dev/null 2>&1 < /dev/null
        sleep 1
        pidof suzud >/dev/null 2>&1 && echo STARTED || { echo START_FAIL; exit 15; }
        """.trimIndent()

    /**
     * 删除模型后调用：经 Shizuku 停掉 AI 服务，删掉复制到 /data/local/tmp/suzu_ai 的程序、模型、词表和参数记录。
     * 只删这几个文件，同目录里的其他文件不动。Shizuku 不可用时什么都不做（下次启动时会按缺模型处理）
     */
    fun stopAndRemoveCopies(context: Context) {
        main.post {
            if (AiBackends.current(context).isAppService) {
                AppAiConnection.unbind()
                val dir = File(context.noBackupFilesDir, "suzu_ai")
                File(dir, STUDENT_MODEL).delete()
                File(dir, STUDENT_VOCAB).delete()
            }
        }
        scope.launch {
            if (!readyWithin()) return@launch
            runCatching {
                val script =
                    """
                    D=/data/local/tmp/suzu_ai
                    kill ${'$'}(pidof $DAEMON_NAMES) 2>/dev/null
                    i=0; while pidof $DAEMON_NAMES >/dev/null 2>&1 && [ ${'$'}i -lt 50 ]; do sleep 0.1; i=${'$'}((i+1)); done
                    pidof $DAEMON_NAMES >/dev/null 2>&1 && { kill -9 ${'$'}(pidof $DAEMON_NAMES) 2>/dev/null; sleep 0.5; }
                    pidof $DAEMON_NAMES >/dev/null 2>&1 && exit 16
                    $removeLegacyDir
                    rm -f ${'$'}D/suzud ${'$'}D/suzu.gguf ${'$'}D/suzu.vocab.txt ${'$'}D/args
                    """.trimIndent()
                check(runShell(script).third == 0)
                Log.i(TAG, "已停止 AI 服务并删除模型副本")
            }.onFailure { Log.w(TAG, "删除 AI 服务的模型副本失败：${it.message}") }
        }
    }

    /** 模型更新后重载当前运行的后端。 */
    fun reloadIfRunning(context: Context) {
        scope.launch {
            val backend = AiBackends.current(context)
            if (backend.isAppService) {
                if (AppAiConnection.isBound()) AiBackends.switchTo(context, backend) {}
            } else if (readyWithin()) {
                startShell(context, onlyIfRunning = true)
            }
        }
    }

    private val stopScript =
        """
        pidof $DAEMON_NAMES >/dev/null 2>&1 || { $removeLegacyDir; echo NOT_RUNNING; exit 0; }
        kill ${'$'}(pidof $DAEMON_NAMES) 2>/dev/null
        i=0; while pidof $DAEMON_NAMES >/dev/null 2>&1 && [ ${'$'}i -lt 50 ]; do sleep 0.1; i=${'$'}((i+1)); done
        pidof $DAEMON_NAMES >/dev/null 2>&1 && { echo KILL_FAIL; exit 16; }
        $removeLegacyDir
        echo STOPPED
        """.trimIndent()

    /** 以 shell 身份跑一段脚本，返回（标准输出，标准错误，退出码） */
    private suspend fun runShell(script: String, timeoutMs: Long = 10_000): Triple<String, String, Int> =
        shell.run(timeoutMs) { track -> execute(script, track) }?.getOrThrow()
            ?: throw java.util.concurrent.TimeoutException(appContext.getString(R.string.suzu_shell_timeout))

    private fun execute(script: String, track: (Process) -> Unit): Triple<String, String, Int> {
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
        val out = proc.inputStream.bufferedReader().use { it.readText().trim() }
        val err = proc.errorStream.bufferedReader().use { it.readText().trim() }
        return Triple(out, err, proc.waitFor())
    }

    /**
     * 经 Shizuku 停掉守护进程（切换到应用内推理服务时用；监督进程收到 SIGTERM 会连同工作进程一起退出）。
     * 没在跑算成功。结果回到主线程。
     */
    suspend fun stop(): Result {
        val result =
            try {
                val (out, err, code) = runShell(stopScript)
                when {
                    out.contains("STOPPED") || out.contains("NOT_RUNNING") -> Result.Started
                    out.contains("KILL_FAIL") -> Result.Failed(appContext.getString(R.string.suzu_shizuku_stop_stuck))
                    else -> Result.Failed(appContext.getString(R.string.suzu_shizuku_stop_failed, code, (out + " " + err).trim().take(120)))
                }
            } catch (e: CancellationException) {
                throw e
            } catch (e: java.util.concurrent.TimeoutException) {
                Result.Failed(appContext.getString(R.string.suzu_shell_timeout))
            } catch (e: Throwable) {
                Result.Failed("${e.javaClass.simpleName}: ${e.message?.take(100)}")
            }
        Log.i(TAG, "停止守护进程：$result")
        return result
    }

    /** 在后台线程里经 Shizuku 以 shell 身份启动守护进程，结果回到主线程。 */
    fun start(context: Context, onResult: (Result) -> Unit) {
        if (AiBackends.locked || AiBackends.switching || AiBackends.current(context) != AiBackend.SHIZUKU) {
            onResult(Result.Failed(context.getString(R.string.suzu_shizuku_not_in_use)))
            return
        }
        scope.launch(start = CoroutineStart.UNDISPATCHED) { onResult(startShell(context)) }
    }

    suspend fun startShell(context: Context, onlyIfRunning: Boolean = false): Result {
        lastAttemptMs = System.currentTimeMillis()
        var replaced = false
        val result =
            try {
                val libDir = context.applicationInfo.nativeLibraryDir
                val rimeDir = DataManager.userDataDir.absolutePath
                if (!File(libDir, "libsuzud.so").exists()) {
                    Result.Failed(context.getString(R.string.suzu_apk_missing_ai))
                } else {
                    val (out, err, code) = runShell(shellScript(libDir, rimeDir, onlyIfRunning), 30_000)
                    if (out.contains("NOT_RUNNING")) return Result.AlreadyRunning
                    replaced = out.contains("REPLACED")
                    when {
                        out.contains("RUNNING") -> Result.AlreadyRunning
                        out.contains("STARTED") -> Result.Started
                        out.contains("KILL_FAIL") ->
                            Result.Failed(context.getString(R.string.suzu_old_ai_stuck))
                        out.contains("NO_MODEL") ->
                            Result.Failed(context.getString(R.string.suzu_model_incomplete))
                        else -> Result.Failed(context.getString(R.string.suzu_ai_start_failed_code, code, (out + " " + err).trim().take(120)))
                    }
                }
            } catch (e: CancellationException) {
                throw e
            } catch (e: java.util.concurrent.TimeoutException) {
                Result.Failed(appContext.getString(R.string.suzu_shell_timeout))
            } catch (e: Throwable) {
                Result.Failed("${e.javaClass.simpleName}: ${e.message?.take(100)}")
            }
        lastResult =
            when (result) {
                Result.Started -> if (replaced) "已换成安装包里的版本并启动" else "已启动"
                Result.AlreadyRunning -> "已在运行"
                is Result.Failed -> "启动失败：${result.reason}"
            }
        if (result is Result.Failed) Log.w(TAG, lastResult) else Log.i(TAG, lastResult)
        return result
    }

    /**
     * 本进程第一次显示键盘时要静默启动一次（返回 true 仅一次）：守护进程是旧版本就换掉，没在跑就拉起，
     * 已是安装包里的版本则什么都不做。APK 升级后输入法进程会重启，正好走到这里。
     */
    fun takeFirstCheck(context: Context): Boolean {
        if (AiBackends.current(context) != AiBackend.SHIZUKU) return false   // 选了应用内推理服务：不经 Shizuku 拉起
        if (checked || availability() != Availability.READY) return false
        checked = true
        Log.i(TAG, "首次检查守护进程版本")
        return true
    }

    /** 记一条日志（logcat 标签 SuzuAi），给启动器以外的调用方用，例如 Shizuku 未就绪时的点击 */
    fun log(msg: String) = Log.w(TAG, msg)

    fun info(msg: String) = Log.i(TAG, msg)
}
