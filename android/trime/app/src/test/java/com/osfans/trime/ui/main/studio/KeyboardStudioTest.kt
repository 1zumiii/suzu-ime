// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ui.main.studio

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.widget.TextView
import androidx.appcompat.app.AppCompatDelegate
import androidx.core.content.edit
import androidx.preference.PreferenceManager
import com.google.android.material.tabs.TabLayout
import com.osfans.trime.R
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.prefs.AppPrefs.Keyboard
import com.osfans.trime.data.prefs.AppPrefs.Keyboard.BackgroundMode
import com.osfans.trime.data.theme.ImageCrop
import com.osfans.trime.data.theme.KeyboardImage
import com.osfans.trime.data.theme.KeyboardPresets
import com.osfans.trime.data.theme.KeyboardStyle
import com.osfans.trime.data.theme.UserPreset
import com.osfans.trime.suzu.TrimeApplicationStartupShadow
import com.osfans.trime.ui.main.settings.fitting
import com.osfans.trime.util.appContext
import com.osfans.trime.util.isNightMode
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.Robolectric
import org.robolectric.RobolectricTestRunner
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import android.os.Looper
import java.io.File

/** 键盘主题编辑器：取景换算、撤销，以及打开、套用样式、保存 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], qualifiers = "w873dp-h393dp-land", instrumentedPackages = ["com.osfans.trime"], shadows = [TrimeApplicationStartupShadow::class])
class KeyboardStudioTest {
    private val prefs get() = PreferenceManager.getDefaultSharedPreferences(appContext)

    @Before
    fun setUp() {
        clear()
        AppPrefs.initDefault(prefs)
    }

    @After
    fun clear() {
        prefs.edit(commit = true) { clear() }
        File(appContext.filesDir, "keyboard").deleteRecursively()
    }

    private val keyboard get() = Keyboard(prefs)

    private fun solid(color: Int) = Bitmap.createBitmap(64, 48, Bitmap.Config.ARGB_8888).apply { eraseColor(color) }

    @Test
    fun `改内置预设是另存为，改自己的是更新`() {
        assertEquals("builtin:default", StudioDraft.open(keyboard, "我的").preset)
        val mist = StudioPreset.ALL[1]
        val draft = StudioDraft(mist.applyTo(KeyboardStyle()), preset = mist.id)
        assertTrue(draft.looksLike(mist))
        // 纯色背景下看不到遮罩，不算改动
        assertTrue(draft.copy(style = draft.style.copy(dim = 60)).looksLike(mist))
        assertFalse(draft.copy(style = draft.style.copy(corner = 20)).looksLike(mist))
        val own = UserPreset("a1", "雾蓝 2", draft.style.copy(corner = 20))
        assertTrue(KeyboardPresets.put(keyboard, own))
        assertTrue(draft.copy(style = own.style, preset = own.id).looksLike(own))
        own.style.save(keyboard)
        assertEquals("a1", StudioDraft.open(keyboard, "我的").preset)
        assertEquals(1, KeyboardPresets.all(keyboard).size)
    }

    @Test
    fun `先前调好的带图外观收成第一个预设`() {
        val token = KeyboardImage.save(solid(Color.BLACK), ImageCrop(0.4f, 0.5f, 2f), 0.5f, isNew = true)!!
        KeyboardStyle(background = BackgroundMode.IMAGE, image = token, dim = 30, corner = 9).save(keyboard)
        val draft = StudioDraft.open(keyboard, "我的")
        val own = KeyboardPresets.all(keyboard).single()
        assertEquals("我的", own.name)
        assertEquals(own.id, draft.preset)
        assertTrue(draft.looksLike(own))
        assertNotNull(KeyboardPresets.thumb(own.id))
        // 再次打开还是它，不会再收一个
        assertEquals(own.id, StudioDraft.open(keyboard, "我的").preset)
        assertEquals(1, KeyboardPresets.all(keyboard).size)
        // 删掉后外观不变，也不会又冒出来
        KeyboardPresets.remove(keyboard, own.id)
        assertFalse(KeyboardPresets.picture(own.id).exists())
        val after = StudioDraft.open(keyboard, "我的")
        assertEquals(KeyboardPresets.NONE, after.preset)
        assertEquals(BackgroundMode.IMAGE, after.style.background)
        assertTrue(KeyboardPresets.all(keyboard).isEmpty())
    }

    private fun descendants(view: View): Sequence<View> = sequence {
        yield(view)
        if (view is ViewGroup) for (i in 0 until view.childCount) yieldAll(descendants(view.getChildAt(i)))
    }

    @Test
    fun `取景框始终落在图里`() {
        val whole = ImageCrop().frame(1000, 1000, 0.5f)
        assertEquals(1000f, whole.width, 0.5f)
        assertEquals(250f, whole.top, 0.5f)
        val far = ImageCrop().moved(-5f, -5f, 1000, 1000, 0.5f)
        assertEquals(500f, far.frame(1000, 1000, 0.5f).top, 0.5f)
        // 拖过头再往回拖，立刻有反应
        assertEquals(400f, far.moved(0f, 0.1f, 1000, 1000, 0.5f).frame(1000, 1000, 0.5f).top, 0.5f)
    }

    @Test
    fun `滑块按百分比移动取景框`() {
        assertEquals(null to 50, ImageCrop().position(1000, 1000, 0.5f))
        val low = ImageCrop().placed(null, 100, 1000, 1000, 0.5f)
        assertEquals(500f, low.frame(1000, 1000, 0.5f).top, 0.5f)
        val zoomed = low.zoomed(2f, 0.5f, 0.5f, 1000, 1000, 0.5f)
        val moved = zoomed.placed(0, null, 1000, 1000, 0.5f)
        assertEquals(0 to zoomed.position(1000, 1000, 0.5f).second, moved.position(1000, 1000, 0.5f))
        assertEquals(2f, moved.zoom, 0f)
    }

    @Test
    fun `默认色的滑块停在实际颜色上，点一下就能选定`() {
        val activity = Robolectric.buildActivity(KeyboardStudioActivity::class.java).setup().get()
        val picked = ArrayList<Int?>()
        fun panel(builtin: Int) = ColorPanel(activity, emptyList(), null, { builtin }, { picked += it }, {}).apply {
            measure(View.MeasureSpec.makeMeasureSpec(900, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED))
            layout(0, 0, measuredWidth, measuredHeight)
        }
        fun press(slider: SlimSlider, x: Float) = listOf(MotionEvent.ACTION_DOWN, MotionEvent.ACTION_UP).forEach {
            slider.dispatchTouchEvent(MotionEvent.obtain(0, 0, it, x, 5f, 0))
        }
        val grey = descendants(panel(Color.parseColor("#808080"))).filterIsInstance<SlimSlider>().toList()
        assertEquals(50, grey[2].value)
        press(grey[2], grey[2].width.toFloat())
        assertEquals(Color.WHITE, picked.last())
        val white = descendants(panel(Color.WHITE)).filterIsInstance<SlimSlider>().toList()
        picked.clear()
        press(white[2], white[2].width.toFloat())
        assertEquals(listOf<Int?>(Color.WHITE), picked)
        press(white[0], white[0].width / 3f)
        assertTrue(picked.last() != Color.WHITE)
    }

    @Test
    fun `竖着滑过滑块不改值，横着拖和点一下才改`() {
        val activity = Robolectric.buildActivity(KeyboardStudioActivity::class.java).setup().get()
        val changes = ArrayList<Int>()
        var ends = 0
        val slider = SlimSlider(activity, 0..100, 20, onChange = { changes += it }, onEnd = { ends++ }).apply { layout(0, 0, 900, 90) }
        fun touch(action: Int, x: Float, y: Float) = slider.dispatchTouchEvent(MotionEvent.obtain(0, 0, action, x, y, 0))
        for (end in listOf(MotionEvent.ACTION_CANCEL, MotionEvent.ACTION_UP)) {
            touch(MotionEvent.ACTION_DOWN, 700f, 40f)
            touch(MotionEvent.ACTION_MOVE, 705f, 240f)
            touch(end, 705f, 240f)
        }
        assertTrue(changes.isEmpty())
        assertEquals(20, slider.value)
        assertEquals(0, ends)
        touch(MotionEvent.ACTION_DOWN, 200f, 40f)
        touch(MotionEvent.ACTION_MOVE, 450f, 45f)
        assertEquals(50, slider.value)
        touch(MotionEvent.ACTION_MOVE, 900f, 240f)   // 拖起来以后手指偏了也跟着
        touch(MotionEvent.ACTION_UP, 900f, 240f)
        assertEquals(100, slider.value)
        assertEquals(1, ends)
        touch(MotionEvent.ACTION_DOWN, 0f, 40f)
        touch(MotionEvent.ACTION_UP, 0f, 40f)
        assertEquals(0, slider.value)
        assertEquals(2, ends)
    }

    @Test
    @GraphicsMode(GraphicsMode.Mode.NATIVE)   // 默认的替身不会真的画
    fun `透明的图垫白，再编辑时不变黑`() {
        val clear = Bitmap.createBitmap(64, 48, Bitmap.Config.ARGB_8888)
        assertEquals(Color.WHITE, KeyboardImage.opaque(clear).getPixel(30, 20))
        val solid = solid(Color.RED).apply { setHasAlpha(false) }
        assertTrue(solid === KeyboardImage.opaque(solid))
    }

    @Test
    fun `改过键盘高度后，存下的图不再合用`() {
        KeyboardImage.save(solid(Color.BLACK), ImageCrop(), 0.5f, isNew = true)!!
        assertTrue(KeyboardImage.fits(0.5f))
        assertFalse(KeyboardImage.fits(0.7f))
    }

    @Test
    fun `预览候选放不下时从最后省去`() {
        val widths = listOf(60f, 60f, 50f, 60f)
        assertEquals(4, fitting(widths, 230f))
        assertEquals(3, fitting(widths, 229f))
        assertEquals(0, fitting(widths, 59f))
    }

    @Test
    fun `缩放以手指所在的点为中心`() {
        val from = ImageCrop().zoomed(2f, 0.5f, 0.5f, 1000, 1000, 0.5f)
        val a = from.frame(1000, 1000, 0.5f)
        val b = from.zoomed(1.5f, 0.25f, 0.75f, 1000, 1000, 0.5f).frame(1000, 1000, 0.5f)
        assertEquals(a.left + 0.25f * a.width, b.left + 0.25f * b.width, 0.5f)
        assertEquals(a.top + 0.75f * a.height, b.top + 0.75f * b.height, 0.5f)
        assertEquals(1f, from.zoomed(0.01f, 0.5f, 0.5f, 1000, 1000, 0.5f).zoom, 0f)
    }

    @Test
    fun `连续拖动撤销一步，松手后另算`() {
        val h = EditHistory(0)
        h.undo()
        assertEquals(0, h.current)
        h.edit(1, "a")
        h.edit(2, "a")
        h.seal()
        h.edit(3, "a")
        h.undo()
        assertEquals(2, h.current)
        h.undo()
        assertEquals(0, h.current)
        assertFalse(h.canUndo)
        h.redo()
        assertEquals(2, h.current)
        h.edit(9)
        assertFalse(h.canRedo)
    }

    @Test
    fun `成套样式的字都看得清`() {
        for (preset in StudioPreset.ALL.drop(1)) {
            val style = preset.applyTo(KeyboardStyle())
            val dark = style.forcedDark!!
            val scheme = style.scheme(dark) + style.capText(dark)
            val back = androidx.core.graphics.ColorUtils.compositeColors(Color.parseColor(scheme["key_back_color"]), style.backColor)
            val contrast = androidx.core.graphics.ColorUtils.calculateContrast(Color.parseColor(scheme["key_text_color"]), back)
            assertTrue("${appContext.getString(preset.name)} $contrast", contrast >= 4.5)
        }
    }

    @Test
    fun `新装默认用流溢，编辑器认得出来`() {
        StudioPreset.applyToNewInstall(appContext, keyboard)
        val style = KeyboardStyle.from(keyboard)
        assertEquals(BackgroundMode.IMAGE, style.background)
        val draft = StudioDraft.open(keyboard, "我的")
        val preset = StudioPreset.ALL.first { it.starry }
        assertEquals(preset.id, draft.preset)
        assertTrue(draft.looksLike(preset))
        // 默认外观不该另外收成一个自己的预设
        assertTrue(KeyboardPresets.all(keyboard).isEmpty())
    }

    @Test
    fun `设置页用深色时，预览仍和键盘一样跟系统`() {
        AppCompatDelegate.setDefaultNightMode(AppCompatDelegate.MODE_NIGHT_YES)
        try {
            val activity = Robolectric.buildActivity(KeyboardStudioActivity::class.java).setup().get()
            assertTrue(activity.resources.configuration.isNightMode())
            val preview = descendants(activity.findViewById(android.R.id.content)).filterIsInstance<StudioPreview>().single()
            val light = KeyboardStyle.parse(KeyboardStyle().scheme(false).getValue("keyboard_back_color"))
            assertEquals(light, preview.builtinColor("keyboard_back_color"))
        } finally {
            AppCompatDelegate.setDefaultNightMode(AppCompatDelegate.MODE_NIGHT_FOLLOW_SYSTEM)
        }
    }

    @Test
    fun `打开编辑器，套用样式并保存`() {
        val controller = Robolectric.buildActivity(KeyboardStudioActivity::class.java).setup()
        val activity = controller.get()
        val root = activity.findViewById<ViewGroup>(android.R.id.content)
        shadowOf(Looper.getMainLooper()).idle()
        val preview = descendants(root).filterIsInstance<StudioPreview>().single()
        assertTrue("${preview.width}x${preview.height}", preview.width > 200 && preview.height in 100..root.height)
        assertTrue(preview.right <= root.width / 2)
        preview.draw(Canvas(Bitmap.createBitmap(preview.width, preview.height, Bitmap.Config.ARGB_8888)))

        val tabs = descendants(root).filterIsInstance<TabLayout>().single()
        for (i in 0 until tabs.tabCount) {
            tabs.getTabAt(i)!!.select()
            shadowOf(Looper.getMainLooper()).idle()
        }
        fun click(text: Int) {
            val label = descendants(root).filterIsInstance<TextView>().first { it.text == activity.getString(text) }
            generateSequence<View>(label) { it.parent as? View }.first { it.hasOnClickListeners() }.performClick()
            shadowOf(Looper.getMainLooper()).idle()
        }
        click(R.string.studio_preset_dusk)
        assertEquals(BackgroundMode.COLOR, preview.draft.style.background)
        assertEquals("DEFAULT", prefs.getString(Keyboard.BACKGROUND_MODE, "DEFAULT"))
        click(R.string.studio_use)
        // 存盘在后台线程
        for (i in 0 until 50) {
            if (activity.isFinishing) break
            Thread.sleep(20)
            shadowOf(Looper.getMainLooper()).idle()
        }
        assertTrue(activity.isFinishing)
        val saved = KeyboardStyle.from(Keyboard(prefs))
        assertEquals(Color.parseColor("#231F35"), saved.backColor)
        assertEquals(12, saved.corner)
        assertEquals("builtin:dusk", keyboard.activePreset.getValue())
        controller.pause().stop().destroy()
    }
}
