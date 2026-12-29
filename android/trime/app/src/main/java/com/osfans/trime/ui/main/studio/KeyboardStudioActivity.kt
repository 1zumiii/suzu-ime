// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ui.main.studio

import android.annotation.SuppressLint
import android.content.ActivityNotFoundException
import android.content.Intent
import android.content.res.Configuration
import android.net.Uri
import android.os.Bundle
import android.provider.MediaStore
import android.util.TypedValue
import android.view.Gravity
import android.view.MotionEvent
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.Space
import androidx.activity.OnBackPressedCallback
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import androidx.core.view.ViewCompat
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import androidx.lifecycle.lifecycleScope
import com.google.android.material.R as MR
import com.google.android.material.button.MaterialButton
import com.google.android.material.tabs.TabLayout
import com.osfans.trime.R
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.prefs.AppPrefs.Keyboard.BackgroundMode
import com.osfans.trime.data.theme.ImageCrop
import com.osfans.trime.data.theme.KeyboardImage
import com.osfans.trime.data.theme.KeyboardStyle
import com.osfans.trime.suzu.settings.PleromaPageDrawable
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.settingsSheet
import com.osfans.trime.ui.common.themeColor
import com.osfans.trime.util.isNightMode
import com.osfans.trime.util.toast
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlin.math.roundToInt

/**
 * 键盘主题编辑器。横屏打开，左边是渲染出来的键盘，点背景、候选栏、字母键或功能键右边就调哪里；
 * 窗口不够宽时改成上下排。改动先留在草稿里，点“保存”才写进偏好。
 */
class KeyboardStudioActivity : AppCompatActivity() {
    private val prefs = AppPrefs.defaultInstance().keyboard
    private lateinit var history: EditHistory<StudioDraft>
    private lateinit var saved: StudioDraft

    private lateinit var root: LinearLayout
    private lateinit var canvasPane: LinearLayout
    private lateinit var controlPane: LinearLayout
    private lateinit var preview: StudioPreview
    private lateinit var tabs: TabLayout
    private lateinit var panel: LinearLayout
    private lateinit var undo: ImageView
    private lateinit var redo: ImageView
    private lateinit var hint: android.widget.TextView
    private lateinit var save: MaterialButton
    private var saving = false

    /** 按键 Tab 内当前子分组：0 字母键，1 功能键 */
    private var keySubGroup = 0
    /** 按键和候选栏当前在调底色还是文字颜色 */
    private var editingText = false

    /** 图片的缩放和位置三行，跟着拖动更新；没显示时为空 */
    private var cropRows: List<ValueRow> = emptyList()

    private val draft get() = history.current

