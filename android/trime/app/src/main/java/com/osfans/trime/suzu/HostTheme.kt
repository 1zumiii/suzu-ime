/* SPDX-License-Identifier: GPL-3.0-or-later */

package com.osfans.trime.suzu

import android.content.ComponentName
import android.content.Context
import android.content.res.Configuration
import android.graphics.drawable.ColorDrawable
import android.util.TypedValue
import androidx.core.graphics.ColorUtils

object HostTheme {
    data class Palette(val background: Int?, val primary: Int?)
    data class Tint(val color: Int, val strength: Float)

    data class Colors(val light: Palette?, val dark: Palette?, val task: Palette?) {
        fun tint(isDark: Boolean): Tint? {
            val declared = if (isDark) dark else light
            fun Int.matchesMode(): Boolean {
                val luminance = ColorUtils.calculateLuminance(this)
                return if (isDark) luminance < 0.25 else luminance > 0.45
            }
            return task?.background?.takeIf { it.matchesMode() }?.let { Tint(it, 0.65f) }
                ?: declared?.background?.takeIf { it.matchesMode() }?.let { Tint(it, 0.55f) }
                ?: (task?.primary ?: declared?.primary)?.let { Tint(it, 0.18f) }
        }
    }

    fun resolve(context: Context, pkg: String, component: String?, task: Palette?): Colors {
        val packageContext = runCatching { context.createPackageContext(pkg, 0) }.getOrNull()
            ?: return Colors(null, null, task)
        val activityTheme = ComponentName.unflattenFromString(component.orEmpty())?.let { name ->
            runCatching { context.packageManager.getActivityInfo(name, 0).themeResource }.getOrNull()
        }
        val style = activityTheme?.takeIf { it != 0 } ?: packageContext.applicationInfo.theme
        if (style == 0) return Colors(null, null, task)

        fun readPalette(nightMode: Int): Palette? = runCatching {
            val config = Configuration().apply { uiMode = nightMode }
            val resources = packageContext.createConfigurationContext(config).resources
            val theme = resources.newTheme()
            theme.applyStyle(style, true)
            fun color(attr: Int): Int? {
                val value = TypedValue()
                if (attr == 0 || !theme.resolveAttribute(attr, value, true)) return null
                val resolved = when {
                    value.type in TypedValue.TYPE_FIRST_COLOR_INT..TypedValue.TYPE_LAST_COLOR_INT -> value.data
                    value.resourceId == 0 -> null
                    else -> runCatching { resources.getColorStateList(value.resourceId, theme).defaultColor }.getOrNull()
                        ?: runCatching { (resources.getDrawable(value.resourceId, theme) as? ColorDrawable)?.color }.getOrNull()
                }
                return resolved?.takeIf { it ushr 24 == 255 }
            }
            fun color(name: String) = color(resources.getIdentifier(name, "attr", pkg))

            Palette(
                background = color("colorSurface")
                    ?: color(android.R.attr.colorBackground)
                    ?: color(android.R.attr.windowBackground)
                    ?: color("colorSurfaceContainer"),
                primary = color("colorPrimary")
                    ?: color(android.R.attr.colorPrimary)
                    ?: color(android.R.attr.statusBarColor)
                    ?: color("colorAccent")
                    ?: color(android.R.attr.colorAccent),
            )
        }.getOrNull()

        return Colors(readPalette(Configuration.UI_MODE_NIGHT_NO), readPalette(Configuration.UI_MODE_NIGHT_YES), task)
    }
}
