// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu

import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.withTimeoutOrNull
import java.util.concurrent.ArrayBlockingQueue
import java.util.concurrent.RejectedExecutionException
import java.util.concurrent.ThreadPoolExecutor
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicReference
import kotlin.coroutines.resume

/**
 * Binder 调用及管道读取可能不响应线程中断。让协程只等回调，超时后即使工作线程仍卡住也能返回。
 * 后端脚本必须串行，取色和权限探测各用独立的有界线程池，不积压过期请求。
 */
internal class BoundedCalls(name: String, workers: Int = 2) {
    private val pool = ThreadPoolExecutor(
        workers, workers, 30, TimeUnit.SECONDS, ArrayBlockingQueue(4),
        { task -> Thread(task, name).apply { isDaemon = true } },
    ).apply { allowCoreThreadTimeOut(true) }

    suspend fun <T> run(timeoutMs: Long, block: (track: (Process) -> Unit) -> T): Result<T>? =
        withTimeoutOrNull(timeoutMs) {
            suspendCancellableCoroutine { continuation ->
                val process = AtomicReference<Process?>()
                val task = try {
                    pool.submit {
                        if (!continuation.isActive) return@submit
                        val result = runCatching {
                            block { child ->
                                process.set(child)
                                if (!continuation.isActive) {
                                    process.getAndSet(null)?.destroy()
                                    throw InterruptedException()
                                }
                            }
                        }
                        continuation.resume(result)
                        if (result.isFailure) runCatching { process.getAndSet(null)?.destroy() }
                    }
                } catch (_: RejectedExecutionException) {
                    continuation.resume(null)
                    return@suspendCancellableCoroutine
                }
                continuation.invokeOnCancellation {
                    task.cancel(true)
                    pool.remove(task as Runnable)
                    process.getAndSet(null)?.let { child ->
                        // destroy 本身也可能调用 Binder，不能在主线程或超时线程中调用。
                        runCatching { cleanup.execute { runCatching { child.destroy() } } }
                    }
                }
            }
        }

    private companion object {
        val cleanup = ThreadPoolExecutor(
            0, 2, 10, TimeUnit.SECONDS, java.util.concurrent.SynchronousQueue(),
            { task -> Thread(task, "SuzuProcessCleanup").apply { isDaemon = true } },
        )
    }
}
