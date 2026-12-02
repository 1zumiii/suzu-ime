// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

fun interface Clock {
    fun uptimeMillis(): Long
}

enum class Effect {
    VIEW_CREATE,
    VIEW_ATTACH,
    VIEW_DETACH,
    PALETTE_APPLY,
    VISUAL_APPLY,
    PAGE_APPLY,
    KEYS_REDRAW,
    COMPOSITION_APPLY,
    OPTIONS_APPLY,
    ENGINE_CLEAR,
    ENGINE_OPTION,
    HOST_TEXT_READ,
}

/** 生产代码在副作用发生处调用，发布版用 NoOp */
fun interface EffectLog {
    fun record(effect: Effect, detail: String)

    companion object {
        val NoOp = EffectLog { _, _ -> }
    }
}
