// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd.android

import android.content.Context
import androidx.core.content.edit
import com.osfans.trime.suzu.kbd.HostColorCache
import com.osfans.trime.suzu.kbd.HostColors

/** 宿主配色存进应用私有的 SharedPreferences，只记包名和两个颜色值 */
class PrefsHostColorCache(context: Context) : HostColorCache {
    private val prefs = context.getSharedPreferences("host_colors", Context.MODE_PRIVATE)
    private val memory = HostColorCache.InMemory()

    override fun get(pkg: String, night: Boolean): HostColors? {
        memory.get(pkg, night)?.let { return it }
        val raw = prefs.getString(key(pkg, night), null) ?: return null
        val parts = raw.split(',')
        if (parts.size != 2) return null
        val colors = HostColors(
            background = parts[0].toLongOrNull(16)?.toInt(),
            text = parts[1].toLongOrNull(16)?.toInt(),
        )
        if (colors.background == null && colors.text == null) return null
        memory.put(pkg, night, colors)
        return colors
    }

    override fun put(pkg: String, night: Boolean, colors: HostColors) {
        if (memory.get(pkg, night) == colors) return
        memory.put(pkg, night, colors)
        val raw = listOf(colors.background, colors.text).joinToString(",") { c ->
            c?.let { Integer.toHexString(it) } ?: ""
        }
        prefs.edit { putString(key(pkg, night), raw) }
    }

    private fun key(pkg: String, night: Boolean) = "$pkg|${if (night) "night" else "day"}"
}
