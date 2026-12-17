/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import android.os.Bundle
import android.view.Gravity
import android.view.LayoutInflater
import android.view.Menu
import android.view.MenuInflater
import android.view.MenuItem
import android.view.View
import android.view.ViewGroup
import android.widget.ImageButton
import android.widget.LinearLayout
import androidx.activity.addCallback
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.widget.Toolbar
import androidx.core.view.MenuProvider
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.widget.NestedScrollView
import androidx.fragment.app.Fragment
import androidx.fragment.app.activityViewModels
import androidx.fragment.app.viewModels
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.ViewModel
import androidx.lifecycle.lifecycleScope
import androidx.recyclerview.widget.LinearLayoutManager
import androidx.recyclerview.widget.RecyclerView
import com.google.android.material.R as MR
import com.google.android.material.materialswitch.MaterialSwitch
import com.osfans.trime.R
import com.osfans.trime.suzu.settings.FormulaYamlCodec.Document
import com.osfans.trime.suzu.settings.FormulaYamlCodec.Rule
import com.osfans.trime.suzu.settings.FormulaYamlCodec.RuleKind
import com.osfans.trime.ui.common.LabeledField
import com.osfans.trime.ui.common.SheetAction
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.actionSheet
import com.osfans.trime.ui.common.mdi
import com.osfans.trime.ui.common.settingsSheet
import com.osfans.trime.ui.common.themeColor
import com.osfans.trime.ui.main.MainViewModel
import com.osfans.trime.util.toast
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

internal class WorkshopState : ViewModel() {
    var draft: FormulaDraft? = null
    var initial: FormulaDraft? = null
    var yaml = ""
    var document = Document()
    var scroll = 0
}

class FormulaWorkshopFragment : Fragment() {
    private val state by viewModels<WorkshopState>()
    private val main by activityViewModels<MainViewModel>()
    private val doc get() = state.document
    private val toolbar get() = requireActivity().findViewById<Toolbar>(R.id.toolbar)
    private val root get() = requireView() as LinearLayout
    private val ui get() = WorkshopViews(requireContext())
    private var editor: FormulaEditor? = null
    private var ready = false
    private var busy = false
    private val cancel get() = getString(android.R.string.cancel)

