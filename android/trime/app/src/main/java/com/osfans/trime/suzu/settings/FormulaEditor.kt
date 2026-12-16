// SPDX-FileCopyrightText: 2026 1zumiii
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.settings

import android.os.Build
import android.text.InputType
import android.view.DragEvent
import android.view.View
import android.widget.LinearLayout
import androidx.core.view.ViewCompat
import androidx.core.view.isVisible
import com.google.android.material.R as MR
import com.google.android.material.chip.Chip
import com.google.android.material.chip.ChipGroup
import com.google.android.material.materialswitch.MaterialSwitch
import com.osfans.trime.R
import com.osfans.trime.suzu.settings.FormulaYamlCodec.RuleKind
import com.osfans.trime.ui.common.LabeledField
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.onTextChanged
import com.osfans.trime.ui.common.settingsSheet
import com.osfans.trime.ui.common.themeColor

internal class FormulaEditor(
    private val ui: WorkshopViews,
    private val draft: FormulaDraft,
) {
    private val ctx = ui.ctx
    private val kind = draft.original.kind
    private val blocks = draft.blocks
    private val preview = ui.title("")
    private val meaning = ui.label("")
    private val canvas = ChipGroup(ctx)
    private val error = ui.label("", color = androidx.appcompat.R.attr.colorError)
    private val transliterator by lazy {
        if (Build.VERSION.SDK_INT >= 29) runCatching {
            android.icu.text.Transliterator.getInstance("Han-Latin")
        }.getOrNull() else null
    }

    private fun pinyin(text: String): String {
        if (Build.VERSION.SDK_INT < 29) return ""
        return plainPinyin(transliterator?.transliterate(text).orEmpty())
    }

    private fun field(label: Int, value: String, update: (String) -> Unit) =
        LabeledField(ctx, ctx.getString(label), value).apply {
            input.isSingleLine = true
            input.onTextChanged {
                update(input.text.toString())
                refresh()
            }
        }

    fun content(): LinearLayout = with(ui) {
        column().apply {
            place(field(R.string.suzu_formula_name, draft.name) { draft.name = it }.view)
            if (kind == RuleKind.ALIAS) {
                val spelling = field(R.string.suzu_formula_pinyin, draft.reading) { draft.reading = it }
                val output = field(R.string.suzu_formula_output, draft.output) {
                    val auto = draft.reading.isBlank() || draft.reading == pinyin(draft.output)
                    draft.output = it
                    if (auto) spelling.input.setText(pinyin(it))
                }
                place(output.view)
                place(spelling.view)
            } else {
                if (kind == RuleKind.SET) {
                    val words = field(R.string.suzu_formula_words, draft.words) { draft.words = it }
                    words.input.apply {
                        isSingleLine = false
                        inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_MULTI_LINE
                        minLines = 2
                        maxLines = 6
                        setText(draft.words)
                    }
                    words.view.placeholderText = ctx.getString(R.string.suzu_formula_words_hint)
                    words.view.helperText = ctx.getString(R.string.suzu_formula_words_help)
                    place(words.view)
                }
                place(title(ctx.getString(R.string.suzu_formula_pattern)), 20)
                place(ChipGroup(ctx).apply {
                    Block.presets.forEach { (name, preset) ->
                        addView(Chip(ctx).apply {
                            text = name
                            setOnClickListener {
                                blocks.clear()
                                blocks.addAll(preset)
                                renderBlocks()
                            }
                        })
                    }
                }, 4)
                place(card().apply {
                    canvas.minimumHeight = dp(52)
                    addView(canvas)
                    place(row().apply {
                        addView(button("+ A") { blocks.add(Block.A); renderBlocks() })
                        place(button("+ B") { blocks.add(Block.B); renderBlocks() }, 6)
                        place(button("+ " + ctx.getString(R.string.suzu_formula_literal)) { insertText() }, 6)
                    }, 6)
                    place(label(ctx.getString(R.string.suzu_formula_hint)), 6)
                }, 4)
                renderBlocks()
            }
            place(card(hero = true).apply {
                addView(label(ctx.getString(R.string.suzu_formula_preview)))
                if (kind == RuleKind.INVERSE) {
                    place(field(R.string.suzu_formula_sample, draft.sample) { draft.sample = it }.view)
                }
                place(preview, 8)
            }, 16)
            if (kind != RuleKind.ALIAS) {
                place(MaterialSwitch(ctx).apply {
                    text = ctx.getString(R.string.suzu_formula_restore)
                    isChecked = draft.restore
                    setOnCheckedChangeListener { _, checked ->
                        draft.restore = checked
                        refresh()
                    }
                })
                addView(meaning)
            }
            place(error)
            refresh()
        }
    }

    private fun refresh() {
        error.isVisible = false
        val sample = when (kind) {
            RuleKind.INVERSE -> draft.sample.trim()
            RuleKind.SET -> draft.words.trim().takeWhile { !it.isWhitespace() && it !in ",，" }
            RuleKind.ALIAS -> draft.reading
        }
        val result = if (kind == RuleKind.ALIAS) draft.output else blocks.preview(sample)
        preview.text = when {
            sample.isBlank() -> blocks.joinToString("") { it.label }
            kind == RuleKind.SET && result.isEmpty() && Block.B in blocks -> ctx.getString(R.string.suzu_formula_two)
            else -> sample + "  →  " + result.ifEmpty { "—" }
        }
        meaning.isVisible = kind != RuleKind.ALIAS && result.isNotBlank()
        meaning.text = ctx.getString(R.string.suzu_formula_meaning, if (draft.restore) sample else result)
    }

    private fun insertText() {
        val literal = LabeledField(ctx, ctx.getString(R.string.suzu_formula_literal), "")
        val spelling = LabeledField(ctx, ctx.getString(R.string.suzu_formula_pinyin), "")
        val body = with(ui) { column().apply { addView(literal.view); place(spelling.view) } }
        ctx.settingsSheet(
            "plus", ctx.getString(R.string.suzu_formula_literal), body = body,
            confirm = SheetButton(ctx.getString(R.string.suzu_formula_insert)) {
                blocks.add(Block(literal.input.text.toString().trim(), plainPinyin(spelling.input.text.toString())))
                renderBlocks()
            },
            cancel = ctx.getString(android.R.string.cancel),
            configureConfirm = { button ->
                button.isEnabled = false
                spelling.input.onTextChanged {
                    button.isEnabled = !literal.input.text.isNullOrBlank() && !spelling.input.text.isNullOrBlank()
                }
                literal.input.onTextChanged { spelling.input.setText(pinyin(literal.input.text.toString())) }
            },
        ).show()
    }

    private fun move(from: Int, to: Int) {
        if (from !in blocks.indices || to !in blocks.indices || from == to) return
        blocks.add(to, blocks.removeAt(from))
        renderBlocks()
    }

    private fun renderBlocks() {
        canvas.removeAllViews()
        blocks.forEachIndexed { index, block ->
            canvas.addView(Chip(ctx).apply {
                text = block.label
                isCloseIconVisible = true
                closeIconContentDescription = ctx.getString(R.string.suzu_formula_remove, block.label)
                setOnCloseIconClickListener { blocks.removeAt(index); renderBlocks() }
                if (block == Block.A || block == Block.B) {
                    chipBackgroundColor = android.content.res.ColorStateList.valueOf(ctx.themeColor(MR.attr.colorPrimaryContainer))
                    setTextColor(ctx.themeColor(MR.attr.colorOnPrimaryContainer))
                }
                setOnLongClickListener {
                    ViewCompat.startDragAndDrop(it, android.content.ClipData.newPlainText("", ""), View.DragShadowBuilder(it), it, 0)
                }
                setOnDragListener { target, event ->
                    val source = event.localState as? View
                    if (source?.parent !== canvas) return@setOnDragListener false
                    when (event.action) {
                        DragEvent.ACTION_DRAG_ENTERED -> target.alpha = 0.5f
                        DragEvent.ACTION_DRAG_EXITED, DragEvent.ACTION_DRAG_ENDED -> target.alpha = 1f
                        DragEvent.ACTION_DROP -> move(canvas.indexOfChild(source), index)
                    }
                    true
                }
                if (index > 0) ViewCompat.addAccessibilityAction(this, ctx.getString(R.string.suzu_formula_move_left)) { _, _ ->
                    move(index, index - 1)
                    true
                }
                if (index < blocks.lastIndex) ViewCompat.addAccessibilityAction(this, ctx.getString(R.string.suzu_formula_move_right)) { _, _ ->
                    move(index, index + 1)
                    true
                }
            })
        }
        refresh()
    }

    fun showError(message: String) {
        error.text = message
        error.isVisible = true
        error.post { error.requestRectangleOnScreen(android.graphics.Rect(0, 0, error.width, error.height)) }
    }

    fun document(doc: FormulaYamlCodec.Document): FormulaYamlCodec.Document? {
        val entries = if (kind == RuleKind.SET) parseWords(draft.words, ::pinyin) else emptyList()
        val problem = when {
            kind == RuleKind.ALIAS && (draft.output.isBlank() || draft.reading.isBlank()) -> R.string.suzu_formula_incomplete
            kind == RuleKind.INVERSE && (Block.A !in blocks || Block.B !in blocks) -> R.string.suzu_formula_bad_pattern
            kind == RuleKind.SET && (entries.isEmpty() || entries.any { it.pinyin.isBlank() } || blocks.isEmpty()) -> R.string.suzu_formula_incomplete
            entries.any { blocks.preview(it.word).isEmpty() } -> R.string.suzu_formula_two
            else -> return draft.applyTo(doc, entries)
        }
        showError(ctx.getString(problem))
        return null
    }
}
