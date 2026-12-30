// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ui.main.studio

import android.annotation.SuppressLint
import android.content.ActivityNotFoundException
import android.content.Intent
import android.content.res.Configuration
import android.graphics.Bitmap
import android.graphics.drawable.GradientDrawable
import android.net.Uri
import android.os.Bundle
import android.provider.MediaStore
import android.text.TextUtils
import android.util.TypedValue
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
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
import androidx.appcompat.widget.PopupMenu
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
import com.osfans.trime.data.theme.KeyboardPresets
import com.osfans.trime.data.theme.KeyboardStyle
import com.osfans.trime.data.theme.UserPreset
import com.osfans.trime.suzu.settings.PleromaPageDrawable
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.main.settings.KeyboardPreviewView
import com.osfans.trime.ui.common.pickSheet
import com.osfans.trime.ui.common.settingsSheet
import com.osfans.trime.ui.common.themeColor
import com.osfans.trime.util.toast
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.util.Optional
import kotlin.math.roundToInt

/**
 * 键盘主题编辑器。横屏打开，左边是渲染出来的键盘，点背景、候选栏、字母键或功能键右边就调哪里；
 * 窗口不够宽时改成上下排。改动先留在草稿里，点右上角的按钮才用到键盘上：
 * 预设没改过是“使用”，改过内置的是“另存为”，改过自己的是“更新”。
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
    private lateinit var more: ImageView
    private var saving = false

    private var users: List<UserPreset> = emptyList()
    /** 内置预设自带的背景图 */
    private val pictures = HashMap<String, Optional<StudioPicture>>()
    private val thumbs = HashMap<String, Optional<Bitmap>>()

    /** 正在读的预设背景图，又点了别的预设就作废 */
    private var loading: Job? = null

    /** 按键 Tab 内当前子分组：0 字母键，1 功能键 */
    private var keySubGroup = 0
    /** 候选栏当前在调整栏底色、候选词还是文字 */
    private var candidatePart = 0
    /** 按键当前在调底色还是文字颜色 */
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
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        window.setBackgroundDrawable(PleromaPageDrawable(this))
        WindowCompat.getInsetsController(window, window.decorView).apply {
            hide(WindowInsetsCompat.Type.statusBars())
            systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            isAppearanceLightNavigationBars = false
        }

        KeyboardPreviewView.syncLayout()
        saved = StudioDraft.open(prefs, getString(R.string.studio_my_preset))
        users = KeyboardPresets.all(prefs)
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
            // 预览的投影画在自己的范围之外
            clipChildren = false
            addView(FrameLayout(context).apply {
                clipChildren = false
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
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f)
            minHeight = 0
            minimumHeight = 0
            minWidth = 0
            minimumWidth = 0
            insetTop = 0
            insetBottom = 0
            cornerRadius = px(15)
            setPadding(px(14), 0, px(14), 0)
            // 三种文字一样宽，切换时标签栏不跳
            minWidth = listOf(R.string.studio_use, R.string.studio_save_as, R.string.studio_update)
                .maxOf { paint.measureText(getString(it)) }.roundToInt() + px(28)
            setOnClickListener { save() }
        }
        more = iconButton("dots_vertical", getString(R.string.studio_more_actions)) { showMore(it) }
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
                addView(more, LinearLayout.LayoutParams(px(30), px(36)).apply { marginStart = px(2) })
            })
            addView(ScrollView(context).apply { addView(panel) }, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))
        }
        root = LinearLayout(this).apply {
            clipChildren = false
            clipToPadding = false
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
        save.setText(saveLabel)
        save.isEnabled = complete
        more.visibility = if (user != null) View.VISIBLE else View.GONE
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
        val parts = listOf(R.string.studio_fill, R.string.studio_chip, R.string.studio_text).map(::getString)
        panel.addView(segmentBar(parts, candidatePart) {
            if (candidatePart != it) {
                candidatePart = it
                showPanel()
            }
        }, fillWidth())
        if (candidatePart == 1) {
            chipPanel()
            return
        }
        if (candidatePart == 2) {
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

    /** 每个候选词自己的底色、圆角和描边 */
    private fun chipPanel() {
        val opacity = ValueRow(
            this, getString(R.string.studio_opacity), draft.style.chipOpacity, KeyboardStyle.OPACITY_RANGE, "%", 5,
            { style("chip_opacity") { copy(chipOpacity = it) } }, history::seal,
        )
        panel.addView(
            ColorPanel(this, KEY_SWATCHES, draft.style.chipColor, { preview.builtinColor(KeyboardStyle.CHIP_BACK, draft.style.copy(chipColor = null)) }, { c ->
                style("chip") { withChipColor(c) }
                opacity.show(draft.style.chipOpacity)
            }, history::seal),
            fillWidth(px(2)),
        )
        panel.addView(opacity)
        panel.addView(ValueRow(this, getString(R.string.studio_corner), draft.style.chipCorner, KeyboardStyle.CHIP_CORNER_RANGE, "", 1, { style("chip_corner") { copy(chipCorner = it) } }, history::seal))
        val line = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            addView(label(getString(R.string.studio_stroke_color), 12f, themeColor(MR.attr.colorOnSurfaceVariant)), fillWidth(px(6)))
            addView(
                ColorPanel(context, TEXT_SWATCHES, draft.style.chipStrokeColor, { autoText(KeyboardStyle.CHIP_LINE) { copy(chipStrokeColor = null) } }, { c -> style("chip_line") { copy(chipStrokeColor = c) } }, history::seal),
                fillWidth(),
            )
            visibility = if (draft.style.chipStroke > 0) View.VISIBLE else View.GONE
        }
        panel.addView(ValueRow(this, getString(R.string.studio_stroke), draft.style.chipStroke, KeyboardStyle.STROKE_RANGE, "", 1, {
            style("chip_stroke") { copy(chipStroke = it) }
            line.visibility = if (it > 0) View.VISIBLE else View.GONE
        }, history::seal))
        panel.addView(line)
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
        presetRows(StudioPreset.ALL.map { preset ->
            val picture = pictures.getOrPut(preset.id) { Optional.ofNullable(preset.picture(this, preview.ratio)) }.orElse(null)
            presetCell(preset.id, getString(preset.name), PresetThumb(this, preset.applyTo(draft.style), picture?.bitmap)) {
                val style = preset.applyTo(draft.style)
                select(if (picture == null) draft.copy(style = style, preset = preset.id) else StudioDraft(style, picture, preset = preset.id))
            }
        })
        if (users.isEmpty()) return
        panel.addView(View(this).apply { setBackgroundColor(themeColor(MR.attr.colorOutlineVariant)) }, LinearLayout.LayoutParams(MATCH_PARENT, px(1)).apply {
            setMargins(px(4), px(8), px(4), px(8))
        })
        presetRows(users.map { preset ->
            val thumb = thumbs.getOrPut(preset.id) { Optional.ofNullable(KeyboardPresets.thumb(preset.id)) }.orElse(null)
            presetCell(preset.id, preset.name, PresetThumb(this, preset.style, thumb)) { select(preset) }
        })
    }

    private fun presetRows(cells: List<View>) = cells.chunked(PRESETS_PER_ROW).forEach { row ->
        panel.addView(LinearLayout(this).apply {
            (row + List(PRESETS_PER_ROW - row.size) { Space(context) }).forEach { addView(it, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f)) }
        })
    }

    /** 选中的描边，改过的名字后面加个点 */
    private fun presetCell(id: String, name: String, thumb: PresetThumb, onClick: () -> Unit) = LinearLayout(this).apply {
        val picked = id == draft.preset
        val primary = themeColor(androidx.appcompat.R.attr.colorPrimary)
        orientation = LinearLayout.VERTICAL
        setPadding(px(4), px(4), px(4), px(4))
        contentDescription = name
        isSelected = picked
        if (picked) {
            background = GradientDrawable().apply {
                cornerRadius = dpf(12f)
                setStroke(px(2), primary)
            }
        }
        addView(thumb, fillWidth())
        addView(label(if (picked && edited) "$name •" else name, 11.5f, if (picked) primary else themeColor(MR.attr.colorOnSurface)).apply {
            gravity = Gravity.CENTER
            isSingleLine = true
            ellipsize = TextUtils.TruncateAt.END
        }, fillWidth(px(4)))
        setOnClickListener { onClick() }
    }

    private fun select(value: StudioDraft) {
        loading?.cancel()
        change(value)
        showPanel()
    }

    private fun select(preset: UserPreset) {
        if (preset.style.background != BackgroundMode.IMAGE) {
            select(draft.copy(style = preset.style.copy(image = draft.style.image), preset = preset.id))
            return
        }
        loading?.cancel()
        loading = lifecycleScope.launch {
            val picture = withContext(Dispatchers.IO) { StudioPicture.read(KeyboardPresets.picture(preset.id)) }
            change(StudioDraft(preset.style, picture, KeyboardImage.crop(preset.style.image), preset.id))
            if (picture == null) {
                toast(R.string.studio_image_missing)
                tabs.getTabAt(TAB_BACKGROUND)?.select()
            } else {
                showPanel()
            }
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
            val picture = withContext(Dispatchers.IO) { KeyboardImage.decode(this@KeyboardStudioActivity, uri)?.let { StudioPicture(it, source = null) } }
            if (picture == null) {
                toast(R.string.studio_image_failed)
                return@launch
            }
            change(draft.copy(style = draft.style.copy(background = BackgroundMode.IMAGE), picture = picture, crop = ImageCrop()))
            if (tabs.selectedTabPosition == TAB_BACKGROUND) showPanel() else tabs.getTabAt(TAB_BACKGROUND)?.select()
        }
    }

    /** 草稿和选中的预设不一样；不属于任何预设时也算 */
    private val edited: Boolean
        get() {
            val id = draft.preset
            return !(user?.let(draft::looksLike) ?: StudioPreset.ALL.find { it.id == id }?.let(draft::looksLike) ?: false)
        }

    private val user get() = users.find { it.id == draft.preset }

    /** 选了图片背景却没有图（预设来自别的设备）时，要先选图 */
    private val complete get() = draft.style.background != BackgroundMode.IMAGE || draft.picture != null

    private val saveLabel
        get() = when {
            !edited -> R.string.studio_use
            user != null -> R.string.studio_update
            else -> R.string.studio_save_as
        }

    private fun save() {
        val preset = user
        when {
            !edited -> apply(draft.preset, null)
            preset != null -> apply(preset.id, preset.name)
            else -> saveAs()
        }
    }

    private fun saveAs() {
        val from = user?.name ?: StudioPreset.ALL.find { it.id == draft.preset }?.let { getString(it.name) } ?: getString(R.string.studio_my_preset)
        if (users.size < KeyboardPresets.MAX_COUNT) {
            askName(KeyboardPresets.freeName(from, names()), names()) { apply(KeyboardPresets.newId(), it) }
            return
        }
        // 存满了就换掉一个，改好的样式不至于没处放
        pickSheet("layers_outline", getString(R.string.studio_presets_full, KeyboardPresets.MAX_COUNT), users.map { it.name }, selected = -1) { index ->
            val old = users[index]
            val taken = names(except = old.id)
            askName(KeyboardPresets.freeName(from, taken), taken) { apply(old.id, it) }
        }
    }

    private fun names(except: String? = null) = StudioPreset.ALL.map { getString(it.name) } + users.filter { it.id != except }.map { it.name }

    /** 留空用原来的名字，重名的在后面加序号 */
    private fun askName(initial: String, taken: List<String>, onName: (String) -> Unit) =
        askValue(getString(R.string.studio_preset_name), initial, number = false) { text ->
            onName(KeyboardPresets.freeName(text.trim().take(NAME_LIMIT).ifEmpty { initial }, taken))
        }

    private fun showMore(anchor: View) {
        val preset = user ?: return
        PopupMenu(this, anchor, Gravity.END).apply {
            menu.add(R.string.studio_save_as).setEnabled(complete).setOnMenuItemClickListener { saveAs(); true }
            menu.add(R.string.studio_rename).setOnMenuItemClickListener {
                askName(preset.name, names(except = preset.id)) {
                    KeyboardPresets.rename(prefs, preset.id, it)
                    reloadPresets()
                }
                true
            }
            menu.add(R.string.delete).setOnMenuItemClickListener { confirmDelete(preset); true }
        }.show()
    }

    private fun confirmDelete(preset: UserPreset) = settingsSheet(
        icon = "delete_outline",
        title = getString(R.string.studio_delete_preset, preset.name),
        message = getString(R.string.studio_delete_preset_hint),
        confirm = SheetButton(getString(R.string.delete)) {
            KeyboardPresets.remove(prefs, preset.id)
            reloadPresets()
        },
        cancel = getString(android.R.string.cancel),
        destructive = true,
    ).show()

    private fun reloadPresets() {
        users = KeyboardPresets.all(prefs)
        refresh()
        showPanel()
    }

    /** 把草稿用到键盘上并关闭；[name] 不为空时先存进编号为 [id] 的预设 */
    private fun apply(id: String, name: String?) {
        if (saving || !complete) return
        val value = draft
        val ratio = preview.ratio
        val picture = value.picture?.takeIf { value.style.background == BackgroundMode.IMAGE }
        saving = true
        lifecycleScope.launch {
            val token = withContext(Dispatchers.IO) {
                if (name != null) {
                    val image = picture?.let { KeyboardImage.token(System.currentTimeMillis().toString(), it.isDark(value.crop, ratio), value.crop) }
                    val preset = UserPreset(id, name, value.style.copy(image = image.orEmpty()))
                    if (!KeyboardPresets.put(prefs, preset, picture?.bitmap, picture?.source, ratio)) return@withContext null
                }
                when {
                    // 没用图片时，标记仍要对应键盘那份图
                    picture == null -> saved.style.image
                    picture === saved.picture && value.crop == saved.crop && KeyboardImage.exists(saved.style.image) && KeyboardImage.fits(ratio) -> saved.style.image
                    else -> KeyboardImage.save(picture.bitmap, value.crop, ratio, isNew = picture.source == null || picture.source != KeyboardImage.originalSource())
                }
            }
            saving = false
            if (token == null) {
                toast(R.string.studio_save_failed)
                return@launch
            }
            value.style.copy(image = token).save(prefs)
            prefs.activePreset.setValue(id)
            finish()
        }
    }

    private fun close() {
        if (draft.looksLike(saved)) {
            finish()
            return
        }
        settingsSheet(
            icon = "alert_outline",
            title = getString(R.string.suzu_formula_discard),
            confirm = if (complete) SheetButton(getString(saveLabel)) { save() } else null,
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
        const val NAME_LIMIT = 20
        const val DISABLED_ALPHA = 0.35f

        val TEXT_SWATCHES = listOf("#FFFFFF", "#000000", "#5F6368", "#3266A0", "#2F7D5B", "#C2477F", "#D9822B", "#FFE08A", "#BFE3FF")
        val DIM_SWATCHES = listOf("#FFFFFF", "#000000", "#F3DCE6", "#CFE6D8", "#D9E3F0", "#4A4270", "#2F574B", "#22303F")
        val BACK_SWATCHES = listOf("#FFFFFF", "#D9E3F0", "#CFE6D8", "#F3DCE6", "#EFEDE8", "#E4DDF4", "#231F35", "#17302A", "#22303F", "#101114")
        val KEY_SWATCHES = listOf("#FFFFFF", "#F4FBF6", "#E4DDF4", "#F6E3D7", "#4A4270", "#2F574B", "#3B5068", "#2A2C31")
        val FUNC_SWATCHES = listOf("#FFFFFF", "#D7E0EE", "#BBDCC8", "#E9C7D8", "#DED8EE", "#6C5CE7", "#3A335C", "#244339", "#1E2229")
    }
}
