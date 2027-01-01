/*
 * SPDX-FileCopyrightText: 2015 - 2025 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.data.prefs

import com.osfans.trime.util.isNightMode
import com.osfans.trime.data.theme.KeyboardStyle
import android.content.res.Resources
import android.content.Context
import android.content.SharedPreferences
import android.os.Build
import androidx.annotation.Keep
import androidx.annotation.RequiresApi
import androidx.core.content.edit
import androidx.preference.PreferenceManager
import com.osfans.trime.R
import com.osfans.trime.ime.candidates.compact.CompactCandidateMode
import com.osfans.trime.ime.core.InlinePreeditMode
import com.osfans.trime.util.InputMethodUtils
import com.osfans.trime.util.appContext
import java.lang.ref.WeakReference

/**
 * Helper class for an organized access to the shared preferences.
 */
class AppPrefs(
    private val shared: SharedPreferences,
) {
    private val applicationContext: WeakReference<Context> = WeakReference(appContext)

    private val providers = mutableListOf<PreferenceDelegateProvider>()

    fun <T : PreferenceDelegateProvider> registerProvider(providerF: (SharedPreferences) -> T): T {
        val provider = providerF(shared)
        providers.add(provider)
        return provider
    }

    private fun <T : PreferenceDelegateProvider> T.register() = this.apply {
        registerProvider { this }
    }

    val internal = Internal(shared)
    val general = General(shared).register()
    val keyboard = Keyboard(shared).register()
    val clipboard = Clipboard(shared).register()
    val advanced = Advanced(shared).register()

    @Keep
    private val onSharedPreferenceChangeListener =
        SharedPreferences.OnSharedPreferenceChangeListener { _, key ->
            if (key == null) return@OnSharedPreferenceChangeListener
            providers.forEach {
                it.notifyChange(key)
            }
        }

    companion object {
        private var defaultInstance: AppPrefs? = null

        fun initDefault(sharedPreferences: SharedPreferences): AppPrefs {
            val instance = AppPrefs(sharedPreferences)
            instance.keyboard.migrateKeyBackground()
            defaultInstance = instance
            sharedPreferences.registerOnSharedPreferenceChangeListener(
                defaultInstance().onSharedPreferenceChangeListener,
            )
            return instance
        }

        fun defaultInstance(): AppPrefs = defaultInstance
            ?: throw UninitializedPropertyAccessException(
                """
                    Default preferences not initialized! Make sure to call initDefault()
                    before accessing the default preferences.
                """.trimIndent(),
            )
    }

    class Internal(
        shared: SharedPreferences,
    ) : PreferenceDelegateOwner(shared) {
        companion object {
            const val PID = "general__pid"
        }

        val pid = int(PID, 0)
    }

    class General(
        shared: SharedPreferences,
    ) : PreferenceDelegateOwner(shared, R.string.general) {
        companion object {
            const val INLINE_PREEDIT_MODE = "inline_preedit_mode"
            const val ASCII_SWITCH_TIPS = "ascii_switch_tips"
            const val INLINE_SUGGESTIONS = "inline_suggestions"
        }

        val inlinePreeditMode = enum(R.string.inline_preedit_mode, INLINE_PREEDIT_MODE, InlinePreeditMode.DISABLE)
        val asciiSwitchTips = switch(R.string.ascii_switch_tips, ASCII_SWITCH_TIPS, true)
        val inlineSuggestions = switch(R.string.inline_suggestions, INLINE_SUGGESTIONS, true)

    }

    /**
     *  Wrapper class of keyboard settings.
     */
    class Keyboard(
        shared: SharedPreferences,
    ) : PreferenceDelegateOwner(shared, R.string.virtual_keyboard) {
        companion object {
            const val LANDSCAPE_MODE = "keyboard_landscape_mode"

            const val HIDE_INPUT_BAR = "hide_input_bar"
            const val TOOLBAR_KEYS = "toolbar_keys"
            const val HIDE_KEY_SYMBOL = "hide_key_symbol"
            const val HIDE_KEY_HINT = "hide_key_hint"
            const val KEY_ROOTS = "key_roots"
            const val COLOR_MODE = "color_mode"
            const val FOLLOW_EDITOR_COLORS = "follow_editor_colors"
            /** 旧的“按键背景”开关，已并入按键不透明度，只用来读旧设置和旧备份 */
            const val LEGACY_KEY_BACKGROUND = "key_background"
            const val BACKGROUND_MODE = "keyboard_background_mode"
            const val BACKGROUND_COLOR = "keyboard_background_color"
            const val BACKGROUND_IMAGE = "keyboard_background_image"
            const val BACKGROUND_DIM = "keyboard_background_dim"
            const val BACKGROUND_BLUR = "keyboard_background_blur"
            const val KEY_CORNER = "key_corner_radius"
            const val KEY_OPACITY = "key_opacity"
            const val KEY_COLOR = "key_color"
            const val FUNCTIONAL_KEY_COLOR = "functional_key_color"
            const val CANDIDATE_COLOR = "candidate_bar_color"
            const val CANDIDATE_OPACITY = "candidate_bar_opacity"
            const val BACKGROUND_DIM_COLOR = "keyboard_background_dim_color"
            const val MASK_OPACITY = "keyboard_mask_key_opacity"
            const val KEY_TEXT_COLOR = "key_text_color"
            const val FUNCTIONAL_TEXT_COLOR = "functional_key_text_color"
            const val CANDIDATE_TEXT_COLOR = "candidate_text_color"
            const val KEY_MASK = "keyboard_background_key_mask"
            const val GAP_COLOR = "keyboard_background_gap_color"
            const val CHIP_COLOR = "candidate_chip_color"
            const val CHIP_OPACITY = "candidate_chip_opacity"
            const val CHIP_CORNER = "candidate_chip_corner"
            const val CHIP_STROKE = "candidate_chip_stroke"
            const val CHIP_STROKE_COLOR = "candidate_chip_stroke_color"
            const val USER_PRESETS = "keyboard_user_presets"
            const val ACTIVE_PRESET = "keyboard_active_preset"
            const val KEYBOARD_HEIGHT = "keyboard_height"
            const val KEY_VERTICAL_GAP = "key_vertical_gap"

            const val SOUND_ON_KEYPRESS = "sound_on_keypress"
            const val KEY_SOUND_VOLUME = "sound_volume"
            const val USE_CUSTOM_SOUND_EFFECT = "custom_sound_effect_enabled"
            const val CUSTOM_SOUND_EFFECT = "custom_sound_effect_name"
            const val VIBRATE_ON_KEY_PRESS = "vibrate_on_key_press"
            const val VIBRATE_ON_KEY_RELEASE = "vibrate_on_key_release"
            const val VIBRATE_ON_KEY_REPEAT = "vibrate_on_key_repeat"
            const val VIBRATION_DURATION = "vibration_duration"
            const val VIBRATION_AMPLITUDE = "vibration_amplitude"
            const val SPEAK_ON_KEYPRESS = "speak_on_keypress"
            const val SPEAK_ON_COMMIT = "speak_on_commit"
            const val POPUP_ON_KEY_PRESS = "show_key_popup"
            const val SWIPE_TRAVEL = "key_swipe_travel"
            const val LONG_PRESS_TIMEOUT = "key_long_press_timeout"
            const val REPEAT_INTERVAL = "key_repeat_interval"
            const val DOUBLE_TAP_TIMEOUT = "key_double_tap_timeout"
            const val SLIDE_STEP_SIZE = "key_slide_step_size"

            const val HOOK_CTRL_A = "hook_ctrl_a"
            const val HOOK_CTRL_CV = "hook_ctrl_cv"
            const val HOOK_CTRL_ZY = "hook_ctrl_zy"

            const val MAX_SPAN_COUNT = "max_span_count"
            const val MAX_SPAN_COUNT_LANDSCAPE = "max_span_count_landscape"
            const val HORIZONTAL_CANDIDATE_MODE = "horizontal_candidate_mode"
        }

        enum class LandscapeMode(override val stringRes: Int) : PreferenceDelegateEnum {
            NEVER(R.string.never),
            LANDSCAPE(R.string.landscape_only),
            WIDE(R.string.wide_or_landscape),
            ALWAYS(R.string.always),
        }

        val landscapeMode = enum(R.string.enable_landscape_mode, LANDSCAPE_MODE, LandscapeMode.NEVER)

        val hideInputBar = switch(R.string.hide_input_bar, HIDE_INPUT_BAR, false)

        /** 候选栏功能键的顺序和显示与否，见 ToolbarKeys */
        val toolbarKeys = string(TOOLBAR_KEYS, "")
        enum class ColorMode(
            override val stringRes: Int,
        ) : PreferenceDelegateEnum {
            FOLLOW_SYSTEM(R.string.color_mode_follow_system),
            LIGHT(R.string.color_mode_light),
            DARK(R.string.color_mode_dark),
        }

        /** 设置页里是“跟随系统深浅色”的开关，关掉时固定成系统当时的深浅；键盘菜单里三种都能选 */
        val colorMode = enum(COLOR_MODE, ColorMode.FOLLOW_SYSTEM).apply {
            register()
            PreferenceDelegateUi.Toggle(
                R.string.follow_system_colors,
                COLOR_MODE,
                isOn = { getValue() == ColorMode.FOLLOW_SYSTEM },
                onSet = { on ->
                    val fixed = if (Resources.getSystem().configuration.isNightMode()) ColorMode.DARK else ColorMode.LIGHT
                    setValue(if (on) ColorMode.FOLLOW_SYSTEM else fixed)
                },
                summaryOn = {
                    when (getValue()) {
                        ColorMode.FOLLOW_SYSTEM -> null
                        ColorMode.LIGHT -> R.string.color_mode_fixed_light
                        ColorMode.DARK -> R.string.color_mode_fixed_dark
                    }
                },
                enableUiOn = { !themeDecidesColors },
            ).registerUi()
        }

        /** 键盘主题用了自定义背景，深浅由背景决定，跟随系统、跟随应用和单个应用的固定配色都不起作用 */
        val themeDecidesColors: Boolean get() = KeyboardStyle.from(this).forcedDark != null

        /** 跟随应用深浅色用不了的原因，能用时为 null */
        private val followEditorColorsBlocker: () -> Int? = {
            when {
                Build.VERSION.SDK_INT < Build.VERSION_CODES.UPSIDE_DOWN_CAKE -> R.string.follow_editor_colors_unsupported
                (shared.getString(COLOR_MODE, null) ?: ColorMode.FOLLOW_SYSTEM.name) != ColorMode.FOLLOW_SYSTEM.name ->
                    R.string.follow_editor_colors_needs_follow_system
                else -> null
            }
        }

        val followEditorColors = switch(
            R.string.follow_editor_colors,
            FOLLOW_EDITOR_COLORS,
            false,
            enableUiOn = { followEditorColorsBlocker() == null && !themeDecidesColors },
            summaryOn = { followEditorColorsBlocker() ?: R.string.follow_editor_colors_summary },
        )

        // 键盘主题：都在键盘主题编辑器里改，设置页不单列。取值范围见 KeyboardStyle
        enum class BackgroundMode { DEFAULT, COLOR, IMAGE }

        val backgroundMode = enum(BACKGROUND_MODE, BackgroundMode.DEFAULT).apply { register() }

        /** 颜色写作 #RRGGBB */
        val backgroundColor = string(BACKGROUND_COLOR, "#D9E3F0")

        /** 背景图的标记，没选过图时为空，见 KeyboardImage */
        val backgroundImage = string(BACKGROUND_IMAGE, "")
        val backgroundDim = int(BACKGROUND_DIM, 20)
        val backgroundBlur = int(BACKGROUND_BLUR, 0)

        val keyCorner = int(KEY_CORNER, 6)

        /** 按键底色的不透明度，0 是无键帽的样式 */
        val keyOpacity = int(KEY_OPACITY, 100)

        /** 按键底色，空的用内置颜色 */
        val keyColor = string(KEY_COLOR, "")

        /** 功能键底色，空的跟随字母键自动加深或用内置颜色 */
        val functionalKeyColor = string(FUNCTIONAL_KEY_COLOR, "")

        /** 候选栏底色，空的沿用内置或透明 */
        val candidateColor = string(CANDIDATE_COLOR, "")

        /** 候选栏底色的不透明度，-1 是没设过：内置背景不透明，自定义背景全透明 */
        val candidateOpacity = int(CANDIDATE_OPACITY, -1)

        /** 遮罩的颜色，空的按图片深浅自动取黑或白 */
        val backgroundDimColor = string(BACKGROUND_DIM_COLOR, "")

        /** 图片只在按键上时按键底色的不透明度，和平时的 [keyOpacity] 分开记 */
        val maskOpacity = int(MASK_OPACITY, 0)

        /** 文字颜色，空的按底色深浅自动取；功能键空的跟随字母键 */
        val keyTextColor = string(KEY_TEXT_COLOR, "")
        val functionalTextColor = string(FUNCTIONAL_TEXT_COLOR, "")
        val candidateTextColor = string(CANDIDATE_TEXT_COLOR, "")

        /** 背景图只透过按键显示 */
        val keyMask = bool(KEY_MASK, false)

        /** 图片只在按键上时按键之间的底色，空的用内置颜色 */
        val gapColor = string(GAP_COLOR, "")

        /** 每个候选词的底色、圆角和描边，单位 dp。底色空的用按键底色，描边颜色空的跟随候选文字 */
        val chipColor = string(CHIP_COLOR, "")
        val chipOpacity = int(CHIP_OPACITY, 0)
        val chipCorner = int(CHIP_CORNER, 8)
        val chipStroke = int(CHIP_STROKE, 0)
        val chipStrokeColor = string(CHIP_STROKE_COLOR, "")

        /** 用户自己的预设和正在用的那个，见 KeyboardPresets */
        val userPresets = string(USER_PRESETS, "")
        val activePreset = string(ACTIVE_PRESET, "")

        internal fun migrateKeyBackground() {
            if (!sharedPreferences.contains(LEGACY_KEY_BACKGROUND)) return
            val off = runCatching { !sharedPreferences.getBoolean(LEGACY_KEY_BACKGROUND, true) }.getOrDefault(false)
            sharedPreferences.edit {
                if (off && !sharedPreferences.contains(KEY_OPACITY)) putInt(KEY_OPACITY, 0)
                remove(LEGACY_KEY_BACKGROUND)
            }
        }

        /** 竖屏时键盘区的高度，单位 dp。横屏用主题里的固定高度 */
        val keyboardHeight = int(R.string.keyboard_height, KEYBOARD_HEIGHT, 245, 180, 320, "dp", step = 5)

        /** 上下相邻两行按键之间的空隙，单位 dp。键盘总高度不变，空隙越小键帽越高 */
        val keyVerticalGap = int(R.string.key_vertical_gap, KEY_VERTICAL_GAP, 12, 0, 24, "dp")

        val hideKeySymbol = switch(R.string.hide_key_symbol, HIDE_KEY_SYMBOL, false)
        val hideKeyHint = switch(R.string.hide_key_hint, HIDE_KEY_HINT, false)

        /** 形码键帽上标不标字根。在“输入方式”里按方案显示，键盘设置页不列 */
        enum class KeyRootsStyle(override val stringRes: Int) : PreferenceDelegateEnum {
            LETTER(R.string.suzu_key_roots_letter),
            MAIN(R.string.suzu_key_roots_main),
            ALL(R.string.suzu_key_roots_all),
        }

        val keyRoots = enum(KEY_ROOTS, KeyRootsStyle.LETTER).apply { register() }

        fun toggleKeyHints() {
            val hideSymbol = !hideKeySymbol.getValue()
            val hideHint = !hideKeyHint.getValue()
            sharedPreferences.edit {
                putBoolean(HIDE_KEY_SYMBOL, hideSymbol)
                putBoolean(HIDE_KEY_HINT, hideHint)
            }
        }

        val soundOnKeyPress = switch(R.string.sound_on_keypress, SOUND_ON_KEYPRESS, false)
        val soundVolume = int(
            R.string.sound_volume,
            KEY_SOUND_VOLUME,
            10,
            0,
            100,
            "%",
            defaultLabel = R.string.system_default,
        ) { soundOnKeyPress.getValue() }

        val useCustomSoundEffect = switch(
            R.string.custom_sound_effect_enabled,
            USE_CUSTOM_SOUND_EFFECT,
            false,
        ) { soundOnKeyPress.getValue() }
        val customSoundEffect = string(
            R.string.custom_sound_effect_name,
            CUSTOM_SOUND_EFFECT,
            "",
        ) { soundOnKeyPress.getValue() && useCustomSoundEffect.getValue() }

        val vibrateOnKeyPress = switch(R.string.vibrate_on_key_press, VIBRATE_ON_KEY_PRESS, false)
        val vibrateOnKeyRelease = switch(
            R.string.vibrate_on_key_release,
            VIBRATE_ON_KEY_RELEASE,
            false,
        ) { vibrateOnKeyPress.getValue() }

        val vibrateOnKeyRepeat = switch(
            R.string.vibrate_on_key_repeat,
            VIBRATE_ON_KEY_REPEAT,
            false,
        ) { vibrateOnKeyPress.getValue() }

        val vibrationDuration = int(
            R.string.vibration_duration,
            VIBRATION_DURATION,
            0,
            0,
            100,
            "ms",
            defaultLabel = R.string.system_default,
        ) { vibrateOnKeyPress.getValue() }

        val vibrationAmplitude = int(
            R.string.vibration_amplitude,
            VIBRATION_AMPLITUDE,
            0,
            0,
            255,
            defaultLabel = R.string.system_default,
        ) { vibrateOnKeyPress.getValue() }

        val speakOnKeyPress = switch(R.string.speak_on_keypress, SPEAK_ON_KEYPRESS, false)
        val speakOnCommit = switch(R.string.speak_on_commit, SPEAK_ON_COMMIT, false)
        val popupOnKeyPress = switch(R.string.popup_on_key_press, POPUP_ON_KEY_PRESS, false)
        val swipeTravel = int(
            R.string.key_swipe_travel,
            SWIPE_TRAVEL,
            60,
            0,
            400,
            "dp",
            10,
            R.string.disable,
            useMinAsDefault = true,
        )

        val longPressTimeout = int(
            R.string.key_long_press_timeout,
            LONG_PRESS_TIMEOUT,
            300,
            100,
            1000,
            "ms",
            10,
        )

        val repeatInterval = int(
            R.string.key_repeat_interval,
            REPEAT_INTERVAL,
            30,
            10,
            100,
            "ms",
            10,
        )

        val doubleTapTimeout = int(
            R.string.key_double_tap_timeout,
            DOUBLE_TAP_TIMEOUT,
            300,
            100,
            1000,
            "ms",
            10,
        )

        val slideStepSize = int(
            R.string.key_slide_step_size,
            SLIDE_STEP_SIZE,
            24,
            1,
            100,
            "dp",
        )

        val horizontalCandidateMode = enum(R.string.horizontal_candidate_style, HORIZONTAL_CANDIDATE_MODE, CompactCandidateMode.NEVER_FILL)

        val maxSpanCount = int(
            R.string.max_span_count,
            MAX_SPAN_COUNT,
            6,
            1,
            10,
            enableUiOn = {
                shared.getString(HORIZONTAL_CANDIDATE_MODE, null) ==
                    CompactCandidateMode.AUTO_FILL.name
            },
        )

        val maxSpanCountLandscape = int(
            R.string.max_span_count_landscape,
            MAX_SPAN_COUNT_LANDSCAPE,
            8,
            4,
            12,
            enableUiOn = {
                shared.getString(HORIZONTAL_CANDIDATE_MODE, null) ==
                    CompactCandidateMode.AUTO_FILL.name
            },
        )

        val hookCtrlA = switch(R.string.hook_ctrl_a, HOOK_CTRL_A, false)
        val hookCtrlCV = switch(R.string.hook_ctrl_cv, HOOK_CTRL_CV, false)
        val hookCtrlZY = switch(R.string.hook_ctrl_zy, HOOK_CTRL_ZY, false)
    }

    class Clipboard(
        shared: SharedPreferences,
    ) : PreferenceDelegateOwner(shared, R.string.clipboard) {
        companion object {
            const val CLIPBOARD_LISTENING = "clipboard_listening"
            const val CLIPBOARD_LIMIT = "clipboard_clipboard_limit"
            const val CLIPBOARD_COMPARE_RULES = "clipboard_clipboard_compare"
            const val CLIPBOARD_OUTPUT_RULES = "clipboard_clipboard_output"
            const val CLIPBOARD_SUGGESTION = "clipboard_suggestion"
            const val CLIPBOARD_SUGGESTION_TIMEOUT = "clipboard_suggestion_timeout"
            const val CLIPBOARD_RETURN_AFTER_PASTE = "clipboard_return_after_paste"
        }
        val clipboardListening = switch(R.string.clipboard_listening, CLIPBOARD_LISTENING, true)
        val clipboardLimit = int(
            R.string.clipboard_limit,
            CLIPBOARD_LIMIT,
            10,
        ) { clipboardListening.getValue() }
        val clipboardCompareRules = editText(
            R.string.clipboard_compare_rules,
            CLIPBOARD_COMPARE_RULES,
            "",
            R.string.a_regular_expression_per_line,
        ) { clipboardListening.getValue() }
        val clipboardOutputRules = editText(
            R.string.clipboard_output_rules,
            CLIPBOARD_OUTPUT_RULES,
            "",
            R.string.a_regular_expression_per_line,
        ) { clipboardListening.getValue() }
        val clipboardSuggestion = switch(
            R.string.clipboard_suggestion,
            CLIPBOARD_SUGGESTION,
            true,
        ) { clipboardListening.getValue() }
        val clipboardSuggestionTimeout = int(
            R.string.clipboard_suggestion_timeout,
            CLIPBOARD_SUGGESTION_TIMEOUT,
            20,
            0,
            100,
            "s",
        ) { clipboardListening.getValue() && clipboardSuggestion.getValue() }
        val clipboardReturnAfterPaste = switch(
            R.string.clipboard_return_after_paste,
            CLIPBOARD_RETURN_AFTER_PASTE,
            true,
        ) { clipboardListening.getValue() }
    }

    class Advanced(
        shared: SharedPreferences,
    ) : PreferenceDelegateOwner(shared, R.string.advanced) {
        companion object {
            const val SHOW_APP_ICON = "show_app_icon"
            const val IGNORE_SYSTEM_GESTURE_INSETS = "ignore_system_gesture_insets"
        }

        val showAppIcon = switch(
            R.string.show_app_icon,
            SHOW_APP_ICON,
            true,
            R.string.only_available_on_some_roms,
        )
        val ignoreSystemGestureInsets = switch(
            R.string.ignore_system_gesture_insets,
            IGNORE_SYSTEM_GESTURE_INSETS,
            false,
        )
    }

    @RequiresApi(Build.VERSION_CODES.N)
    fun syncToDeviceEncryptedStorage() {
        val ctx = appContext.createDeviceProtectedStorageContext()
        val sp = PreferenceManager.getDefaultSharedPreferences(ctx)
        sp.edit {
            listOf(
                keyboard,
                clipboard,
            ).forEach { category ->
                category.preferenceDelegates.forEach {
                    it.value.putValueTo(this@edit)
                }
            }
        }
    }
}
