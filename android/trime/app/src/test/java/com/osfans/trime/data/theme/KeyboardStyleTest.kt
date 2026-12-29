// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.data.theme

import android.graphics.Bitmap
import android.graphics.Color
import android.graphics.Matrix
import androidx.core.content.edit
import androidx.preference.PreferenceManager
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.prefs.AppPrefs.Keyboard
import com.osfans.trime.data.prefs.AppPrefs.Keyboard.BackgroundMode
import com.osfans.trime.data.prefs.SettingsBackup
import com.osfans.trime.ime.keyboard.Tone
import com.osfans.trime.suzu.TrimeApplicationStartupShadow
import com.osfans.trime.suzu.kbd.BuiltinThemes
import com.osfans.trime.util.appContext
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.io.File

/** 键盘背景与按键样式：配色规则、偏好存取、旧开关迁移和背景图存取 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], instrumentedPackages = ["com.osfans.trime"], shadows = [TrimeApplicationStartupShadow::class])
class KeyboardStyleTest {
    private val prefs get() = PreferenceManager.getDefaultSharedPreferences(appContext)
    private val keyboard get() = Keyboard(prefs)

    @Before
    fun setUp() = clear()

    @After
    fun clear() {
        prefs.edit(commit = true) { clear() }
        File(appContext.filesDir, "keyboard").deleteRecursively()
    }

    private fun solid(color: Int) = Bitmap.createBitmap(64, 48, Bitmap.Config.ARGB_8888).apply { eraseColor(color) }

    @Test
    fun `默认样式就是内置外观`() {
        assertEquals(KeyboardStyle(image = "", backColor = Color.parseColor("#D9E3F0"), dim = 20), KeyboardStyle.from(keyboard))
        for (dark in listOf(true, false)) {
            val preset = BuiltinTheme.theme.presetColorSchemes.getValue(if (dark) BuiltinTheme.DARK_SCHEME else BuiltinTheme.LIGHT_SCHEME)
            val expected = preset + BuiltinTheme.keyBackgroundOverlay(dark)
            val scheme = KeyboardStyle().scheme(dark)
            expected.forEach { (key, value) -> assertEquals(key, value, scheme[key]) }
            assertTrue(KeyboardStyle().capText(dark).isEmpty())
        }
        assertNull(KeyboardStyle().forcedDark)
    }

    @Test
    fun `不透明度只作用于按键底色`() {
        val scheme = KeyboardStyle(keyOpacity = 0).scheme(false)
        assertEquals("#00FFFFFF", scheme["key_back_color"])
        assertTrue(scheme.getValue("off_key_back_color").startsWith("#00"))
        assertEquals("#FFFFFFFF", scheme["popup_back_color"])
        assertEquals("#FFC4C4C4", scheme["hilited_key_back_color"])
    }

    @Test
    fun `纯色背景按亮度选深浅`() {
        val dark = KeyboardStyle(background = BackgroundMode.COLOR, backColor = Color.parseColor("#22303F"))
        assertEquals(true, dark.forcedDark)
        assertEquals("#FF22303F", dark.scheme(true)["keyboard_back_color"])
        assertEquals("#00000000", dark.scheme(true)["candidate_background"])
        assertEquals(false, dark.copy(backColor = Color.WHITE).forcedDark)
    }

    @Test
    fun `候选栏不透明度`() {
        val image = KeyboardStyle(background = BackgroundMode.IMAGE, image = "1|d")
        fun bar(style: KeyboardStyle) = style.scheme(true)["candidate_background"]
        assertEquals(0, image.candidateShown)
        assertEquals("#00000000", bar(image))
        assertEquals("#FF4A4270", bar(image.copy(candidateColor = Color.parseColor("#4A4270"))))
        val white = image.copy(candidateColor = Color.WHITE, candidateOpacity = 40)
        assertEquals("#66FFFFFF", bar(white))
        // 底色太淡时看到的是背景，字色跟背景走
        assertEquals(image.scheme(true)["candidate_text_color"], white.scheme(true)["candidate_text_color"])
        assertEquals("#FF000000", white.copy(candidateOpacity = 80).scheme(true)["candidate_text_color"])
        assertTrue(bar(image.copy(candidateOpacity = 50))!!.startsWith("#80"))
        assertEquals(100, KeyboardStyle().candidateShown)
    }

    @Test
    fun `图片只在按键上时空隙和按键各看各的深浅`() {
        val style = KeyboardStyle(background = BackgroundMode.IMAGE, image = "1|d", keyMask = true, maskOpacity = 20, gapColor = Color.WHITE)
        assertEquals(false, style.forcedDark)
        assertEquals("#FFFFFFFF", style.scheme(false)["keyboard_back_color"])
        assertEquals("#FFE8EAED", style.capText(false)["key_text_color"])
        assertEquals("#FF000000", style.scheme(false)[KeyboardStyle.CAP_TEXT])
        assertEquals(true, style.copy(gapColor = null).forcedDark)
        assertTrue(style.copy(gapColor = null).capText(true).isEmpty())
        assertFalse(style.copy(background = BackgroundMode.COLOR).masked)
        assertNull(KeyboardImage.drawable(style))
    }

    @Test
    fun `遮罩只染图片，不动文字和按键的配色`() {
        for (flag in listOf("l", "d")) for (mask in listOf(false, true)) for (opacity in listOf(0, 100)) {
            val plain = KeyboardStyle(background = BackgroundMode.IMAGE, image = "1|$flag", keyMask = mask, keyOpacity = opacity, maskOpacity = opacity)
            for (tint in listOf(null, Color.BLACK, Color.WHITE, Color.RED)) for (dim in listOf(0, 20, 80)) {
                val style = plain.copy(dimTint = tint, dim = dim)
                assertEquals(plain.forcedDark, style.forcedDark)
                assertEquals(plain.scheme(plain.forcedDark!!), style.scheme(style.forcedDark!!))
                assertEquals(plain.capText(plain.forcedDark!!), style.capText(style.forcedDark!!))
            }
        }
        val light = KeyboardStyle(background = BackgroundMode.IMAGE, image = "1|l", dim = 20)
        assertEquals("33FFFFFF", "%08X".format(light.dimColor))
        assertEquals("33000000", "%08X".format(light.copy(dimTint = Color.BLACK).dimColor))
    }

    @Test
    fun `选过的文字颜色在任何底色下都直接用`() {
        val styles = listOf(
            KeyboardStyle(),
            KeyboardStyle(keyColor = Color.BLACK),
            KeyboardStyle(background = BackgroundMode.COLOR, backColor = Color.BLACK, keyOpacity = 0),
            KeyboardStyle(background = BackgroundMode.IMAGE, image = "1|l", keyMask = true),
        )
        for (plain in styles) for (dark in listOf(true, false)) {
            val red = plain.copy(keyText = Color.RED).capText(dark)
            assertEquals("#FFFF0000", red["key_text_color"])
            assertEquals("#B3FF0000", red["key_symbol_color"])
            // 功能键没单独选时跟随字母键
            assertEquals("#FFFF0000", red["off_key_text_color"])
            val both = plain.copy(keyText = Color.RED, functionalText = Color.BLUE).capText(dark)
            assertEquals("#FFFF0000", both["key_text_color"])
            assertEquals("#FF0000FF", both["tenter"])
            val only = plain.copy(functionalText = Color.BLUE).capText(dark)
            assertEquals(plain.capText(dark)["key_text_color"], only["key_text_color"])
            val bar = plain.copy(candidateText = Color.BLUE, candidateColor = Color.WHITE).scheme(dark)
            assertEquals("#FF0000FF", bar["candidate_text_color"])
            assertEquals("#B30000FF", bar["comment_text_color"])
            // 真键盘解析出来的颜色也要一致
            val keys = BuiltinThemes.of(dark, plain.copy(keyText = Color.RED, functionalText = Color.BLUE))
            assertEquals(Color.RED, keys.resolveKey(Tone.Kg, functional = false, pressed = false, on = false).text)
            assertEquals(Color.BLUE, keys.resolveKey(Tone.Enter, functional = true, pressed = false, on = false).text)
        }
    }

    @Test
    fun `两种图片范围的按键不透明度各记各的`() {
        val whole = KeyboardStyle(background = BackgroundMode.IMAGE, image = "1|d", keyOpacity = 90)
        val masked = whole.copy(keyMask = true).withCapOpacity(35)
        assertEquals(35, masked.capOpacity)
        assertEquals(90, masked.copy(keyMask = false).capOpacity)
        assertEquals(35, masked.copy(keyMask = false).copy(keyMask = true).capOpacity)
        // 从默认色换成别的颜色时调实，之后再改颜色不动用户调过的值
        val tinted = whole.copy(keyMask = true).withKeyColor(Color.WHITE, functional = false)
        assertEquals(50, tinted.capOpacity)
        assertEquals(10, tinted.withCapOpacity(10).withKeyColor(Color.RED, functional = false).capOpacity)
        assertEquals(90, whole.withKeyColor(Color.RED, functional = true).capOpacity)
    }

    @Test
    fun `按键里的图拼起来是整张`() {
        val m = Matrix()
        fun at(x: Int, y: Int) = floatArrayOf(50f, 25f).also { ImageCaps.place(m, 100, 50, 400, 300, x, y); m.mapPoints(it) }
        // 图的中心落在键盘中心，不同位置的键只差自己的偏移
        assertEquals(listOf(200f, 150f), at(0, 0).toList())
        assertEquals(listOf(80f, 30f), at(120, 120).toList())
    }

    @Test
    fun `按键颜色只改键帽上的字色`() {
        val style = KeyboardStyle(keyColor = Color.WHITE)
        assertEquals("#FF000000", style.capText(true)["key_text_color"])
        assertEquals("#FF000000", style.scheme(true)[KeyboardStyle.CAP_TEXT])
        assertEquals("#FFE8EAED", style.scheme(true)["key_text_color"])
        assertTrue(style.copy(keyOpacity = 20).capText(true).isEmpty())
        assertTrue(style.capText(false).isEmpty())
    }

    @Test
    fun `颜色只认十六进制写法`() {
        assertEquals(Color.parseColor("#22303F"), KeyboardStyle.parse("#22303f"))
        assertEquals(Color.parseColor("#22303F"), KeyboardStyle.parse("0022303F"))
        listOf("", "#12", "red", "#GG0000", "-12345").forEach { assertNull(it, KeyboardStyle.parse(it)) }
    }

    @Test
    fun `坏颜色和缺失的图片退回内置背景`() {
        prefs.edit(commit = true) {
            putString(Keyboard.BACKGROUND_MODE, "COLOR")
            putString(Keyboard.BACKGROUND_COLOR, "oops")
        }
        assertEquals(BackgroundMode.DEFAULT, KeyboardStyle.from(keyboard).background)
        prefs.edit(commit = true) {
            putString(Keyboard.BACKGROUND_MODE, "IMAGE")
            putString(Keyboard.BACKGROUND_IMAGE, "1|d")
        }
        assertEquals(BackgroundMode.DEFAULT, KeyboardStyle.from(keyboard).background)
    }

    @Test
    fun `超出范围的数值收回到界内`() {
        prefs.edit(commit = true) {
            putInt(Keyboard.KEY_CORNER, 99)
            putInt(Keyboard.KEY_OPACITY, -5)
        }
        val style = KeyboardStyle.from(keyboard)
        assertEquals(24, style.corner)
        assertEquals(0, style.keyOpacity)
    }

    @Test
    fun `整份样式存取一致`() {
        val style = KeyboardStyle(
            BackgroundMode.COLOR,
            Color.parseColor("#231F35"),
            "",
            35,
            7,
            70,
            Color.parseColor("#4A4270"),
            12,
            functionalKeyColor = Color.parseColor("#3A335C"),
            candidateColor = Color.parseColor("#181A22"),
            candidateOpacity = 40,
            dimTint = Color.parseColor("#4A4270"),
            maskOpacity = 35,
            keyText = Color.WHITE,
            functionalText = Color.parseColor("#3266A0"),
            candidateText = Color.parseColor("#2F7D5B"),
            keyMask = true,
            gapColor = Color.parseColor("#101114"),
            chipColor = Color.parseColor("#FFE08A"),
            chipOpacity = 80,
            chipCorner = 14,
            chipStroke = 2,
            chipStrokeColor = Color.parseColor("#C2477F"),
        )
        style.save(keyboard)
        assertEquals(style, KeyboardStyle.from(keyboard))
        KeyboardStyle(backColor = style.backColor).save(keyboard)
        assertNull(KeyboardStyle.from(keyboard).keyColor)
        assertNull(KeyboardStyle.from(keyboard).functionalKeyColor)
        assertNull(KeyboardStyle.from(keyboard).candidateColor)
        assertNull(KeyboardStyle.from(keyboard).candidateOpacity)
        assertNull(KeyboardStyle.from(keyboard).gapColor)
        assertFalse(KeyboardStyle.from(keyboard).keyMask)
    }

    @Test
    fun `候选词的字跟着自己的底色走`() {
        val plain = KeyboardStyle(background = BackgroundMode.COLOR, backColor = Color.parseColor("#22303F"))
        assertEquals("#00", plain.scheme(true).getValue(KeyboardStyle.CHIP_BACK).take(3))
        val chip = plain.withChipColor(Color.WHITE)
        assertEquals(100, chip.chipOpacity)
        assertEquals("#FF000000", chip.scheme(true)["candidate_text_color"])
        assertEquals("#FF000000", chip.scheme(true)[KeyboardStyle.CHIP_LINE])
        val own = chip.copy(candidateText = Color.RED, chipStrokeColor = Color.BLUE).scheme(true)
        assertEquals("#FFFF0000", own["candidate_text_color"])
        assertEquals("#FF0000FF", own[KeyboardStyle.CHIP_LINE])
        // 没有底色和描边时，圆角不算改动
        assertEquals(plain.visible(), plain.copy(chipCorner = 3).visible())
    }

    @Test
    fun `背景图存取`() {
        val token = KeyboardImage.save(solid(Color.BLACK), ImageCrop(0.4f, 0.5f, 2f), 0.5f, isNew = true)
        assertNotNull(token)
        assertTrue(KeyboardImage.exists(token!!))
        assertTrue(KeyboardImage.isDark(token))
        assertEquals(ImageCrop(0.4f, 0.5f, 2f), KeyboardImage.crop(token))
        assertEquals(ImageCrop(), KeyboardImage.crop("1|d"))
        assertTrue(KeyboardImage.isDark("1|d"))
        assertEquals(64, KeyboardImage.original()?.width)
        prefs.edit(commit = true) {
            putString(Keyboard.BACKGROUND_MODE, "IMAGE")
            putString(Keyboard.BACKGROUND_IMAGE, token)
        }
        val style = KeyboardStyle.from(keyboard)
        assertEquals(BackgroundMode.IMAGE, style.background)
        assertEquals(true, style.forcedDark)
        assertNotNull(KeyboardImage.drawable(style))
        assertNotNull(KeyboardImage.bitmap(style.copy(blur = 10)))
        assertNull(KeyboardImage.drawable(KeyboardStyle()))
        assertEquals(listOf("background.jpg", "original.jpg"), File(appContext.filesDir, "keyboard").list()?.sorted())
    }

    @Test
    fun `模糊保持纯色并抹开边界`() {
        val flat = IntArray(20 * 10) { Color.RED }
        KeyboardImage.boxBlur(flat, 20, 10, 4)
        assertTrue(flat.all { it == Color.RED })
        val edge = IntArray(20 * 10) { if (it % 20 < 10) Color.BLACK else Color.WHITE }
        KeyboardImage.boxBlur(edge, 20, 10, 3)
        assertEquals(Color.BLACK, edge[0])
        assertEquals(Color.WHITE, edge[19])
        assertTrue(Color.red(edge[9]) in 1..254)
    }

    @Test
    fun `旧的按键背景开关并入不透明度`() {
        prefs.edit(commit = true) { putBoolean(Keyboard.LEGACY_KEY_BACKGROUND, false) }
        keyboard.migrateKeyBackground()
        assertEquals(0, keyboard.keyOpacity.getValue())
        assertFalse(prefs.contains(Keyboard.LEGACY_KEY_BACKGROUND))

        prefs.edit(commit = true) { clear().putBoolean(Keyboard.LEGACY_KEY_BACKGROUND, true) }
        keyboard.migrateKeyBackground()
        assertEquals(100, keyboard.keyOpacity.getValue())

        prefs.edit(commit = true) { putBoolean(Keyboard.LEGACY_KEY_BACKGROUND, false).putInt(Keyboard.KEY_OPACITY, 60) }
        keyboard.migrateKeyBackground()
        assertEquals(60, keyboard.keyOpacity.getValue())
    }

    @Test
    fun `备份带样式不带图片并认旧开关`() {
        prefs.edit(commit = true) {
            putString(Keyboard.BACKGROUND_IMAGE, "1|d")
            putString(Keyboard.KEY_COLOR, "#22303F")
            putInt(Keyboard.KEY_CORNER, 12)
        }
        val values = SettingsBackup.values(prefs)
        assertEquals("#22303F", values[Keyboard.KEY_COLOR])
        assertEquals(12, values[Keyboard.KEY_CORNER])
        assertFalse(Keyboard.BACKGROUND_IMAGE in values)

        fun read(own: String) =
            SettingsBackup.parse("""{"format":"suzu-settings","version":1,"platform":"android","settings":{},"android":{$own}}""", prefs).prefs
        assertEquals(mapOf(Keyboard.KEY_OPACITY to 0), read(""""key_background":false"""))
        assertEquals(mapOf(Keyboard.KEY_OPACITY to 40), read(""""key_background":false,"key_opacity":40"""))

        AppPrefs.initDefault(prefs)
        assertTrue(SettingsBackup.apply(appContext, mapOf(Keyboard.LEGACY_KEY_BACKGROUND to false), replace = true))
        assertEquals(0, keyboard.keyOpacity.getValue())
    }
}
