// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

data class HostColors(val background: Int?, val text: Int?)

/** 取宿主配色，可能很慢、可能失败、结果可能晚于下一次切换输入框才到 */
interface HostColorSource {
    suspend fun query(editor: EditorSpec): HostColors?
}
