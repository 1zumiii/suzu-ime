// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd.android

import android.content.Context
import android.content.pm.PackageManager
import androidx.core.content.edit
import com.osfans.trime.data.prefs.AppPrefs.Keyboard.ColorMode

/** 手动配色与自动取色缓存分开保存。没有记录表示使用默认设置。 */
class AppColorRules(private val context: Context) {
    val prefs = context.getSharedPreferences("app_color_rules", Context.MODE_PRIVATE)

    fun dark(pkg: String): Boolean? {
        if (pkg.isBlank() || !prefs.contains(pkg)) return null
        return try {
            prefs.getBoolean(pkg, false)
        } catch (_: ClassCastException) {
            null
        }
    }

    fun effective(pkg: String, mode: ColorMode): Boolean? =
        if (mode == ColorMode.FOLLOW_SYSTEM) dark(pkg) else null

    fun set(pkg: String, dark: Boolean?) {
        if (pkg.isBlank()) return
        prefs.edit {
            if (dark == null) remove(pkg) else putBoolean(pkg, dark)
        }
    }

    fun packages() = prefs.all.filter { (pkg, value) -> pkg.isNotBlank() && value is Boolean }.keys

    fun label(pkg: String): String = try {
        val pm = context.packageManager
        pm.getApplicationLabel(pm.getApplicationInfo(pkg, 0)).toString().ifBlank { pkg }
    } catch (_: PackageManager.NameNotFoundException) {
        pkg
    }
}