    private val importFile = registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri == null) return@registerForActivityResult
        val resolver = requireContext().contentResolver
        viewLifecycleOwner.lifecycleScope.launch {
            val result = withContext(Dispatchers.IO) {
                runCatching {
                    val bytes = checkNotNull(resolver.openInputStream(uri)).use { stream ->
                        val buffer = ByteArray(1024 * 1024 + 1)
                        var n = 0
                        while (n < buffer.size) {
                            val size = stream.read(buffer, n, buffer.size - n)
                            if (size < 0) break
                            n += size
                        }
                        require(n < buffer.size)
                        buffer.decodeToString(0, n, throwOnInvalidSequence = true)
                    }
                    decode(bytes).also { require(it.rules.isNotEmpty()) }
                }
            }
            val imported = result.getOrNull() ?: return@launch requireContext().toast(R.string.suzu_formula_invalid)
            requireContext().settingsSheet(
                "file_import", getString(R.string.suzu_formula_replace, imported.rules.size),
                confirm = SheetButton(getString(R.string.suzu_formula_import_file)) { save(imported) },
                cancel = cancel,
            ).show()
        }
    }

    private val exportFile = registerForActivityResult(ActivityResultContracts.CreateDocument("application/x-yaml")) { uri ->
        if (uri == null) return@registerForActivityResult
        val resolver = requireContext().contentResolver
        val yaml = state.yaml
        viewLifecycleOwner.lifecycleScope.launch {
            val ok = withContext(Dispatchers.IO) {
                runCatching { checkNotNull(resolver.openOutputStream(uri, "wt")).use { it.write(yaml.toByteArray()) } }.isSuccess
            }
            requireContext().toast(if (ok) R.string.suzu_formula_saved else R.string.suzu_formula_failed)
        }
    }

    override fun onCreateView(inflater: LayoutInflater, container: ViewGroup?, savedInstanceState: Bundle?) =
        ui.column().apply { setPadding(ui.dp(16), 0, ui.dp(16), ui.dp(16)) }

    override fun onViewCreated(view: View, savedInstanceState: Bundle?) {
        toolbar.addMenuProvider(object : MenuProvider {
            override fun onCreateMenu(menu: Menu, menuInflater: MenuInflater) {
                if (!ready || state.draft != null) return
                menu.add(0, R.string.suzu_formula_import_file, 0, R.string.suzu_formula_import_file)
                if (state.yaml.isNotBlank()) menu.add(0, R.string.suzu_formula_export_file, 1, R.string.suzu_formula_export_file)
            }

            override fun onMenuItemSelected(menuItem: MenuItem): Boolean {
                when (menuItem.itemId) {
                    R.string.suzu_formula_import_file -> importFile.launch(arrayOf("*/*"))
                    R.string.suzu_formula_export_file -> exportFile.launch(FormulaWorkshopStore.FILE_NAME)
                    else -> return false
                }
                return true
            }
        }, viewLifecycleOwner, Lifecycle.State.RESUMED)
        requireActivity().onBackPressedDispatcher.addCallback(viewLifecycleOwner) {
            if (state.draft == null) {
                isEnabled = false
                requireActivity().onBackPressedDispatcher.onBackPressed()
                return@addCallback
            }
            if (busy) return@addCallback
            if (state.draft == state.initial) home() else requireContext().settingsSheet(
                "pencil_outline", getString(R.string.suzu_formula_discard),
                confirm = SheetButton(getString(R.string.suzu_formula_discard_yes)) { home() },
                cancel = cancel, destructive = true,
            ).show()
        }
        val draft = state.draft
        if (draft != null) {
            ready = true
            edit(draft)
        } else load()
    }

    override fun onDestroyView() {
        editor = null
        busy = false
        ready = false
        super.onDestroyView()
    }

    private fun decode(yaml: String): Document {
        if (yaml.isNotBlank()) require(FormulaWorkshopStore.validate(yaml).ok)
        return FormulaYamlCodec.parse(yaml)
    }

    private fun load() {
        root.removeAllViews()
        viewLifecycleOwner.lifecycleScope.launch {
            val result = withContext(Dispatchers.IO) {
                runCatching { FormulaWorkshopStore.load().let { it to decode(it) } }
            }
            val (yaml, document) = result.getOrElse {
                root.addView(ui.title(getString(R.string.suzu_formula_invalid)))
                root.addView(ui.button(getString(R.string.suzu_deleted_retry)) { load() })
                return@launch
            }
            state.yaml = yaml
            state.document = document
            ready = true
            home()
        }
    }

    private fun kindName(kind: RuleKind) = getString(when (kind) {
        RuleKind.INVERSE -> R.string.suzu_formula_inverse
        RuleKind.SET -> R.string.suzu_formula_set
        RuleKind.ALIAS -> R.string.suzu_formula_alias
    })

    private fun displayName(rule: Rule) = rule.name.ifBlank {
        if (rule.kind == RuleKind.ALIAS) rule.form else kindName(rule.kind)
    }

    private fun home() = with(ui) {
        WindowCompat.getInsetsController(requireActivity().window, root).hide(WindowInsetsCompat.Type.ime())
        state.draft = null
        state.initial = null
        editor = null
        main.setToolbarTitle(getString(R.string.suzu_formula_workshop))
        toolbar.invalidateMenu()
        root.removeAllViews()
        val header = column().apply {
            place(card(hero = true).apply {
                addView(title(getString(R.string.suzu_formula_hero)))
                place(row().apply {
                    gravity = Gravity.CENTER
                    addView(tile(Block.A))
                    place(tile(Block.B), 4)
                    place(title("→"), 8)
                    Block.presets.getValue("AABB").forEach { place(tile(it), 4) }
                })
            }, 4)
            place(row().apply {
                flex(column().apply {
                    addView(title(getString(R.string.suzu_formula_mine)))
                    if (doc.rules.isNotEmpty()) addView(label(getString(R.string.suzu_formula_count, doc.rules.count { it.enabled }, doc.rules.size)))
                })
                addView(button(getString(R.string.suzu_formula_new), MR.attr.materialButtonStyle) { chooseType() }.apply {
                    icon = ctx.mdi("plus", currentTextColor)
                })
            }, 20)
            if (doc.rules.isEmpty()) place(label(getString(R.string.suzu_formula_empty)).apply {
                gravity = Gravity.CENTER
                setPadding(0, dp(40), 0, dp(40))
            })
        }
        val list = RecyclerView(ctx).apply {
            layoutManager = LinearLayoutManager(ctx)
            adapter = object : RecyclerView.Adapter<Holder>() {
                override fun getItemCount() = doc.rules.size + 1
                override fun getItemViewType(position: Int) = if (position == 0) 0 else 1
                override fun onCreateViewHolder(parent: ViewGroup, viewType: Int) = Holder(column().apply {
                    layoutParams = RecyclerView.LayoutParams(-1, -2)
                })
                override fun onBindViewHolder(holder: Holder, position: Int) {
                    holder.box.removeAllViews()
                    if (position == 0) {
                        (header.parent as? ViewGroup)?.removeView(header)
                        holder.box.addView(header)
                    } else holder.box.place(ruleCard(doc.rules[position - 1]))
                }
            }
            scrollToPosition(state.scroll.coerceAtMost(doc.rules.size))
            addOnScrollListener(object : RecyclerView.OnScrollListener() {
                override fun onScrolled(recyclerView: RecyclerView, dx: Int, dy: Int) {
                    state.scroll = (layoutManager as LinearLayoutManager).findFirstVisibleItemPosition().coerceAtLeast(0)
                }
            })
        }
        root.addView(list, LinearLayout.LayoutParams(-1, 0, 1f))
        if (doc.rules.any { it.enabled }) root.place(button(getString(R.string.suzu_formula_try)) {
            val input = LabeledField(ctx, getString(R.string.suzu_formula_try_hint), "")
            ctx.settingsSheet("keyboard_outline", getString(R.string.suzu_formula_try), body = input.view,
                cancel = getString(android.R.string.ok)).show()
        })
    }

    private class Holder(val box: LinearLayout) : RecyclerView.ViewHolder(box)

    private fun ruleCard(rule: Rule) = with(ui) {
        val blocks = runCatching { Block.decode(rule) }.getOrNull()
        val titleText = displayName(rule)
        val open = {
            if (blocks == null) ctx.toast(R.string.suzu_formula_unsupported)
            else edit(FormulaDraft(rule, words = doc.sets[rule.source].orEmpty().joinToString("\n") { it.word + " " + it.pinyin }))
        }
        card().apply {
            setPadding(paddingLeft, paddingTop, paddingRight, dp(4))
            setOnClickListener { open() }
            addView(row().apply {
                flex(title(titleText))
                addView(MaterialSwitch(ctx).apply {
                    contentDescription = getString(R.string.suzu_formula_enable, titleText)
                    isChecked = rule.enabled
                    setOnClickListener {
                        isChecked = rule.enabled
                        save(doc.copy(rules = doc.rules.map { if (it == rule) it.copy(enabled = !it.enabled) else it }.toMutableList()))
                    }
                })
            })
            val footer = if (rule.kind == RuleKind.ALIAS) {
                label(rule.spelling + "  →  " + rule.form)
            } else {
                val details = listOfNotNull(
                    kindName(rule.kind).takeIf { titleText != it },
                    getString(R.string.suzu_formula_original).takeIf { rule.restoreContext },
                )
                // 无说明时公式和更多按钮共用一行，长公式改用可换行文本。
                val tileLimit = if (details.isEmpty()) 5 else 6
                val formula = if (blocks != null && blocks.size <= tileLimit && blocks.all { it.label.length <= 1 }) {
                    row().apply { blocks.forEach { place(tile(it), 4) } }
                } else title(blocks?.joinToString("") { it.label } ?: kindName(rule.kind))
                if (details.isEmpty()) formula else {
                    addView(formula)
                    label(details.joinToString(" · "))
                }
            }
            addView(row().apply {
                flex(footer)
                addView(ImageButton(ctx, null, android.R.attr.borderlessButtonStyle).apply {
                    contentDescription = getString(R.string.suzu_formula_more)
                    setImageDrawable(ctx.mdi("dots_vertical", ctx.themeColor(MR.attr.colorOnSurfaceVariant)))
                    setOnClickListener {
                        ctx.actionSheet("auto_fix", titleText, listOf(
                            SheetAction(getString(R.string.suzu_formula_edit_rule), leadingIcon = "pencil_outline") { open() },
                            SheetAction(getString(R.string.suzu_delete), leadingIcon = "delete_outline") { delete(rule) },
                        ), cancel)
                    }
                }, dp(48), dp(48))
            })
        }
    }

    private fun chooseType() {
        requireContext().actionSheet("auto_fix", getString(R.string.suzu_formula_new),
            RuleKind.entries.map { kind ->
                val icon = when (kind) {
                    RuleKind.INVERSE -> "auto_fix"
                    RuleKind.SET -> "book_open_variant"
                    RuleKind.ALIAS -> "alphabetical"
                }
                SheetAction(kindName(kind), leadingIcon = icon, trailingIcon = "chevron_right") {
                    val rule = Rule(FormulaYamlCodec.nextId(doc, "rule"), kind,
                        inverse = if (kind == RuleKind.INVERSE) "AABB" else "",
                        form = if (kind == RuleKind.SET) "{1}{1}{2}{2}" else "",
                        spelling = if (kind == RuleKind.SET) "{1} {1} {2} {2}" else "",
                        restoreContext = kind != RuleKind.ALIAS)
                    edit(FormulaDraft(rule))
                }
            }, cancel)
    }

    private fun edit(draft: FormulaDraft) = with(ui) {
        val existing = doc.rules.any { it.id == draft.original.id }
        state.draft = draft
        if (state.initial == null) state.initial = draft.copy(blocks = draft.blocks.toMutableList())
        main.setToolbarTitle(kindName(draft.original.kind))
        toolbar.invalidateMenu()
        root.removeAllViews()
        val form = FormulaEditor(this, draft)
        editor = form
        root.addView(NestedScrollView(ctx).apply { addView(form.content()) }, LinearLayout.LayoutParams(-1, 0, 1f))
        root.place(button(getString(if (existing) R.string.suzu_save else R.string.suzu_formula_create), MR.attr.materialButtonStyle) {
            form.document(doc)?.let { save(it) }
        })
    }

    private fun delete(rule: Rule) {
        requireContext().settingsSheet("delete_outline", getString(R.string.suzu_formula_delete, displayName(rule)),
            confirm = SheetButton(getString(R.string.suzu_delete)) {
                val remaining = doc.rules.filterNot { it.id == rule.id }.toMutableList()
                val sets = LinkedHashMap(doc.sets)
                if (rule.source.isNotBlank() && remaining.none { it.source == rule.source }) sets.remove(rule.source)
                save(Document(sets, remaining))
            }, cancel = cancel, destructive = true).show()
    }

    private fun save(next: Document, confirmed: Boolean = false) {
        if (busy) return
        busy = true
        val expected = state.yaml
        viewLifecycleOwner.lifecycleScope.launch {
            val (yaml, validation) = withContext(Dispatchers.IO) {
                val yaml = FormulaYamlCodec.serialize(next)
                yaml to FormulaWorkshopStore.validate(yaml)
            }
            busy = false
            if (!validation.ok) {
                val message = validation.errors.firstOrNull()?.message ?: getString(R.string.suzu_formula_incomplete)
                editor?.showError(message) ?: requireContext().toast(message)
                return@launch
            }
            if (!confirmed && validation.warnings.isNotEmpty()) {
                requireContext().settingsSheet("alert_outline", getString(R.string.suzu_formula_warning),
                    message = validation.warnings.take(3).joinToString("\n") { it.message },
                    confirm = SheetButton(getString(R.string.suzu_save)) { save(next, true) }, cancel = cancel).show()
                return@launch
            }
            busy = true
            val saved = withContext(Dispatchers.IO) { runCatching { FormulaWorkshopStore.save(yaml, expected) }.isSuccess }
            busy = false
            if (!saved) return@launch requireContext().toast(R.string.suzu_formula_failed)
            state.yaml = yaml
            state.document = next
            home()
        }
    }
}
