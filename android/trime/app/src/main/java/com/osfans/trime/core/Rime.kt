/*
 * SPDX-FileCopyrightText: 2015 - 2025 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.core

import com.osfans.trime.BuildConfig
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.suzu.SuzuSetup
import com.osfans.trime.suzu.dict.DictAddons
import com.osfans.trime.suzu.dict.DictCore
import com.osfans.trime.data.opencc.OpenCCDictManager
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.ime.core.InlinePreeditMode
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
 * Rime JNI and instance methods
 *
 * @see [librime](https://github.com/rime/librime)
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
                    startRime(false)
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

    override suspend fun isEmpty(): Boolean = withRimeContext {
        getCurrentRimeSchema() == ".default" // 無方案
    }

    override suspend fun deploy() = RimeMaintenanceMutex.withLock {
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
            withRimeContext {
                exitRime()
                startRime(true)
            }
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

    override suspend fun updateConfig() = withRimeContext {
        exitRime()
        startRime(false)
    }

    override suspend fun syncUserData(): Boolean = RimeMaintenanceMutex.withLock {
        // RimeSyncUserData schedules maintenance asynchronously and returns once the
        // worker is started. Wait for DeployMessage so callers (e.g. export) only
        // proceed after sync/<installation_id>/ has been written.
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

    override suspend fun selectCandidate(idx: Int, global: Boolean): Boolean = withRimeContext {
        selectRimeCandidate(idx, global).also { emitResponse() }
    }

    override suspend fun deleteCandidate(idx: Int, global: Boolean): Boolean = withRimeContext {
        deleteRimeCandidate(idx, global).also { emitResponse() }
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

    override suspend fun availableSchemata(): Array<SchemaItem> = withRimeContext { getAvailableRimeSchemaList() }

    override suspend fun enabledSchemata(): Array<SchemaItem> = withRimeContext { getSelectedRimeSchemaList() }

    override suspend fun setEnabledSchemata(schemaIds: Array<String>) = withRimeContext { selectRimeSchemas(schemaIds) }

    override suspend fun selectedSchemata(): Array<SchemaItem> = withRimeContext { getRimeSchemaList() }

    override suspend fun selectedSchemaId(): String = withRimeContext { getCurrentRimeSchema() }

    override suspend fun selectSchema(schemaId: String) = withRimeContext { selectRimeSchema(schemaId) }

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
        setRimeOption(option, value)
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
        listDeletedWordsJson(DataManager.userDataDir.absolutePath, query, offset, limit)
    }

    override suspend fun restoreDeletedWord(dict: String, rawCode: String, text: String): String = withRimeContext {
        restoreDeletedWordJson(DataManager.userDataDir.absolutePath, dict, rawCode, text)
    }

    private fun startRime(fullCheck: Boolean) {
        DataManager.sync()
        val sharedDataDir = DataManager.sharedDataDir.absolutePath
        val userDataDir = DataManager.userDataDir.absolutePath
        Timber.d(
            """
            Starting rime with:
            sharedDataDir: $sharedDataDir
            userDataDir: $userDataDir
            fullCheck: $fullCheck
            """.trimIndent(),
        )
        prepareRime(sharedDataDir, userDataDir, BuildConfig.BUILD_VERSION_NAME)
        // 还没有会话打开用户词典：迁移旧数据、启用词库包，改了文件就做完整检查
        val changed = SuzuSetup.beforeMaintenance()
        // 导入词库的启用状态变了：装上新的合并词库，完整检查，部署完再验证（见 verifyUserDicts）
        val dictsPending = runCatching { DictCore.prepareDeploy() }
            .onFailure { Timber.e(it, "Preparing user dicts failed") }
            .getOrDefault(false)
        startRimeMaintenance(fullCheck || changed || dictsPending)
    }

    /** 部署结束后在 Rime 线程上验证新装的合并词库；验证失败回滚后要再完整部署一次，才会换回旧词库 */
    private fun verifyUserDicts() {
        lifecycleScope.launch {
            val result = withRimeContext {
                if (!DictCore.hasPending()) return@withRimeContext "none"
                runCatching { DictCore.verifyAfterDeploy() }
                    .onFailure { Timber.e(it, "Verifying user dicts failed") }
                    .getOrDefault("failed")
            }
            if (result != "none") Timber.i("User dicts after deploy: %s", result)
            // 刚迁移的旧版附加词库验证失败：退回旧的导入方式（主词典变了，也要再部署）
            val restored = withRimeContext {
                runCatching { DictAddons.afterVerify(result) }.onFailure { Timber.e(it, "Restoring legacy addons failed") }.getOrDefault(false)
            }
            if (result == "rolled_back" || restored) runCatching { deploy() }.onFailure { Timber.e(it, "Redeploy after rollback failed") }
        }
    }

    private fun processKeyInner(value: Int, modifiers: Int, isVirtual: Boolean): Boolean {
        lastAsciiTipsText = asciiTipsText(getRimeStatus())
        val before = getRimeRawInput()
        val handled = processRimeKey(value, modifiers)
        emitResponse()
        scheduleRefresh(before)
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
     * 超时补刷：这一键的模型请求超时（原生管线写入会话属性 _suzu_stale）时，结果仍在守护进程里算完并进缓存。
     * 稍后按原输入重算一次候选。输入变了、光标不在末尾、翻过页，或超过时限时不刷。在 Rime 线程上调用
     */
    private fun scheduleRefresh(before: String) {
        refreshJob?.cancel()
        refreshJob = null
        val input = getRimeRawInput()
        if (input.isEmpty() || input == before || getRimeProperty("_suzu_stale") != "1") return
        val gen0 = getRimeComposeGen()
        val t0 = SystemClock.uptimeMillis()
        refreshJob = lifecycleScope.launch {
            for (i in 0 until REFRESH_MAX) {
                delay(if (i == 0) REFRESH_FIRST_MS else REFRESH_NEXT_MS)
                val again = withRimeContext {
                    val untouched = getRimeRawInput() == input && getRimeCaretPos() == input.length && !paging &&
                        getRimeUntouched() && getRimeComposeGen() == gen0 &&
                        SystemClock.uptimeMillis() - t0 <= REFRESH_WINDOW_MS
                    if (untouched) {
                        // 输入不变时 librime 不重算候选。切换内部选项让它按原输入重跑过滤器（命中缓存）
                        setRimeOption("_suzu_refresh", !getRimeOption("_suzu_refresh"))
                        emitResponse()
                    }
                    untouched && getRimeProperty("_suzu_stale") == "1"
                }
                if (!again) break
            }
        }
    }

    private fun asciiTipsText(status: StatusProto): String =
        asciiTipsText(status.isAsciiMode, status.schemaName)

    private fun emitResponse(commit: CommitProto? = null) {
        val response = getRimeResponse(false)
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
                when (it.data) {
                    RimeMessage.DeployMessage.State.Start -> OpenCCDictManager.buildOpenCCDict()
                    RimeMessage.DeployMessage.State.Success -> statusCached = getRimeStatus()
                    else -> {}
                }
                if (it.data != RimeMessage.DeployMessage.State.Start) verifyUserDicts()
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
            // librime 只能在 Rime 线程上调用
            val ctx = withRimeContext { getRimeContext() }
            handleRimeMessage(6, arrayOf(ctx.composition))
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
            System.loadLibrary("rime_jni")
        }

        // init
        @JvmStatic
        external fun prepareRime(
            sharedDir: String,
            userDir: String,
            versionName: String,
        )

        @JvmStatic
        external fun startRimeMaintenance(fullCheck: Boolean)

        @JvmStatic
        external fun runRimeTask(taskName: String): Boolean

        @JvmStatic
        external fun exitRime()

        @JvmStatic
        external fun deployRimeSchemaFile(schemaFile: String): Boolean

        @JvmStatic
        external fun deployRimeConfigFile(
            fileName: String,
            versionKey: String,
        ): Boolean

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
        external fun getRimeContext(): ContextProto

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
        external fun getRimeProperty(prop: String): String

        @JvmStatic
        external fun getRimeSchemaList(): Array<SchemaItem>

        @JvmStatic
        external fun getCurrentRimeSchema(): String

        @JvmStatic
        external fun selectRimeSchema(schemaId: String): Boolean

        // testing
        @JvmStatic
        external fun simulateRimeKeySequence(keySequence: String): Boolean

        @JvmStatic
        external fun getRimeRawInput(): String

        @JvmStatic
        external fun getRimeCaretPos(): Int

        @JvmStatic
        external fun setRimeCaretPos(caretPos: Int)

        @JvmStatic
        external fun selectRimeCandidate(index: Int, global: Boolean): Boolean

        @JvmStatic
        external fun deleteRimeCandidate(index: Int, global: Boolean): Boolean

        @JvmStatic
        external fun candidateRimeAction(index: Int, action: String): Boolean

        @JvmStatic
        external fun changeRimeCandidatePage(backward: Boolean): Boolean

        @JvmStatic
        external fun getAvailableRimeSchemaList(): Array<SchemaItem>

        @JvmStatic
        external fun getSelectedRimeSchemaList(): Array<SchemaItem>

        @JvmStatic
        external fun selectRimeSchemas(schemaIds: Array<String>): Boolean

        @JvmStatic
        external fun getRimeCandidates(
            startIndex: Int,
            limit: Int,
        ): Array<CandidateProto>

        @JvmStatic
        external fun getRimeResponse(pagingMode: Boolean): RimeResponse

        @JvmStatic
        external fun getRimeUntouched(): Boolean

        @JvmStatic
        external fun getRimeComposeGen(): Long

        @JvmStatic
        external fun validateFormulaYaml(yaml: String): String

        @JvmStatic
        external fun notifyRimeHostEdit(kind: Int, count: Int)

        @JvmStatic
        external fun listDeletedWordsJson(
            userDir: String,
            query: String,
            offset: Int,
            limit: Int,
        ): String

        @JvmStatic
        external fun restoreDeletedWordJson(
            userDir: String,
            dictName: String,
            rawCode: String,
            text: String,
        ): String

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
