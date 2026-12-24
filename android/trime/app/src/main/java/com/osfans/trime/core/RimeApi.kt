/*
 * SPDX-FileCopyrightText: 2015 - 2025 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.core

import kotlinx.coroutines.flow.SharedFlow

interface RimeApi {
    val messageFlow: SharedFlow<RimeMessage<*>>

    val isReady: Boolean

    /** 等引擎第一次准备好词库（或没能准备好）。已经好了时马上返回 */
    suspend fun awaitPrepared()

    val schemaCached: RimeSchema

    val statusCached: StatusProto

    val compositionCached: CompositionProto

    val hasMenu: Boolean

    val paging: Boolean

    suspend fun deploy(rebuildIndex: Boolean = false)

    suspend fun syncUserData(): Boolean

    suspend fun processKey(
        value: Int,
        modifiers: UInt = 0u,
        isVirtual: Boolean = true,
    ): Boolean

    suspend fun processKey(
        value: KeyValue,
        modifiers: KeyModifiers,
        isVirtual: Boolean = true,
    ): Boolean

    suspend fun simulateKeySequence(
        sequence: String,
    ): Boolean

    /** [idx] 从整列候选的第一个算起，不限于当前页 */
    suspend fun selectCandidate(idx: Int): Boolean

    suspend fun deleteCandidate(idx: Int): Boolean

    /** 候选的置顶（pin，已置顶时取消）、隐藏（hide）、降频（reduce），与桌面快捷键相同 */
    suspend fun candidateAction(idx: Int, action: String): Boolean

    suspend fun changeCandidatePage(backward: Boolean): Boolean

    suspend fun moveCursorPos(position: Int)

    suspend fun currentSchema(): RimeSchema

    suspend fun commitComposition(): Boolean

    suspend fun clearComposition()

    suspend fun getRawInput(): String

    suspend fun setRuntimeOption(
        option: String,
        value: Boolean,
    )

    suspend fun getRuntimeOption(option: String): Boolean

    suspend fun setNullInputType(value: Boolean)

    suspend fun getCandidates(
        startIndex: Int,
        limit: Int,
    ): Array<CandidateProto>

    /** 宿主发生组字外编辑（1=退格，2=删除，3=光标跳动/切输入框等），令语义上文失效 */
    suspend fun notifyHostEdit(kind: Int, count: Int = 1)

    /** 查询用户词库与强制删词表里的已删除词条（返回 JSON） */
    suspend fun listDeletedWords(query: String, offset: Int, limit: Int): String

    /** 精确恢复一条已删除词条（返回 JSON） */
    suspend fun restoreDeletedWord(dict: String, rawCode: String, text: String): String

    /**
     * 动态个人词汇（返回 JSON）。[from]、[to] 是 20261224 这样的整数，含两端，0 为不限，不知道日期的算作第 0 天；
     * [byCount] 为 true 时按学习次数排，否则按最近学习排
     */
    suspend fun listPhrases(query: String, from: Int, to: Int, byCount: Boolean, offset: Int, limit: Int): String

    /** 删除若干条，每行一条“code<Tab>text”，以后也不再学。返回删掉几条，失败为 -1；下同 */
    suspend fun removePhrases(items: String): Int

    /** 删除符合条件的全部，[keep] 里的除外（格式同上） */
    suspend fun removePhrasesMatching(query: String, from: Int, to: Int, keep: String): Int

    /** 全部清空，之后重新学起 */
    suspend fun clearPhrases(): Boolean

    /** 执行 block，并返回执行期间 Rime 发出的全部消息，按发出顺序排列 */
    suspend fun <T> withMessageCapture(block: suspend RimeApi.() -> T): Pair<T, List<RimeMessage<*>>>
}
