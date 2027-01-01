/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.voice

import android.app.Service
import android.content.Intent
import android.os.Handler
import android.os.HandlerThread
import android.os.IBinder
import android.os.Message
import android.os.Messenger
import android.os.Process
import android.system.Os
import timber.log.Timber

/**
 * 语音识别：在独立进程 :suzu_voice 里跑 libsuzu_voice_jni.so（core/voice），只由本应用绑定，用完解绑就结束进程，
 * 不占输入法进程的内存。录音在输入法进程里做（见 [VoiceInput]），一块一块发过来，边听边回，说完一句再回纠错后的。
 * 本进程不跑 TrimeApplication 的初始化，所以路径都由绑定的 Intent 带过来。
 */
class VoiceService : Service() {
    private val worker = HandlerThread("suzu-voice", Process.THREAD_PRIORITY_DISPLAY)
    private lateinit var handler: Handler
    private var engine = 0L
    private var session = 0
    private var quietSamples = 0

    override fun onCreate() {
        super.onCreate()
        worker.start()
        handler = Handler(worker.looper) { handle(it); true }
    }

    override fun onBind(intent: Intent): IBinder {
        handler.post { load(intent) }
        return Messenger(handler).binder
    }

    override fun onUnbind(intent: Intent?): Boolean = false

    override fun onDestroy() {
        super.onDestroy()
        Process.killProcess(Process.myPid())
    }

    private fun load(intent: Intent) {
        if (engine != 0L) return
        fun path(key: String) = intent.getStringExtra(key).orEmpty()
        engine = runCatching {
            // 重排好的权重放哪里，见 VoiceModels.languageModel
            Os.setenv("SUZU_R8_CACHE_DIR", path(EXTRA_WEIGHTS), true)
            System.loadLibrary("suzu_voice_jni")
            nativeLoad(
                path(EXTRA_ASR), path(EXTRA_VAD), path(EXTRA_MODEL), path(EXTRA_VOCAB),
                intent.getStringArrayExtra(EXTRA_DICTIONARIES) ?: emptyArray(), path(EXTRA_CACHE), THREADS,
            )
        }.onFailure { Timber.w(it, "voice engine") }.getOrDefault(0L)
    }

    private fun handle(msg: Message) {
        val reply = msg.replyTo ?: return
        if (engine == 0L) {
            reply.report(FAILED, msg.arg1)
            return
        }
        when (msg.what) {
            START -> {
                session = msg.arg1
                quietSamples = 0
                nativeReset(engine)
            }
            AUDIO -> {
                val pcm = msg.data.getShortArray(KEY_PCM) ?: return
                if (msg.arg1 != session) return
                reply.text(nativeFeed(engine, pcm))
                // 录音积压时先赶上进度
                if (!handler.hasMessages(AUDIO)) nativePartial(engine)?.let { reply.report(PARTIAL, session, it) }
                quietSamples = if (nativePending(engine)) 0 else quietSamples + pcm.size
                if (quietSamples >= QUIET_LIMIT) reply.report(QUIET, session)
            }
            STOP -> {
                if (msg.arg1 == session) reply.text(nativeFinish(engine))
                reply.report(DONE, msg.arg1)
            }
            CANCEL -> {
                session = 0
                nativeReset(engine)
            }
        }
    }

    private fun Messenger.text(text: String?) {
        if (!text.isNullOrEmpty()) report(TEXT, session, text)
    }

    private fun Messenger.report(what: Int, session: Int, text: String? = null) {
        val message = Message.obtain(null, what, session, 0)
        if (text != null) message.data.putString(KEY_TEXT, text)
        runCatching { send(message) }
    }

    companion object {
        const val PROCESS_SUFFIX = ":suzu_voice"

        const val START = 1
        const val AUDIO = 2
        const val STOP = 3
        const val CANCEL = 4

        /** 一句说完，纠错后的文字 */
        const val TEXT = 11
        const val DONE = 12
        const val FAILED = 13

        /** 很久没人说话 */
        const val QUIET = 14

        /** 这一句到目前为止听到的文字，还会变 */
        const val PARTIAL = 15

        const val KEY_PCM = "pcm"
        const val KEY_TEXT = "text"

        const val EXTRA_ASR = "asr"
        const val EXTRA_VAD = "vad"
        const val EXTRA_MODEL = "model"
        const val EXTRA_VOCAB = "vocab"
        const val EXTRA_WEIGHTS = "weights"
        const val EXTRA_DICTIONARIES = "dictionaries"
        const val EXTRA_CACHE = "cache"

        private const val THREADS = 4
        private const val QUIET_LIMIT = 20 * VoiceInput.SAMPLE_RATE

        @JvmStatic
        private external fun nativeLoad(
            asr: String,
            vad: String,
            model: String,
            vocab: String,
            dictionaries: Array<String>,
            cache: String,
            threads: Int,
        ): Long

        @JvmStatic
        private external fun nativeFeed(engine: Long, pcm: ShortArray): String?

        @JvmStatic
        private external fun nativePartial(engine: Long): String?

        @JvmStatic
        private external fun nativePending(engine: Long): Boolean

        @JvmStatic
        private external fun nativeFinish(engine: Long): String?

        @JvmStatic
        private external fun nativeReset(engine: Long)
    }
}
