// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ime.keyboard

import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive

/** 一个键管的字根。[all] 是完整字根，代表字根 [main] 排在最前面 */
data class KeyRoots(val main: List<String>, val all: List<String>) {
    companion object {
        val NONE = KeyRoots(emptyList(), emptyList())

        /** 正在用的形码方案带的键帽字根。没在用形码、方案没带时为空。输入会话随部署更新，按键绘制时直接取 */
        @Volatile
        var current: Map<Char, KeyRoots> = emptyMap()
            private set

        /** 字根最多的键有几个 */
        val most get() = current.values.maxOfOrNull { it.all.size } ?: 0

        /** 返回是否变了 */
        fun update(roots: Map<Char, KeyRoots>): Boolean {
            if (roots == current) return false
            current = roots
            return true
        }

        /** 核心给出的 [{"key":"a","main":[...],"more":[...]}] */
        fun parse(json: String): Map<Char, KeyRoots> = runCatching {
            Json.parseToJsonElement(json).jsonArray.associate { e ->
                val o = e.jsonObject
                val main = o.texts("main")
                o.getValue("key").jsonPrimitive.content.single() to KeyRoots(main, main + o.texts("more"))
            }
        }.getOrDefault(emptyMap())

        private fun JsonObject.texts(key: String) = getValue(key).jsonArray.map { it.jsonPrimitive.content }
    }
}
