package com.osfans.trime.suzu.kbd

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineExceptionHandler
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.launch
import timber.log.Timber

/** 交给引擎的事按次序一件件做。[generation] 是输入框的代次，换输入框时加一；[awaitReady] 等引擎准备好 */
internal class EngineQueue(
    private val scope: CoroutineScope,
    private val generation: () -> Int,
    private val now: () -> Long,
    private val awaitReady: suspend () -> Unit,
) {
    private class Job(val generation: Int, val sessionScoped: Boolean, val key: Boolean, val at: Long, val block: suspend () -> Unit)

    private val jobs = Channel<Job>(Channel.UNLIMITED)

    init {
        scope.launch {
            for (job in jobs) {
                if (job.sessionScoped && job.generation != generation()) continue
                try {
                    if (job.key) {
                        awaitReady()
                        // 等引擎时换了输入框：先前按的键不打到新的输入框里
                        if (job.generation != generation() && now() - job.at > STALE_KEY_MS) continue
                    }
                    job.block()
                } catch (e: CancellationException) {
                    throw e
                } catch (e: Throwable) {
                    val handler = scope.coroutineContext[CoroutineExceptionHandler]
                    if (handler != null) {
                        handler.handleException(scope.coroutineContext, e)
                    } else {
                        Timber.w(e, "InputSession: engine queue job failed")
                    }
                }
            }
        }
    }

    /** [sessionScoped]：换了输入框就不用做了。[key]：按键，引擎第一次准备词库时等它 */
    fun add(sessionScoped: Boolean = false, key: Boolean = false, block: suspend () -> Unit) {
        jobs.trySend(Job(generation(), sessionScoped, key, now(), block))
    }

    private companion object {
        const val STALE_KEY_MS = 1000L
    }
}
