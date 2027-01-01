/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.voice

import android.Manifest
import android.annotation.SuppressLint
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.ServiceConnection
import android.content.pm.PackageManager
import android.media.AudioFormat
import android.media.AudioManager
import android.media.AudioRecord
import android.media.MediaRecorder
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.Message
import android.os.Messenger
import androidx.core.content.ContextCompat
import com.osfans.trime.util.appContext
import kotlinx.coroutines.channels.BufferOverflow
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow
import timber.log.Timber
import kotlin.concurrent.thread
import kotlin.math.log10
import kotlin.math.sqrt

/**
 * 语音输入的一次次录音。录音在本进程里做，识别在 [VoiceService]。除录音线程外都在主线程上。
 * 输入框换了或键盘收起时必须 [cancel]，免得文字落到别的输入框里。
 */
object VoiceInput {
    const val SAMPLE_RATE = 16_000

    /** 每块录音 80 毫秒，声波图上的一格 */
    private const val BLOCK = SAMPLE_RATE * 8 / 100
    const val BLOCK_MS = 80L
    private const val LINGER_MS = 250L
    private const val FINISH_TIMEOUT_MS = 20_000L
    private const val RELEASE_MS = 90_000L

    sealed interface State {
        data object Idle : State

        data object Listening : State

        /** 不再录音，等最后一句的结果 */
        data object Finishing : State

        data class Failed(val message: String) : State
    }

    /** 听写的结果往哪里写，都在主线程上调用 */
    interface Sink {
        /** 正在说的这一句到目前为止的文字，还会变 */
        fun partial(text: String)

        /** 这一句说完了，换成纠错后的文字 */
        fun sentence(text: String)

        /** 听写结束，不会再有文字 */
        fun end()
    }

    private val main = Handler(Looper.getMainLooper())
    private val _state = MutableStateFlow<State>(State.Idle)
    val state = _state.asStateFlow()

    /** 每块录音的音量，0～1 */
    private val _levels = MutableSharedFlow<Float>(extraBufferCapacity = 8, onBufferOverflow = BufferOverflow.DROP_OLDEST)
    val levels = _levels.asSharedFlow()

    private var session = 0

    /** 已经说完、结果还没出全的几段里最早的一段，没有时为 0 */
    private var previous = 0
    private var sink: Sink? = null
    private var recorder: Recorder? = null
    private var link: Link? = null

