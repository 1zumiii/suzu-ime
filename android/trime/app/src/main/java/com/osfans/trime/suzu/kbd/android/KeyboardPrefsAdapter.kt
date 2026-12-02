// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd.android

import android.content.SharedPreferences
import android.os.Build
import android.os.Handler
import android.os.Looper
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.suzu.kbd.KeyboardPrefsPort

class AppPrefsKeyboardPort(
    private val prefs: AppPrefs = AppPrefs.defaultInstance(),
) : KeyboardPrefsPort {
    override val hideHint: Boolean
        get() = prefs.keyboard.hideKeyHint.getValue()

    override val hideSymbol: Boolean
        get() = prefs.keyboard.hideKeySymbol.getValue()

    override fun toggleKeyHints() {
        prefs.keyboard.toggleKeyHints()
    }

    override fun cycleColorMode() {
        val mode = prefs.keyboard.colorMode
        val modes = AppPrefs.Keyboard.ColorMode.entries
        mode.setValue(modes[(mode.getValue().ordinal + 1) % modes.size])
    }
}

class PreferenceRelay(
    private val sharedPreferences: SharedPreferences,
    private val mainHandler: Handler = Handler(Looper.getMainLooper()),
    private val onChanged: (String) -> Unit,
) : AutoCloseable {
    private val listener = SharedPreferences.OnSharedPreferenceChangeListener { _, key ->
        if (key == null) return@OnSharedPreferenceChangeListener
        if (Looper.myLooper() == mainHandler.looper) {
            onChanged(key)
        } else {
            mainHandler.post { onChanged(key) }
        }
    }

    init {
        sharedPreferences.registerOnSharedPreferenceChangeListener(listener)
    }

    override fun close() {
        sharedPreferences.unregisterOnSharedPreferenceChangeListener(listener)
    }
}

fun followHostColors(
    prefs: AppPrefs = AppPrefs.defaultInstance(),
    sdkInt: Int = Build.VERSION.SDK_INT,
): Boolean =
    sdkInt >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE &&
        prefs.keyboard.followEditorColors.getValue() &&
        prefs.keyboard.colorMode.getValue() == AppPrefs.Keyboard.ColorMode.FOLLOW_SYSTEM
