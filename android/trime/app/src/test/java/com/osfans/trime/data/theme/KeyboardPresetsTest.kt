// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.data.theme

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Color
import androidx.core.content.edit
import androidx.preference.PreferenceManager
import com.osfans.trime.data.prefs.AppPrefs.Keyboard
import com.osfans.trime.data.prefs.AppPrefs.Keyboard.BackgroundMode
import com.osfans.trime.data.prefs.SettingsBackup
import com.osfans.trime.suzu.TrimeApplicationStartupShadow
import com.osfans.trime.util.appContext
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.io.File

/** 用户预设：各存各的图、更新、改名、删除，以及跟着设置备份走 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], instrumentedPackages = ["com.osfans.trime"], shadows = [TrimeApplicationStartupShadow::class])
class KeyboardPresetsTest {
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

    private fun withImage(id: String, crop: ImageCrop = ImageCrop()) =
        UserPreset(id, id, KeyboardStyle(background = BackgroundMode.IMAGE, image = KeyboardImage.token("1", true, crop), blur = 3, keyColor = Color.RED))

    @Test
    fun `两个带图的预设互不影响`() {
        val a = withImage("a", ImageCrop(0.4f, 0.5f, 2f))
        assertTrue(KeyboardPresets.put(keyboard, a, solid(Color.BLACK)))
        assertTrue(KeyboardPresets.put(keyboard, withImage("b"), solid(Color.WHITE)))
        assertEquals(listOf("a", "b"), KeyboardPresets.all(keyboard).map { it.id })
        assertEquals(a, KeyboardPresets.all(keyboard)[0])
        fun center(id: String) = KeyboardStyle.luma(BitmapFactory.decodeFile(KeyboardPresets.picture(id).path).getPixel(32, 24))
        assertTrue(center("a") < 0.1f && center("b") > 0.9f)
        // 另存时直接复制原图
        assertTrue(KeyboardPresets.put(keyboard, withImage("c"), solid(Color.BLACK), KeyboardPresets.picture("a")))
        assertEquals(KeyboardPresets.picture("a").length(), KeyboardPresets.picture("c").length())
        // 图片存不了时不留下空预设
        assertFalse(KeyboardPresets.put(keyboard, withImage("d"), null))
        assertEquals(3, KeyboardPresets.all(keyboard).size)
    }

    @Test
    fun `更新原位替换，改成纯色后不留图片`() {
        KeyboardPresets.put(keyboard, withImage("a"), solid(Color.BLACK))
        KeyboardPresets.put(keyboard, UserPreset("b", "b", KeyboardStyle()))
        KeyboardPresets.put(keyboard, UserPreset("a", "a", KeyboardStyle(background = BackgroundMode.COLOR, backColor = Color.BLUE)))
        KeyboardPresets.rename(keyboard, "b", "新名")
        val list = KeyboardPresets.all(keyboard)
        assertEquals(listOf("a", "新名"), list.map { it.name })
        assertEquals(Color.BLUE, list[0].style.backColor)
        assertFalse(KeyboardPresets.picture("a").exists())
        assertNull(KeyboardPresets.thumb("a"))
    }

    @Test
    fun `最多存八个，满了仍能更新`() {
        repeat(KeyboardPresets.MAX_COUNT) { assertTrue(KeyboardPresets.put(keyboard, UserPreset("p$it", "p$it", KeyboardStyle()))) }
        assertFalse(KeyboardPresets.put(keyboard, UserPreset("more", "more", KeyboardStyle())))
        assertTrue(KeyboardPresets.put(keyboard, UserPreset("p3", "换掉", KeyboardStyle(corner = 9))))
        assertEquals(8, KeyboardPresets.all(keyboard).size)
        assertEquals("换掉", KeyboardPresets.all(keyboard)[3].name)
    }

    @Test
    fun `名字不重复`() {
        assertEquals("雾蓝 2", KeyboardPresets.freeName("雾蓝", listOf("雾蓝")))
        assertEquals("雾蓝 3", KeyboardPresets.freeName("雾蓝 2", listOf("雾蓝", "雾蓝 2")))
        assertEquals("主题 5", KeyboardPresets.freeName("主题 5", listOf("雾蓝")))
    }

    @Test
    fun `预设跟着备份走，坏数据不影响使用`() {
        KeyboardPresets.put(keyboard, UserPreset("a", "我的", KeyboardStyle(corner = 9)))
        keyboard.activePreset.setValue("a")
        val values = SettingsBackup.values(prefs)
        assertFalse(Keyboard.ACTIVE_PRESET in values)
        prefs.edit(commit = true) { clear() }
        assertTrue(SettingsBackup.apply(appContext, values, replace = true))
        assertEquals(9, KeyboardPresets.all(keyboard).single().style.corner)

        keyboard.userPresets.setValue("""[{"id":"../x","name":"","style":{}},{"id":"b","name":"b","style":{"corner":99}}]""")
        assertEquals(24, KeyboardPresets.all(keyboard).single().style.corner)
        keyboard.userPresets.setValue("{")
        assertTrue(KeyboardPresets.all(keyboard).isEmpty())
    }
}