    val hasPermission
        get() = ContextCompat.checkSelfPermission(appContext, Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED

    fun start(sink: Sink) {
        if (_state.value == State.Listening || !hasPermission) return
        main.removeCallbacks(release)
        if (_state.value == State.Finishing) {
            main.removeCallbacks(giveUp)
            if (recorder != null) {
                // 刚松手还没停录：接着录就行
                main.removeCallbacks(finish)
                _state.value = State.Listening
                return
            }
            // 上一段还在识别：新的录音排在它后面，两段的文字依次出来
            if (previous == 0) previous = session
        }
        val link = link ?: connect() ?: return fail("语音服务没能启动")
        this.sink = sink
        session++
        val recorder = Recorder(session, link)
        if (!recorder.start()) return fail("麦克风打不开，可能正被别的应用占用")
        this.recorder = recorder
        _state.value = State.Listening
    }

    /** 说完了：识别剩下的录音 */
    fun stop() {
        if (_state.value != State.Listening) return
        _state.value = State.Finishing
        // 手往往比嘴快，多录一点，免得切掉最后一个字
        main.postDelayed(finish, LINGER_MS)
        main.postDelayed(giveUp, FINISH_TIMEOUT_MS)
    }

    private val finish = Runnable {
        stopRecording()
        link?.send(VoiceService.STOP, session)
    }

    /** 不要了：还没识别的录音和结果都丢掉，已经显示的文字由输入会话留在原处 */
    fun cancel() {
        if (_state.value != State.Listening && _state.value != State.Finishing) return
        stopRecording()
        link?.send(VoiceService.CANCEL, session)
        session++
        end(State.Idle)
    }

    /** 模型要删掉了：停下听写，结束语音服务 */
    fun unload() {
        cancel()
        main.removeCallbacks(release)
        disconnect()
    }

    private val giveUp = Runnable {
        sink?.end()
        stopRecording()
        disconnect()
        session++
        end(State.Failed("识别太久没有结果，请再试一次"))
    }

    private val release = Runnable { disconnect() }

    private fun scheduleRelease() {
        main.removeCallbacks(release)
        main.postDelayed(release, RELEASE_MS)
    }

    private fun stopRecording() {
        recorder?.stop()
        recorder = null
    }

    private fun end(state: State) {
        main.removeCallbacks(finish)
        main.removeCallbacks(giveUp)
        sink = null
        previous = 0
        _state.value = state
        scheduleRelease()
    }

    private fun fail(message: String) {
        sink?.end()
        end(State.Failed(message))
    }

    private fun receive(msg: Message) {
        val earlier = previous != 0 && msg.arg1 in previous until session
        if (msg.arg1 != session && !earlier) return
        if (earlier && (msg.what == VoiceService.DONE || msg.what == VoiceService.QUIET)) {
            if (msg.what == VoiceService.QUIET) return
            // 还留在预览里的文字先定下来，别被下一段的换掉
            sink?.end()
            if (msg.arg1 == session - 1) previous = 0
            return
        }
        when (msg.what) {
            VoiceService.TEXT -> msg.data.getString(VoiceService.KEY_TEXT)?.let { sink?.sentence(it) }
            VoiceService.PARTIAL -> msg.data.getString(VoiceService.KEY_TEXT)?.let { sink?.partial(it) }
            VoiceService.DONE -> {
                sink?.end()
                end(State.Idle)
            }
            VoiceService.QUIET -> stop()
            VoiceService.FAILED -> {
                stopRecording()
                disconnect()
                end(State.Failed("语音模型加载失败"))
            }
        }
    }

    private fun connect(): Link? {
        val language = VoiceModels.languageModel() ?: return null
        val next = Link()
        val intent = Intent(appContext, VoiceService::class.java)
            .putExtra(VoiceService.EXTRA_ASR, VoiceModels.asr)
            .putExtra(VoiceService.EXTRA_VAD, VoiceModels.vad)
            .putExtra(VoiceService.EXTRA_MODEL, language.model.path)
            .putExtra(VoiceService.EXTRA_VOCAB, language.vocab.path)
            .putExtra(VoiceService.EXTRA_WEIGHTS, language.cache.path)
            .putExtra(VoiceService.EXTRA_DICTIONARIES, VoiceModels.dictionaries)
            .putExtra(VoiceService.EXTRA_CACHE, VoiceModels.path("pinyin.bin"))
        val ok = runCatching { appContext.bindService(intent, next, Context.BIND_AUTO_CREATE or Context.BIND_IMPORTANT) }
            .onFailure { Timber.w(it, "voice service") }.getOrDefault(false)
        if (!ok) {
            runCatching { appContext.unbindService(next) }
            return null
        }
        link = next
        return next
    }

    private fun disconnect() {
        val old = link ?: return
        link = null
        runCatching { appContext.unbindService(old) }
    }

    /** 与语音服务的连接。服务还没起来时录音先攒着，开口的第一个字不会丢 */
    private class Link : ServiceConnection {
        private var remote: Messenger? = null
        private val waiting = ArrayList<Message>()
        private val replies = Messenger(Handler(Looper.getMainLooper()) { receive(it); true })

        @Synchronized
        fun send(what: Int, session: Int, pcm: ShortArray? = null) {
            val message = Message.obtain(null, what, session, 0)
            message.replyTo = replies
            if (pcm != null) message.data.putShortArray(VoiceService.KEY_PCM, pcm)
            val to = remote
            if (to == null) waiting += message else runCatching { to.send(message) }
        }

        @Synchronized
        override fun onServiceConnected(name: ComponentName, service: IBinder) {
            val to = Messenger(service)
            remote = to
            waiting.forEach { runCatching { to.send(it) } }
            waiting.clear()
        }

        override fun onServiceDisconnected(name: ComponentName) {
            if (link !== this) return
            val busy = _state.value == State.Listening || _state.value == State.Finishing
            stopRecording()
            disconnect()
            if (busy) {
                sink?.end()
                session++
                end(State.Failed("语音服务中断了，请再试一次"))
            }
        }
    }

    private class Recorder(private val session: Int, private val link: Link) {
        @Volatile private var running = false
        private val audio = appContext.getSystemService(Context.AUDIO_SERVICE) as AudioManager
        private val focus = AudioManager.OnAudioFocusChangeListener { }

        @SuppressLint("MissingPermission")
        fun start(): Boolean {
            val least = AudioRecord.getMinBufferSize(SAMPLE_RATE, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT)
            val record = runCatching {
                AudioRecord(
                    MediaRecorder.AudioSource.VOICE_RECOGNITION, SAMPLE_RATE, AudioFormat.CHANNEL_IN_MONO,
                    AudioFormat.ENCODING_PCM_16BIT, maxOf(least, SAMPLE_RATE * 2),
                )
            }.getOrNull() ?: return false
            val started = record.state == AudioRecord.STATE_INITIALIZED && runCatching { record.startRecording() }.isSuccess &&
                record.recordingState == AudioRecord.RECORDSTATE_RECORDING
            if (!started) {
                record.release()
                return false
            }
            // 别让正在放的音乐混进录音
            @Suppress("DEPRECATION")
            audio.requestAudioFocus(focus, AudioManager.STREAM_MUSIC, AudioManager.AUDIOFOCUS_GAIN_TRANSIENT)
            running = true
            link.send(VoiceService.START, session)
            thread(name = "suzu-voice-recorder") { loop(record) }
            return true
        }

        private fun loop(record: AudioRecord) {
            val block = ShortArray(BLOCK)
            while (running) {
                val n = record.read(block, 0, BLOCK)
                if (n <= 0) break
                // 停止之后读到的不再发，服务已经在收尾
                synchronized(this) { if (running) link.send(VoiceService.AUDIO, session, block.copyOf(n)) }
                _levels.tryEmit(loudness(block, n))
            }
            runCatching { record.stop() }
            record.release()
            if (running) main.post { if (running) VoiceInput.stop() }
        }

        private fun loudness(block: ShortArray, n: Int): Float {
            var sum = 0.0
            for (i in 0 until n) sum += block[i].toDouble() * block[i]
            val db = 20 * log10(sqrt(sum / n) / Short.MAX_VALUE + 1e-6)
            return ((db + 55) / 40).toFloat().coerceIn(0f, 1f)
        }

        fun stop() {
            synchronized(this) { running = false }
            @Suppress("DEPRECATION")
            audio.abandonAudioFocus(focus)
        }
    }
}
