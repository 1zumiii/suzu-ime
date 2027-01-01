/*
 * SPDX-FileCopyrightText: 2015 - 2025 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.core

import com.osfans.trime.BuildConfig
import com.osfans.trime.R
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.suzu.SuzuSetup
import com.osfans.trime.suzu.dict.DictAddons
import com.osfans.trime.suzu.dict.DictCore
import com.osfans.trime.suzu.migration.SuzuMigration
import com.osfans.trime.suzu.settings.RankSettings
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.ime.core.InlinePreeditMode
import com.osfans.trime.util.appContext
import com.osfans.trime.util.toast
import android.os.SystemClock
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.BufferOverflow
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeout
import timber.log.Timber
import java.util.concurrent.CopyOnWriteArrayList
import kotlin.time.Duration.Companion.minutes

/**
 * 输入引擎的 JNI 入口。引擎是仓库里的 core/ 与 input-core/src/mobile，类名沿用 Rime
 */
class Rime :
    RimeApi,
    RimeLifecycleOwner {
    private val lifecycleRegistry = RimeLifecycleRegistry()
    override val lifecycle get() = lifecycleRegistry

    override val messageFlow = messageFlow_.asSharedFlow()

    override val isReady: Boolean
        get() = lifecycle.currentState == RimeLifecycle.State.READY

    override var schemaCached = RimeSchema(".default")
        private set

    override var statusCached = StatusProto()
        private set

    override var compositionCached = CompositionProto()
        private set

    override var hasMenu: Boolean = false
        private set

    override var paging: Boolean = false
        private set

    private val dispatcher =
        RimeDispatcher(
            object : RimeDispatcher.RimeController {
                override fun nativeStartup() {
                    startRime()
                    lifecycleRegistry.emitEvent(RimeLifecycle.Event.ON_READY)
                }

                override fun nativeFinalize() {
                    exitRime()
                }
            },
        )

    private val inlinePreeditMode by AppPrefs.defaultInstance().general.inlinePreeditMode
    private val showAsciiSwitchTips by AppPrefs.defaultInstance().general.asciiSwitchTips

    private var asciiSwitchTipsJob: Job? = null

    private val gate = ReadyGate { withContext(Dispatchers.Main) { appContext.toast(R.string.suzu_engine_preparing) } }

    override suspend fun awaitPrepared() = gate.await()

    private var isNullInputType = true
    private var lastAsciiTipsText = ""

    init {
        if (lifecycle.currentState != RimeLifecycle.State.STOPPED) {
            throw IllegalStateException("Rime has already been created!")
        }
    }

    private suspend inline fun <T> withRimeContext(crossinline block: suspend () -> T): T = withContext(dispatcher) {
        block()
    }

    override suspend fun <T> withMessageCapture(
        block: suspend RimeApi.() -> T,
    ): Pair<T, List<RimeMessage<*>>> = withRimeContext {
        val captured = mutableListOf<RimeMessage<*>>()
        val handler: (RimeMessage<*>) -> Unit = { message ->
            captured.add(message)
        }
        registerRimeMessageHandler(handler)
        try {
            val result = block()
            result to captured.toList()
        } finally {
            unregisterRimeMessageHandler(handler)
        }
    }

    override suspend fun deploy(rebuildIndex: Boolean) = RimeMaintenanceMutex.withLock {
        val deployFinished = CompletableDeferred<Boolean>()
        val deployHandler: (RimeMessage<*>) -> Unit = { message ->
            if (message is RimeMessage.DeployMessage) {
                when (message.data) {
                    RimeMessage.DeployMessage.State.Start -> Unit

                    RimeMessage.DeployMessage.State.Success -> {
                        deployFinished.complete(true)
                    }

                    RimeMessage.DeployMessage.State.Failure -> {
                        deployFinished.complete(false)
                    }
                }
            }
        }
        registerRimeMessageHandler(deployHandler)
        try {
            withRimeContext { prepareAgain(rebuildIndex) }
            val success =
                withContext(Dispatchers.IO) {
                    withTimeout(5.minutes) {
                        deployFinished.await()
                    }
                }
            check(success) { "Rime deploy failed" }
        } finally {
            unregisterRimeMessageHandler(deployHandler)
        }
    }

    override suspend fun syncUserData(): Boolean = RimeMaintenanceMutex.withLock {
        // 同步在后台进行，结果用 DeployMessage 通知。等它结束再返回，调用方（如导出）才能读到
        // sync/<installation_id>/ 里写好的快照
        val syncFinished = CompletableDeferred<Boolean>()
        val syncHandler: (RimeMessage<*>) -> Unit = { message ->
            if (message is RimeMessage.DeployMessage) {
                when (message.data) {
                    RimeMessage.DeployMessage.State.Success -> syncFinished.complete(true)
                    RimeMessage.DeployMessage.State.Failure -> syncFinished.complete(false)
                    else -> {}
                }
            }
        }
        registerRimeMessageHandler(syncHandler)
        val syncOk =
            try {
                val started = withRimeContext { syncRimeUserData() }
                if (!started) {
                    false
                } else {
                    withContext(Dispatchers.IO) {
                        withTimeout(5.minutes) {
                            syncFinished.await()
                        }
                    }
                }
            } finally {
                unregisterRimeMessageHandler(syncHandler)
            }
        syncOk
    }

    override suspend fun processKey(
        value: Int,
        modifiers: UInt,
        isVirtual: Boolean,
    ): Boolean = withRimeContext {
        processKeyInner(value, modifiers.toInt(), isVirtual)
    }

    override suspend fun processKey(
        value: KeyValue,
        modifiers: KeyModifiers,
        isVirtual: Boolean,
    ): Boolean = withRimeContext {
        processKeyInner(value.value, modifiers.toInt(), isVirtual)
    }

    override suspend fun simulateKeySequence(sequence: String): Boolean = withRimeContext {
        Timber.d("simulateKeySequence: $sequence")
        if (simulateRimeKeySequence(sequence)) {
            val commit = getRimeCommit()
            val input = getRimeRawInput()
            if (!commit.text.isNullOrEmpty() || input.isNotEmpty()) {
                emitResponse(commit)
                true
            } else {
                emitResponse(CommitProto(sequence))
                false
            }
        } else {
            false
        }.also { Timber.d("simulateKeySequence ${if (it) "success" else "failed"}") }
    }

    override suspend fun selectCandidate(idx: Int): Boolean = withRimeContext {
        selectRimeCandidate(idx).also { emitResponse() }
    }

    override suspend fun deleteCandidate(idx: Int): Boolean = withRimeContext {
        deleteRimeCandidate(idx).also { emitResponse() }
    }

    override suspend fun candidateAction(idx: Int, action: String): Boolean = withRimeContext {
        candidateRimeAction(idx, action).also { emitResponse() }
    }

    override suspend fun changeCandidatePage(backward: Boolean): Boolean = withRimeContext {
        changeRimeCandidatePage(backward).also { emitResponse() }
    }

    override suspend fun moveCursorPos(position: Int) = withRimeContext {
        setRimeCaretPos(position)
        emitResponse()
    }

    override suspend fun currentSchema(): RimeSchema = withRimeContext {
        RimeSchema(getCurrentRimeSchema())
    }

    override suspend fun commitComposition(): Boolean = withRimeContext { commitRimeComposition().also { if (it) emitResponse() } }

    override suspend fun clearComposition() = withRimeContext {
        clearRimeComposition()
        emitResponse()
    }

    override suspend fun getRawInput(): String = withRimeContext {
        getRimeRawInput()
    }

    override suspend fun setRuntimeOption(
        option: String,
        value: Boolean,
    ): Unit = withRimeContext {
        val composing = getRimeRawInput().isNotEmpty()
        setRimeOption(option, value)
        // 组着字时切到英文会把编码上屏，切换简繁、emoji 会换掉候选
        if (composing) emitResponse()
    }

    override suspend fun getRuntimeOption(option: String): Boolean = withRimeContext {
        getRimeOption(option)
    }

    override suspend fun setNullInputType(value: Boolean) = withRimeContext {
        isNullInputType = value
    }

    override suspend fun getCandidates(
        startIndex: Int,
        limit: Int,
    ): Array<CandidateProto> = withRimeContext {
        getRimeCandidates(startIndex, limit)
    }

    override suspend fun notifyHostEdit(kind: Int, count: Int) = withRimeContext {
        notifyRimeHostEdit(kind, count)
    }

    override suspend fun listDeletedWords(query: String, offset: Int, limit: Int): String = withRimeContext {
        listDeletedWordsJson(query, offset, limit)
    }

    override suspend fun restoreDeletedWord(dict: String, rawCode: String, text: String): String = withRimeContext {
        restoreDeletedWordJson(dict, rawCode, text)
    }

    override suspend fun listPhrases(query: String, from: Int, to: Int, byCount: Boolean, offset: Int, limit: Int): String =
        withRimeContext { listPhrasesJson(query, from, to, byCount, offset, limit) }

    override suspend fun removePhrases(items: String): Int = withRimeContext { removeRimePhrases(items) }

    override suspend fun removePhrasesMatching(query: String, from: Int, to: Int, keep: String): Int =
        withRimeContext { removeRimePhrasesMatching(query, from, to, keep) }

    override suspend fun clearPhrases(): Boolean = withRimeContext { clearRimePhrases() }

    private fun startRime() {
        gate.close()
        DataManager.sync()
        RankSettings.reloadFields() // 内置的形码方案这时才在
        val sharedDataDir = DataManager.sharedDataDir.absolutePath
        val userDataDir = DataManager.userDataDir.absolutePath
        Timber.d("Starting engine: shared=%s user=%s", sharedDataDir, userDataDir)
        prepareRime(sharedDataDir, userDataDir, BuildConfig.BUILD_VERSION_NAME)
        SuzuSetup.beforeMaintenance()
        startRimeMaintenance(false)
    }

    private fun prepareAgain(rebuildIndex: Boolean) {
        SuzuSetup.beforeMaintenance()
        startRimeMaintenance(rebuildIndex)
    }

    /** 部署结束后：并入旧版本留下的用户词；刚迁移的附加词库没通过验证时退回旧的导入方式，再部署一次 */
    private fun afterDeploy(success: Boolean) {
        lifecycleScope.launch {
            val restored = withRimeContext {
                if (success) runCatching { SuzuMigration.mergeOldWords() }.onFailure { Timber.e(it, "Merging old user words failed") }
                // 合并词库由引擎装上、验证，查不到样例词时自己退回上一份
                runCatching { DictAddons.afterVerify(DictCore.listing().build.last) }
                    .onFailure { Timber.e(it, "Restoring legacy addons failed") }
                    .getOrDefault(false)
            }
            if (restored) runCatching { deploy() }.onFailure { Timber.e(it, "Redeploy after rollback failed") }
        }
    }

    private fun processKeyInner(value: Int, modifiers: Int, isVirtual: Boolean): Boolean {
        lastAsciiTipsText = asciiTipsText(getRimeStatus())
        val handled = processRimeKey(value, modifiers)
        emitResponse()
        scheduleRefresh()
        if (!handled) {
            handleRimeMessage(
                10, // RimeMessage.MessageType.Key,
                arrayOf(value, modifiers, isVirtual),
            )
        }
        return handled
    }

    private var refreshJob: Job? = null

    /**
     * 超时补刷：这一键的模型请求超时时，结果仍在守护进程里算完并进缓存，稍后重排一次就能用上。
     * 引擎给出这次查询的编号；输入变过、翻过页、动过高亮，或超过时限时不刷。在 Rime 线程上调用
     */
    private fun scheduleRefresh() {
        refreshJob?.cancel()
        refreshJob = null
        var query = getRimeLateQuery()
        if (query == 0L) return
        val t0 = SystemClock.uptimeMillis()
        refreshJob = lifecycleScope.launch {
            for (i in 0 until REFRESH_MAX) {
                delay(if (i == 0) REFRESH_FIRST_MS else REFRESH_NEXT_MS)
                val done = withRimeContext {
                    val refreshed = SystemClock.uptimeMillis() - t0 <= REFRESH_WINDOW_MS && refreshRimeQuery(query)
                    if (refreshed) emitResponse()
                    query = if (refreshed) getRimeLateQuery() else 0L
                    query == 0L
                }
                if (done) break
            }
        }
    }

    private fun asciiTipsText(status: StatusProto): String =
        asciiTipsText(status.isAsciiMode, status.schemaName)

    private fun emitResponse(commit: CommitProto? = null) {
        val response = getRimeResponse()
        handleRimeMessage(4, arrayOf(commit ?: response.commit))
        handlePreedit(response.composition)
        if (response.composition.length <= 0 && lastAsciiTipsText != asciiTipsText(response.status)) {
            showAsciiSwitchTips(response.status)
        }
        when (val candidates = response.candidates) {
            is Candidates.Paged -> handleRimeMessage(7, arrayOf(candidates))
            is Candidates.Bulk -> handleRimeMessage(9, arrayOf(candidates))
        }
        handleRimeMessage(8, arrayOf(response.status))
    }

    private fun handlePreedit(composition: CompositionProto) {
        val mode = if (isNullInputType) {
            InlinePreeditMode.DISABLE
        } else {
            inlinePreeditMode
        }
        val inlinePreedit = when (mode) {
            InlinePreeditMode.DISABLE -> ""
            InlinePreeditMode.COMPOSING_TEXT -> composition.preedit ?: ""
            InlinePreeditMode.COMMIT_TEXT_PREVIEW -> composition.commitTextPreview ?: ""
        }
        val composition = if (mode == InlinePreeditMode.COMPOSING_TEXT) {
            CompositionProto()
        } else {
            composition
        }
        handleRimeMessage(5, arrayOf(inlinePreedit))
        handleRimeMessage(6, arrayOf(composition))
    }

    private fun handleRimeMessage(it: RimeMessage<*>) {
        when (it) {
            // 部署结束后模式可能变了，但不一定有选项消息
            is RimeMessage.DeployMessage -> {
                if (it.data == RimeMessage.DeployMessage.State.Success) statusCached = getRimeStatus()
                if (it.data != RimeMessage.DeployMessage.State.Start) {
                    gate.open()
                    afterDeploy(it.data == RimeMessage.DeployMessage.State.Success)
                }
            }

            is RimeMessage.SchemaMessage -> {
                statusCached = getRimeStatus()
                schemaCached = RimeSchema(it.data.id)
            }

            is RimeMessage.OptionMessage -> {
                // Option change won't trigger response update
                val status = getRimeStatus()
                statusCached = status
                updateSchemaCached(status)
                if (it.data.option == "ascii_mode") {
                    showAsciiSwitchTips(status)
                }
            }

            is RimeMessage.CompositionMessage -> {
                val composition = it.data
                compositionCached = composition
            }

            is RimeMessage.PagedCandidatesMessage -> {
                val paged = it.data
                paging = paged.hasPrevPage
                hasMenu = paged.candidates.isNotEmpty()
            }

            is RimeMessage.BulkCandidatesMessage -> {
                hasMenu = it.data.candidates.isNotEmpty()
            }

            is RimeMessage.StatusMessage -> {
                statusCached = it.data
                updateSchemaCached(it.data)
            }

            else -> {}
        }
    }

    private fun updateSchemaCached(status: StatusProto) {
        val (schemaId, schemaName) = status
        // Engine response update won't send SchemaMessage, but usually update RimeStatus
        if (schemaId != schemaCached.schemaId) {
            schemaCached = RimeSchema(schemaId)
            // notify downstream consumers that schema has changed
            messageFlow_.tryEmit(
                RimeMessage.SchemaMessage(
                    SchemaItem(schemaId, schemaName),
                ),
            )
        }
    }

    private fun showAsciiSwitchTips(status: StatusProto) {
        if (!showAsciiSwitchTips) return
        val tipsText = asciiTipsText(status)
        if (tipsText.isEmpty()) return

        lastAsciiTipsText = tipsText

        val tips = CompositionProto(tipsText)
        messageFlow_.tryEmit(RimeMessage.CompositionMessage(tips))
        compositionCached = tips
        asciiSwitchTipsJob?.cancel()
        asciiSwitchTipsJob = lifecycleScope.launch {
            delay(1000L)
            val composition = withRimeContext { getRimeComposition() }
            handleRimeMessage(6, arrayOf(composition))
        }
    }

    /**
     * Start the native Rime dispatcher when storage is ready and the lifecycle is stopped.
     *
     * @return true when startup was accepted; false when storage is unavailable or the
     * lifecycle was not stopped.
     */
    fun startup(): Boolean {
        if (lifecycle.currentState != RimeLifecycle.State.STOPPED) {
            Timber.w("Skip starting rime: not at stopped state!")
            return false
        }
        registerRimeMessageHandler(::handleRimeMessage)
        lifecycleRegistry.emitEvent(RimeLifecycle.Event.ON_START)
        dispatcher.start()
        return true
    }

    fun finalize() {
        if (lifecycle.currentState != RimeLifecycle.State.READY) {
            Timber.w("Skip stopping rime: not at ready state!")
            return
        }
        lifecycleRegistry.emitEvent(RimeLifecycle.Event.ON_STOP)
        Timber.i("Rime finalize()")
        dispatcher.stop().let {
            if (it.isNotEmpty()) {
                Timber.w("${it.size} job(s) didn't get a chance to run!")
            }
        }
        lifecycleRegistry.emitEvent(RimeLifecycle.Event.ON_STOPPED)
        unregisterRimeMessageHandler(::handleRimeMessage)
    }

    companion object {
        private const val REFRESH_MAX = 3
        private const val REFRESH_FIRST_MS = 60L
        private const val REFRESH_NEXT_MS = 80L
        private const val REFRESH_WINDOW_MS = 400L

        private val messageFlow_ =
            MutableSharedFlow<RimeMessage<*>>(
                extraBufferCapacity = 15,
                onBufferOverflow = BufferOverflow.DROP_OLDEST,
            )

        private val rimeMessageHandlers = CopyOnWriteArrayList<(RimeMessage<*>) -> Unit>()

        init {
            System.loadLibrary("suzu_jni")
        }

        // init
        @JvmStatic
        external fun prepareRime(
            sharedDir: String,
            userDir: String,
            versionName: String,
        )

        @JvmStatic
        external fun startRimeMaintenance(rebuildIndex: Boolean)

        @JvmStatic
        external fun exitRime()

        @JvmStatic
        external fun syncRimeUserData(): Boolean

        // input
        @JvmStatic
        external fun processRimeKey(
            keycode: Int,
            mask: Int,
        ): Boolean

        @JvmStatic
        external fun commitRimeComposition(): Boolean

        @JvmStatic
        external fun clearRimeComposition()

        // output
        @JvmStatic
        external fun getRimeCommit(): CommitProto

        @JvmStatic
        external fun getRimeComposition(): CompositionProto

        @JvmStatic
        external fun getRimeStatus(): StatusProto

        // runtime options
        @JvmStatic
        external fun setRimeOption(
            option: String,
            value: Boolean,
        )

        @JvmStatic
        external fun getRimeOption(option: String): Boolean

        @JvmStatic
        external fun getCurrentRimeSchema(): String

        @JvmStatic
        external fun simulateRimeKeySequence(keySequence: String): Boolean

        @JvmStatic
        external fun getRimeRawInput(): String

        @JvmStatic
        external fun setRimeCaretPos(caretPos: Int)

        @JvmStatic
        external fun selectRimeCandidate(index: Int): Boolean

        @JvmStatic
        external fun deleteRimeCandidate(index: Int): Boolean

        @JvmStatic
        external fun candidateRimeAction(index: Int, action: String): Boolean

        @JvmStatic
        external fun changeRimeCandidatePage(backward: Boolean): Boolean

        @JvmStatic
        external fun getRimeCandidates(
            startIndex: Int,
            limit: Int,
        ): Array<CandidateProto>

        @JvmStatic
        external fun getRimeResponse(): RimeResponse

        /** 需要补刷的查询编号，0 表示不需要 */
        @JvmStatic
        external fun getRimeLateQuery(): Long

        @JvmStatic
        external fun refreshRimeQuery(query: Long): Boolean

        @JvmStatic
        external fun validateFormulaYaml(yaml: String): String

        @JvmStatic
        external fun notifyRimeHostEdit(kind: Int, count: Int)

        @JvmStatic
        external fun listDeletedWordsJson(
            query: String,
            offset: Int,
            limit: Int,
        ): String

        @JvmStatic
        external fun restoreDeletedWordJson(
            dictName: String,
            rawCode: String,
            text: String,
        ): String

        @JvmStatic
        external fun listPhrasesJson(
            query: String,
            from: Int,
            to: Int,
            byCount: Boolean,
            offset: Int,
            limit: Int,
        ): String

        @JvmStatic
        external fun removeRimePhrases(items: String): Int

        @JvmStatic
        external fun removeRimePhrasesMatching(
            query: String,
            from: Int,
            to: Int,
            keep: String,
        ): Int

        @JvmStatic
        external fun clearRimePhrases(): Boolean

        @JvmStatic
        fun handleRimeMessage(
            type: Int,
            params: Array<Any>,
        ) {
            val message = RimeMessage.nativeCreate(type, params)
            Timber.d("Handling $message")
            rimeMessageHandlers.forEach { it.invoke(message) }
            messageFlow_.tryEmit(message)
        }

        private fun registerRimeMessageHandler(handler: (RimeMessage<*>) -> Unit) {
            if (rimeMessageHandlers.contains(handler)) return
            rimeMessageHandlers.add(handler)
        }

        private fun unregisterRimeMessageHandler(handler: (RimeMessage<*>) -> Unit) {
            rimeMessageHandlers.remove(handler)
        }
    }
}

fun asciiTipsText(isAsciiMode: Boolean, schemaName: String): String = when {
    isAsciiMode -> "En"
    schemaName.isNotEmpty() && !schemaName.startsWith('.') -> schemaName.take(2)
    else -> ""
}
