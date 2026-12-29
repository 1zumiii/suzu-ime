// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ui.main.studio

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import androidx.annotation.StringRes
import androidx.core.graphics.createBitmap
import com.osfans.trime.R
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.prefs.AppPrefs.Keyboard.BackgroundMode
import com.osfans.trime.data.theme.ImageCrop
import com.osfans.trime.data.theme.KeyboardImage
import com.osfans.trime.data.theme.KeyboardPresets
import com.osfans.trime.data.theme.KeyboardStyle
import com.osfans.trime.data.theme.UserPreset
import com.osfans.trime.suzu.settings.PleromaPageDrawable
import java.io.File
import kotlin.math.roundToInt

/** 编辑器里的背景原图，记着最近一次模糊的结果。[source] 是它所在的文件，刚从相册选的为空；[preset] 是自带这张图的内置预设 */
class StudioPicture(val bitmap: Bitmap, val source: File?, val preset: String? = null) {
    companion object {
        fun read(source: File): StudioPicture? = BitmapFactory.decodeFile(source.path)?.let { StudioPicture(it, source) }
    }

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
    /** 从哪个预设改起，见 [StudioPreset.id] 和 [UserPreset.id] */
    val preset: String = KeyboardPresets.NONE,
) {
    /** 画预览用的样式：深浅按当前取景现算 */
    fun look(ratio: Float): KeyboardStyle =
        if (style.background == BackgroundMode.IMAGE && picture != null) {
            style.copy(image = KeyboardImage.token("draft", picture.isDark(crop, ratio), crop))
        } else {
            style
        }

    /** 两份草稿画出来是否一样 */
    fun looksLike(other: StudioDraft): Boolean = style.visible() == other.style.visible() &&
        (style.background != BackgroundMode.IMAGE || (crop == other.crop && samePicture(other.picture)))

    fun looksLike(preset: UserPreset): Boolean = style.visible() == preset.style.visible() &&
        (style.background != BackgroundMode.IMAGE ||
            (crop == KeyboardImage.crop(preset.style.image) && picture?.source == KeyboardPresets.picture(preset.id)))

    fun looksLike(preset: StudioPreset): Boolean = style.visible() == preset.applyTo(style).visible() &&
        (!preset.starry || (crop == ImageCrop() && picture?.preset == preset.id))

    private fun samePicture(other: StudioPicture?) = picture === other ||
        (picture?.preset != null && picture.preset == other?.preset) || (picture?.source != null && picture.source == other?.source)

    companion object {
        /**
         * 从键盘现在的外观开始编辑，并认出它属于哪个预设。备份导入等会绕过编辑器改外观，所以记录对不上时按外观重新找。
         * 还没有自己的预设时，先前调好的外观以 [name] 为名存成第一个。
         */
        fun open(prefs: AppPrefs.Keyboard, name: String): StudioDraft {
            val style = KeyboardStyle.from(prefs)
            val crop = KeyboardImage.crop(style.image)
            val users = KeyboardPresets.all(prefs)
            val active = prefs.activePreset.getValue()
            val image = style.background == BackgroundMode.IMAGE
            val plain = StudioDraft(style, crop = crop)
            fun same(preset: UserPreset) = style.visible() == preset.style.visible() &&
                (!image || (crop == KeyboardImage.crop(preset.style.image) && KeyboardPresets.picture(preset.id).exists()))
            val builtin = StudioPreset.ALL.filter { plain.looksLike(it) }
            // 带图的内置预设光看外观认不出图，以记录为准
            val starry = StudioPreset.ALL.find { it.starry && it.id == active && image && crop == ImageCrop() && style.visible() == it.applyTo(style).visible() }
            val id = users.find { it.id == active && same(it) }?.id
                ?: starry?.id
                ?: builtin.find { it.id == active }?.id
                ?: builtin.firstOrNull()?.id
                // 两张图取景可能相同，光看外观分不出是哪个预设
                ?: users.find { !image && same(it) }?.id
                ?: (if (users.isEmpty() && active != KeyboardPresets.NONE) KeyboardPresets.adopt(prefs, name)?.id else null)
                ?: KeyboardPresets.NONE
            val source = KeyboardPresets.picture(id).takeIf { image && it.exists() } ?: KeyboardImage.originalSource()
            val picture = source?.let(StudioPicture::read)
            return plain.copy(picture = if (starry != null && id == starry.id) picture?.let { StudioPicture(it.bitmap, it.source, id) } else picture, preset = id)
        }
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

/** 成套样式，都能用编辑器里的选项调出来。[starry] 的背景是设置界面那张星图 */
class StudioPreset(
    key: String,
    @StringRes val name: Int,
    private val back: String?,
    private val keyColor: String?,
    private val opacity: Int,
    private val corner: Int,
    val starry: Boolean = false,
) {
    val id = "builtin:$key"

    fun applyTo(style: KeyboardStyle): KeyboardStyle = style.copy(
        background = when {
            starry -> BackgroundMode.IMAGE
            back == null -> BackgroundMode.DEFAULT
            else -> BackgroundMode.COLOR
        },
        image = if (starry) KeyboardImage.token(id, true, ImageCrop()) else style.image,
        dim = if (starry) 2 else style.dim,
        dimTint = if (starry) KeyboardStyle.parse("#42403F") else style.dimTint,
        blur = if (starry) 0 else style.blur,
        backColor = back?.let(KeyboardStyle::parse) ?: style.backColor,
        keyColor = keyColor?.let(KeyboardStyle::parse),
        functionalKeyColor = null,
        candidateColor = null,
        candidateOpacity = null,
        keyMask = false,
        keyText = null,
        functionalText = null,
        candidateText = null,
        chipColor = null,
        chipOpacity = 0,
        chipCorner = 8,
        chipStroke = 0,
        chipStrokeColor = null,
        maskOpacity = 0,
        gapColor = null,
        keyOpacity = opacity,
        corner = corner,
    )

    /** 自带的背景图，按键盘的高宽比 [ratio] 画；没有时返回 null */
    fun picture(context: Context, ratio: Float): StudioPicture? {
        if (!starry) return null
        val width = context.resources.displayMetrics.run { minOf(widthPixels, heightPixels) }
        val bitmap = createBitmap(width, (width * ratio).roundToInt())
        PleromaPageDrawable(context, twinkle = false).apply {
            setBounds(0, 0, bitmap.width, bitmap.height)
            draw(Canvas(bitmap))
        }
        return StudioPicture(bitmap, source = null, preset = id)
    }

    companion object {
        /** 新装的默认外观。只在第一次启动、还没有任何设置时调用；图片存不下就留着内置外观 */
        fun applyToNewInstall(context: Context, prefs: AppPrefs.Keyboard) {
            val preset = ALL.first { it.starry }
            val screen = context.resources.displayMetrics.run { minOf(widthPixels, heightPixels) / density }
            val ratio = (prefs.keyboardHeight.getValue() + BAR_DP + FOOT_DP) / screen
            val picture = preset.picture(context, ratio) ?: return
            val token = KeyboardImage.save(picture.bitmap, ImageCrop(), ratio, isNew = true) ?: return
            preset.applyTo(KeyboardStyle.from(prefs)).copy(image = token).save(prefs)
            prefs.activePreset.setValue(preset.id)
        }

        val ALL = listOf(
            StudioPreset("default", R.string.studio_preset_default, null, null, 100, 6),
            StudioPreset("mist", R.string.studio_preset_mist, "#D9E3F0", "#FFFFFF", 100, 8),
            StudioPreset("mint", R.string.studio_preset_mint, "#CFE6D8", "#F4FBF6", 90, 14),
            StudioPreset("sakura", R.string.studio_preset_sakura, "#F3DCE6", "#FFFFFF", 80, 24),
            StudioPreset("dusk", R.string.studio_preset_dusk, "#231F35", "#4A4270", 70, 12),
            StudioPreset("pleroma", R.string.studio_preset_pleroma, "#1F1F22", "#403C45", 36, 10, starry = true),
            StudioPreset("ink", R.string.studio_preset_ink, "#101114", "#2A2C31", 100, 4),
            StudioPreset("plain", R.string.studio_preset_plain, "#EFEDE8", null, 0, 6),
        )
    }
}