    private val picker = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) { result ->
        val uri = result.data?.data
        if (result.resultCode == RESULT_OK && uri != null) load(uri)
    }

    private val onBack = object : OnBackPressedCallback(true) {
        override fun handleOnBackPressed() = close()
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        val pleroma = AppPrefs.defaultInstance().advanced.uiMode.getValue() == AppPrefs.Advanced.UiMode.PLEROMA
        if (pleroma) setTheme(R.style.Theme_TrimeAppTheme_Pleroma)
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        if (pleroma) window.setBackgroundDrawable(PleromaPageDrawable(this))
        WindowCompat.getInsetsController(window, window.decorView).apply {
            hide(WindowInsetsCompat.Type.statusBars())
            systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            isAppearanceLightNavigationBars = !pleroma && !resources.configuration.isNightMode()
        }

        val style = KeyboardStyle.from(prefs)
        val picture = KeyboardImage.original()?.let { StudioPicture(it, isNew = false) }
        saved = StudioDraft(style, picture, KeyboardImage.crop(style.image))
        history = EditHistory(saved)
        build()
        onBackPressedDispatcher.addCallback(this, onBack)
    }

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        arrange()
    }

    @SuppressLint("ClickableViewAccessibility")
    private fun build() {
        preview = StudioPreview(
            this,
            draft,
            onSelect = { part -> selectPart(part) },
            onCrop = { change(draft.copy(crop = it), "crop") },
            onCropEnd = { history.seal() },
        )
        undo = iconButton("undo", getString(R.string.undo), iconDp = 18) { step(EditHistory<StudioDraft>::undo) }
        redo = iconButton("redo", getString(R.string.studio_redo), iconDp = 18) { step(EditHistory<StudioDraft>::redo) }
        val compare = MaterialButton(this, null, androidx.appcompat.R.attr.borderlessButtonStyle).apply {
            setText(R.string.studio_compare)
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f)
            minHeight = 0
            minimumHeight = 0
            minWidth = 0
            minimumWidth = 0
            insetTop = 0
            insetBottom = 0
            setPadding(px(8), px(6), px(8), px(6))
            setOnTouchListener { view, event ->
                when (event.actionMasked) {
                    MotionEvent.ACTION_DOWN -> preview.compared = saved
                    MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> preview.compared = null
                }
                view.onTouchEvent(event)
            }
        }
        hint = label("", 11.5f, themeColor(MR.attr.colorOnSurfaceVariant)).apply { gravity = Gravity.CENTER }
        canvasPane = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            addView(LinearLayout(context).apply {
                gravity = Gravity.CENTER_VERTICAL
                val size = px(36)
                addView(iconButton("close", getString(R.string.studio_close), iconDp = 18) { close() }, size, size)
                addView(Space(context), LinearLayout.LayoutParams(0, 1, 1f))
                addView(undo, size, size)
                addView(redo, size, size)
                addView(compare, LinearLayout.LayoutParams(WRAP_CONTENT, px(32)))
            })
            addView(FrameLayout(context).apply {
                addView(preview, FrameLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT, Gravity.CENTER))
            }, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))
            addView(hint, fillWidth(px(4)))
        }
        tabs = TabLayout(this).apply {
            background = null
            tabMode = TabLayout.MODE_FIXED
            tabGravity = TabLayout.GRAVITY_FILL
            listOf(
                R.string.studio_background,
                R.string.studio_candidate,
                R.string.studio_keys,
                R.string.studio_presets,
            ).forEach { addTab(newTab().setText(it)) }
            addOnTabSelectedListener(object : TabLayout.OnTabSelectedListener {
                override fun onTabSelected(tab: TabLayout.Tab) = showPanel()

                override fun onTabUnselected(tab: TabLayout.Tab) = Unit

                override fun onTabReselected(tab: TabLayout.Tab) = Unit
            })
        }
        save = MaterialButton(this).apply {
            setText(R.string.studio_save)
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f)
            minHeight = 0
            minimumHeight = 0
            minWidth = 0
            minimumWidth = 0
            insetTop = 0
            insetBottom = 0
            cornerRadius = px(15)
            setPadding(px(14), 0, px(14), 0)
            setOnClickListener { save() }
        }
        panel = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(px(4), px(6), px(4), px(12))
        }
        controlPane = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            addView(LinearLayout(context).apply {
                gravity = Gravity.CENTER_VERTICAL
                addView(tabs, LinearLayout.LayoutParams(0, px(36), 1f))
                addView(save, LinearLayout.LayoutParams(WRAP_CONTENT, px(30)).apply { marginStart = px(8) })
            })
            addView(ScrollView(context).apply { addView(panel) }, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))
        }
        root = LinearLayout(this).apply {
            addView(canvasPane)
            addView(controlPane)
        }
        ViewCompat.setOnApplyWindowInsetsListener(root) { view, insets ->
            val bars = insets.getInsets(WindowInsetsCompat.Type.systemBars() or WindowInsetsCompat.Type.displayCutout())
            val pad = px(12)
            view.setPadding(bars.left + pad, bars.top + px(4), bars.right + pad, bars.bottom + px(6))
            insets
        }
        setContentView(root)
        arrange()
        showPanel()
        refresh()
    }

    private fun selectPart(part: StudioPart) {
        when (part) {
            StudioPart.BACKGROUND -> tabs.getTabAt(TAB_BACKGROUND)?.select()
            StudioPart.CANDIDATE -> {
                if (tabs.selectedTabPosition == TAB_CANDIDATE) showPanel()
                else tabs.getTabAt(TAB_CANDIDATE)?.select()
            }
            StudioPart.LETTER_KEYS -> {
                keySubGroup = 0
                if (tabs.selectedTabPosition == TAB_KEYS) showPanel()
                else tabs.getTabAt(TAB_KEYS)?.select()
            }
            StudioPart.FUNCTIONAL_KEYS -> {
                keySubGroup = 1
                if (tabs.selectedTabPosition == TAB_KEYS) showPanel()
                else tabs.getTabAt(TAB_KEYS)?.select()
            }
        }
    }

    private fun arrange() {
        val wide = resources.configuration.run { screenWidthDp >= screenHeightDp }
        root.orientation = if (wide) LinearLayout.HORIZONTAL else LinearLayout.VERTICAL
        canvasPane.layoutParams = if (wide) LinearLayout.LayoutParams(0, MATCH_PARENT, 1f) else LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f)
        controlPane.layoutParams = (if (wide) LinearLayout.LayoutParams(0, MATCH_PARENT, 1f) else LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f)).apply {
            marginStart = if (wide) px(16) else 0
        }
    }

    private fun change(value: StudioDraft, key: Any? = null) {
        history.edit(value, key)
        refresh()
    }

    private fun style(key: Any? = null, block: KeyboardStyle.() -> KeyboardStyle) = change(draft.copy(style = draft.style.block()), key)

    private fun step(move: EditHistory<StudioDraft>.() -> Unit) {
        history.move()
        refresh()
        showPanel()
    }

    private fun refresh() {
        preview.draft = draft
        showCrop()
        undo.isEnabled = history.canUndo
        redo.isEnabled = history.canRedo
        undo.alpha = if (history.canUndo) 1f else DISABLED_ALPHA
        redo.alpha = if (history.canRedo) 1f else DISABLED_ALPHA
        hint.setText(if (draft.style.background == BackgroundMode.IMAGE) R.string.studio_hint_image else R.string.studio_hint)
    }

    private fun showCrop() {
        val image = draft.picture?.bitmap ?: return
        if (cropRows.isEmpty()) return
        val (x, y) = draft.crop.position(image.width, image.height, preview.ratio)
        listOf((draft.crop.zoom * 100).roundToInt(), x, y).forEachIndexed { i, value -> cropRows[i].show(value) }
    }

    private fun showPanel() {
        panel.removeAllViews()
        cropRows = emptyList()
        when (tabs.selectedTabPosition) {
            TAB_BACKGROUND -> backgroundPanel()
            TAB_CANDIDATE -> candidatePanel()
            TAB_KEYS -> keysPanel()
            else -> presetsPanel()
        }
    }

    private fun backgroundPanel() {
        val modes = listOf(
            BackgroundMode.DEFAULT to getString(R.string.default_),
            BackgroundMode.COLOR to getString(R.string.studio_solid),
            BackgroundMode.IMAGE to getString(R.string.studio_image),
        )
        val currentIdx = modes.indexOfFirst { it.first == draft.style.background }.coerceAtLeast(0)
        panel.addView(segmentBar(modes.map { it.second }, currentIdx) { idx -> setMode(modes[idx].first) }, fillWidth())
        when (draft.style.background) {
            BackgroundMode.DEFAULT ->
                panel.addView(label(getString(R.string.studio_default_hint), 12.5f, color = themeColor(MR.attr.colorOnSurfaceVariant)), fillWidth(px(10)))
            BackgroundMode.COLOR -> panel.addView(
                ColorPanel(this, BACK_SWATCHES, draft.style.backColor, null, { c -> if (c != null) style("back") { copy(backColor = c) } }, history::seal),
                fillWidth(px(4)),
            )
            BackgroundMode.IMAGE -> imagePanel()
        }
    }

    private fun imagePanel() {
        val masks = listOf(getString(R.string.studio_image_whole), getString(R.string.studio_image_keys))
        panel.addView(LinearLayout(this).apply {
            gravity = Gravity.CENTER_VERTICAL
            addView(actionChip("image_outline", getString(R.string.studio_change_image)) { pickImage() }, LinearLayout.LayoutParams(WRAP_CONTENT, px(26)))
            addView(
                actionChip("restore", getString(R.string.studio_reset_crop)) { change(draft.copy(crop = ImageCrop())) },
                LinearLayout.LayoutParams(WRAP_CONTENT, px(26)).apply { marginStart = px(6) },
            )
            addView(Space(context), LinearLayout.LayoutParams(0, 1, 1f))
            addView(segmentBar(masks, if (draft.style.keyMask) 1 else 0, compact = true) { setMask(it == 1) }, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT))
        }, fillWidth(px(6)))
        fun row(name: Int, range: IntRange, step: Int, edit: ImageCrop.(StudioPicture, Int) -> ImageCrop) =
            ValueRow(this, getString(name), range.first, range, "%", step, { v ->
                draft.picture?.let { change(draft.copy(crop = draft.crop.edit(it, v)), name) }
            }, history::seal).also { panel.addView(it) }
        cropRows = listOf(
            row(R.string.studio_zoom, 100..(ImageCrop.MAX_ZOOM * 100).toInt(), 10) { p, v ->
                zoomed(v / 100f / zoom, 0.5f, 0.5f, p.bitmap.width, p.bitmap.height, preview.ratio)
            },
            row(R.string.studio_move_x, 0..100, 5) { p, v -> placed(v, null, p.bitmap.width, p.bitmap.height, preview.ratio) },
            row(R.string.studio_move_y, 0..100, 5) { p, v -> placed(null, v, p.bitmap.width, p.bitmap.height, preview.ratio) },
        )
        showCrop()
        panel.addView(ValueRow(this, getString(R.string.studio_blur), draft.style.blur, KeyboardStyle.BLUR_RANGE, "", 1, { style("blur") { copy(blur = it) } }, history::seal))
        panel.addView(ValueRow(this, getString(R.string.studio_dim), draft.style.dim, KeyboardStyle.DIM_RANGE, "%", 5, { style("dim") { copy(dim = it) } }, history::seal))
        panel.addView(label(getString(R.string.studio_dim_color), 12f, themeColor(MR.attr.colorOnSurfaceVariant)), fillWidth(px(6)))
        panel.addView(
            ColorPanel(this, DIM_SWATCHES, draft.style.dimTint, { draft.look(preview.ratio).copy(dimTint = null).dimColor }, { c -> style("dim_color") { copy(dimTint = c) } }, history::seal),
            fillWidth(),
        )
        if (draft.style.keyMask) {
            panel.addView(label(getString(R.string.studio_gap_color), 12f, themeColor(MR.attr.colorOnSurfaceVariant)), fillWidth(px(6)))
            panel.addView(ColorPanel(this, BACK_SWATCHES, draft.style.gapColor, { preview.builtinColor("keyboard_back_color") }, { c -> style("gap") { copy(gapColor = c) } }, history::seal), fillWidth())
        }
    }

    private fun setMask(on: Boolean) {
        if (on == draft.style.keyMask) return
        style { copy(keyMask = on) }
        showPanel()
    }

    private fun setMode(mode: BackgroundMode) {
        if (mode == draft.style.background) return
        if (mode == BackgroundMode.IMAGE && draft.picture == null) {
            showPanel()
            pickImage()
            return
        }
        style { copy(background = mode) }
        showPanel()
    }

    /** 底色和文字二选一，共用下面那块选色区 */
    private fun fillOrText(fill: Int) = segmentBar(listOf(getString(fill), getString(R.string.studio_text)), if (editingText) 1 else 0) {
        if (editingText != (it == 1)) {
            editingText = it == 1
            showPanel()
        }
    }

    private fun textColorPanel(color: Int?, auto: () -> Int, key: String, edit: KeyboardStyle.(Int?) -> KeyboardStyle) =
        ColorPanel(this, TEXT_SWATCHES, color, auto, { c -> style(key) { edit(c) } }, history::seal)

    /** 没选文字颜色时实际显示的颜色 */
    private fun autoText(name: String, cleared: KeyboardStyle.() -> KeyboardStyle) = preview.builtinColor(name, draft.look(preview.ratio).cleared())

    private fun candidatePanel() {
        panel.addView(fillOrText(R.string.studio_fill), fillWidth())
        if (editingText) {
            panel.addView(textColorPanel(draft.style.candidateText, { autoText("candidate_text_color") { copy(candidateText = null) } }, "cand_text") { copy(candidateText = it) }, fillWidth(px(2)))
            return
        }
        val opacity = ValueRow(
            this, getString(R.string.studio_opacity), draft.style.candidateShown, KeyboardStyle.OPACITY_RANGE, "%", 5,
            { style("cand_opacity") { copy(candidateOpacity = it) } }, history::seal,
        )
        panel.addView(
            ColorPanel(this, BACK_SWATCHES, draft.style.candidateColor, { preview.builtinColor("back_color") }, { c ->
                style("cand_bg") { copy(candidateColor = c) }
                opacity.show(draft.style.candidateShown)
            }, history::seal),
            fillWidth(),
        )
        panel.addView(opacity)
    }

    private fun keysPanel() {
        val groupBar = segmentBar(
            listOf(getString(R.string.studio_letter_keys), getString(R.string.studio_functional_keys)),
            keySubGroup,
        ) { idx ->
            if (keySubGroup != idx) {
                keySubGroup = idx
                showPanel()
            }
        }
        panel.addView(LinearLayout(this).apply {
            gravity = Gravity.CENTER_VERTICAL
            addView(groupBar, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1.15f))
            addView(fillOrText(R.string.studio_cap), LinearLayout.LayoutParams(0, WRAP_CONTENT, 0.85f).apply { marginStart = px(8) })
        }, fillWidth())
        val functional = keySubGroup == 1
        if (editingText) {
            panel.addView(
                if (functional) {
                    textColorPanel(draft.style.functionalText, { autoText("off_key_text_color") { copy(functionalText = null) } }, "func_text") { copy(functionalText = it) }
                } else {
                    textColorPanel(draft.style.keyText, { autoText("key_text_color") { copy(keyText = null) } }, "key_text") { copy(keyText = it) }
                },
                fillWidth(px(2)),
            )
            return
        }
        val opacity = ValueRow(
            this, getString(R.string.studio_opacity), draft.style.capOpacity, KeyboardStyle.OPACITY_RANGE, "%", 5,
            { style("opacity") { withCapOpacity(it) } }, history::seal,
        )
        panel.addView(
            ColorPanel(
                this,
                if (functional) FUNC_SWATCHES else KEY_SWATCHES,
                if (functional) draft.style.functionalKeyColor else draft.style.keyColor,
                {
                    if (functional) preview.builtinColor("off_key_back_color", KeyboardStyle(keyColor = draft.style.keyColor))
                    else preview.builtinColor("key_back_color")
                },
                { c ->
                    style(if (functional) "func_key" else "key") { withKeyColor(c, functional) }
                    opacity.show(draft.style.capOpacity)
                },
                history::seal,
            ),
            fillWidth(px(2)),
        )
        panel.addView(opacity)
        panel.addView(ValueRow(this, getString(R.string.studio_corner), draft.style.corner, KeyboardStyle.CORNER_RANGE, "", 1, { style("corner") { copy(corner = it) } }, history::seal))
    }

    private fun presetsPanel() {
        StudioPreset.ALL.chunked(PRESETS_PER_ROW).forEach { row ->
            panel.addView(LinearLayout(this).apply {
                row.forEach { preset ->
                    addView(LinearLayout(context).apply {
                        orientation = LinearLayout.VERTICAL
                        setPadding(px(4), px(4), px(4), px(4))
                        contentDescription = getString(preset.name)
                        addView(PresetThumb(context, preset.applyTo(draft.style)), fillWidth())
                        addView(label(getString(preset.name), 11.5f).apply { gravity = Gravity.CENTER }, fillWidth(px(4)))
                        setOnClickListener { style { preset.applyTo(this) } }
                    }, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
                }
            })
        }
    }

    /** 打开相册，点一张就返回；没有相册应用时用系统的文件选择器 */
    private fun pickImage() {
        val gallery = Intent(Intent.ACTION_PICK).setDataAndType(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, "image/*")
        val files = Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("image/*")
        try {
            picker.launch(gallery)
        } catch (_: ActivityNotFoundException) {
            runCatching { picker.launch(files) }
        }
    }

    private fun load(uri: Uri) {
        lifecycleScope.launch {
            val picture = withContext(Dispatchers.IO) { KeyboardImage.decode(this@KeyboardStudioActivity, uri)?.let { StudioPicture(it, isNew = true) } }
            if (picture == null) {
                toast(R.string.studio_image_failed)
                return@launch
            }
            change(StudioDraft(draft.style.copy(background = BackgroundMode.IMAGE), picture))
            if (tabs.selectedTabPosition == TAB_BACKGROUND) showPanel() else tabs.getTabAt(TAB_BACKGROUND)?.select()
        }
    }

    private fun save() {
        if (saving) return
        val value = draft
        val picture = value.picture?.takeIf {
            value.style.background == BackgroundMode.IMAGE &&
                (it !== saved.picture || value.crop != saved.crop || !KeyboardImage.exists(value.style.image))
        }
        saving = true
        lifecycleScope.launch {
            val token = if (picture == null) {
                value.style.image
            } else {
                withContext(Dispatchers.IO) { KeyboardImage.save(picture.bitmap, value.crop, preview.ratio, picture.isNew) }
            }
            saving = false
            if (token == null) {
                toast(R.string.studio_save_failed)
                return@launch
            }
            value.style.copy(image = token).save(prefs)
            finish()
        }
    }

    private fun close() {
        if (draft == saved) {
            finish()
            return
        }
        settingsSheet(
            icon = "alert_outline",
            title = getString(R.string.suzu_formula_discard),
            confirm = SheetButton(getString(R.string.studio_save)) { save() },
            extra = SheetButton(getString(R.string.suzu_formula_discard_yes)) { finish() },
            cancel = getString(android.R.string.cancel),
        ).show()
    }

    private companion object {
        const val TAB_BACKGROUND = 0
        const val TAB_CANDIDATE = 1
        const val TAB_KEYS = 2
        const val TAB_PRESETS = 3
        const val PRESETS_PER_ROW = 4
        const val DISABLED_ALPHA = 0.35f

        val TEXT_SWATCHES = listOf("#FFFFFF", "#000000", "#5F6368", "#3266A0", "#2F7D5B", "#C2477F", "#D9822B", "#FFE08A", "#BFE3FF")
        val DIM_SWATCHES = listOf("#FFFFFF", "#000000", "#F3DCE6", "#CFE6D8", "#D9E3F0", "#4A4270", "#2F574B", "#22303F")
        val BACK_SWATCHES = listOf("#FFFFFF", "#D9E3F0", "#CFE6D8", "#F3DCE6", "#EFEDE8", "#E4DDF4", "#231F35", "#17302A", "#22303F", "#101114")
        val KEY_SWATCHES = listOf("#FFFFFF", "#F4FBF6", "#E4DDF4", "#F6E3D7", "#4A4270", "#2F574B", "#3B5068", "#2A2C31")
        val FUNC_SWATCHES = listOf("#FFFFFF", "#D7E0EE", "#BBDCC8", "#E9C7D8", "#DED8EE", "#6C5CE7", "#3A335C", "#244339", "#1E2229")
    }
}
