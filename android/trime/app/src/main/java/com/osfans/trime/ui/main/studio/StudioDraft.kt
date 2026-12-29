// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ui.main.studio

import android.graphics.Bitmap
import androidx.annotation.StringRes
import com.osfans.trime.R
import com.osfans.trime.data.prefs.AppPrefs.Keyboard.BackgroundMode
import com.osfans.trime.data.theme.ImageCrop
import com.osfans.trime.data.theme.KeyboardImage
import com.osfans.trime.data.theme.KeyboardStyle

/** 编辑器里的背景原图，记着最近一次模糊的结果 */
class StudioPicture(val bitmap: Bitmap, val isNew: Boolean) {
    /** 判断深浅用的小图，拖动时反复算也不费时 */
    private val small = KeyboardImage.render(bitmap, ImageCrop(), bitmap.height.toFloat() / bitmap.width, 96)
    private var blurred: Triple<ImageCrop, Int, Bitmap>? = null

    /** 模糊按取景后的画面算，和存下来的效果一致 */
    fun blurred(crop: ImageCrop, ratio: Float, radius: Int): Bitmap {
        blurred?.takeIf { it.first == crop && it.second == radius }?.let { return it.third }
        return KeyboardImage.blur(KeyboardImage.render(bitmap, crop, ratio, KeyboardImage.BLUR_WIDTH), radius)
            .also { blurred = Triple(crop, radius, it) }
    }

    fun isDark(crop: ImageCrop, ratio: Float) = KeyboardImage.isDark(KeyboardImage.render(small, crop, ratio, 32))
}

/** 编辑器中可点选调整的四个区域 */
enum class StudioPart { BACKGROUND, CANDIDATE, LETTER_KEYS, FUNCTIONAL_KEYS }

/** 正在编辑的主题，不可变，撤销时整份换回 */
data class StudioDraft(
    val style: KeyboardStyle,
    val picture: StudioPicture? = null,
    val crop: ImageCrop = ImageCrop(),
) {
    /** 画预览用的样式：深浅按当前取景现算 */
    fun look(ratio: Float): KeyboardStyle =
        if (style.background == BackgroundMode.IMAGE && picture != null) {
            style.copy(image = KeyboardImage.token("draft", picture.isDark(crop, ratio), crop))
        } else {
            style
        }
}

/** 撤销和重做。同一次拖动里的连续改动合成一步 */
class EditHistory<T>(initial: T) {
    private val past = ArrayDeque<T>()
    private val future = ArrayDeque<T>()
    private var gesture: Any? = null

    var current: T = initial
        private set

    val canUndo get() = past.isNotEmpty()
    val canRedo get() = future.isNotEmpty()

    /** [key] 相同的连续改动算同一步，直到 [seal]；null 总是单独一步 */
    fun edit(value: T, key: Any? = null) {
        if (value == current) return
        if (key == null || key != gesture) {
            past.addLast(current)
            if (past.size > LIMIT) past.removeFirst()
        }
        gesture = key
        future.clear()
        current = value
    }

    fun seal() {
        gesture = null
    }

    fun undo() {
        seal()
        future.addLast(current)
        current = past.removeLastOrNull() ?: return Unit.also { future.removeLast() }
    }

    fun redo() {
        seal()
        past.addLast(current)
        current = future.removeLastOrNull() ?: return Unit.also { past.removeLast() }
    }

    private companion object {
        const val LIMIT = 100
    }
}

/** 成套样式，都能用编辑器里的选项调出来 */
class StudioPreset(@StringRes val name: Int, private val back: String?, private val key: String?, private val opacity: Int, private val corner: Int) {
    fun applyTo(style: KeyboardStyle): KeyboardStyle = style.copy(
        background = if (back == null) BackgroundMode.DEFAULT else BackgroundMode.COLOR,
        backColor = back?.let(KeyboardStyle::parse) ?: style.backColor,
        keyColor = key?.let(KeyboardStyle::parse),
        functionalKeyColor = null,
        candidateColor = null,
        candidateOpacity = null,
        keyMask = false,
        keyText = null,
        functionalText = null,
        candidateText = null,
        maskOpacity = 0,
        gapColor = null,
        keyOpacity = opacity,
        corner = corner,
    )

    companion object {
        val ALL = listOf(
            StudioPreset(R.string.studio_preset_default, null, null, 100, 6),
            StudioPreset(R.string.studio_preset_mist, "#D9E3F0", "#FFFFFF", 100, 8),
            StudioPreset(R.string.studio_preset_mint, "#CFE6D8", "#F4FBF6", 90, 14),
            StudioPreset(R.string.studio_preset_sakura, "#F3DCE6", "#FFFFFF", 80, 24),
            StudioPreset(R.string.studio_preset_dusk, "#231F35", "#4A4270", 70, 12),
            StudioPreset(R.string.studio_preset_pine, "#17302A", "#2F574B", 100, 8),
            StudioPreset(R.string.studio_preset_ink, "#101114", "#2A2C31", 100, 4),
            StudioPreset(R.string.studio_preset_plain, "#EFEDE8", null, 0, 6),
        )
    }
}
