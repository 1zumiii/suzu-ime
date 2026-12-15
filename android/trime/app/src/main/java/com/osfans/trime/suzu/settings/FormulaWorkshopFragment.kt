/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import android.os.Bundle
import android.text.InputType
import android.widget.LinearLayout
import android.widget.TextView
import androidx.appcompat.app.AlertDialog
import com.osfans.trime.R
import com.osfans.trime.core.Rime
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.ui.common.LabeledField
import com.osfans.trime.ui.common.PaddingPreferenceFragment
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.mdiIcon
import com.osfans.trime.ui.common.settingsSheet
import com.osfans.trime.util.addCategory
import com.osfans.trime.util.addPreference
import com.osfans.trime.util.toast
import org.json.JSONObject

/**
 * 造词工坊：管理用户目录下的 suzu_variants.yaml，与原生核心共用同一套校验与预览结果。
 * 默认空规则，原子保存后在下次组字生效，不影响原有 emoji_custom.txt。
 */
object FormulaWorkshopStore {
    const val FILE_NAME = "suzu_variants.yaml"
    private val file get() = DataManager.userDataDir.resolve(FILE_NAME)

    data class Diagnostic(val line: Int, val code: String, val message: String)
    data class PreviewItem(
        val ruleId: String,
        val kind: String,
        val spelling: String,
        val surface: String,
        val semantic: String,
        val hasConflict: Boolean,
        val conflictNote: String,
    )
    data class Validation(
        val ok: Boolean,
        val errors: List<Diagnostic>,
        val warnings: List<Diagnostic>,
        val previews: List<PreviewItem>,
        val compiledItems: Int,
        val inverseRules: Int,
    )

    fun load(): String = runCatching {
        if (file.exists()) file.readText() else ""
    }.getOrDefault("")

    fun validate(yaml: String): Validation {
        val raw = runCatching { Rime.validateFormulaYaml(yaml) }.getOrDefault("")
        if (raw.isBlank()) {
            return Validation(false, listOf(Diagnostic(0, "jni_error", "校验服务未就绪")), emptyList(), emptyList(), 0, 0)
        }
        return runCatching {
            val obj = JSONObject(raw)
            val errors = buildList {
                val arr = obj.optJSONArray("errors")
                if (arr != null) {
                    for (i in 0 until arr.length()) {
                        val e = arr.getJSONObject(i)
                        add(Diagnostic(e.optInt("line"), e.optString("code"), e.optString("message")))
                    }
                }
            }
            val warnings = buildList {
                val arr = obj.optJSONArray("warnings")
                if (arr != null) {
                    for (i in 0 until arr.length()) {
                        val w = arr.getJSONObject(i)
                        add(Diagnostic(w.optInt("line"), w.optString("code"), w.optString("message")))
                    }
                }
            }
            val previews = buildList {
                val arr = obj.optJSONArray("previews")
                if (arr != null) {
                    for (i in 0 until arr.length()) {
                        val p = arr.getJSONObject(i)
                        add(
                            PreviewItem(
                                ruleId = p.optString("rule_id"),
                                kind = p.optString("kind"),
                                spelling = p.optString("spelling"),
                                surface = p.optString("surface"),
                                semantic = p.optString("semantic"),
                                hasConflict = p.optBoolean("has_conflict"),
                                conflictNote = p.optString("conflict_note"),
                            ),
                        )
                    }
                }
            }
            val stats = obj.optJSONObject("stats")
            Validation(
                ok = obj.optBoolean("ok"),
                errors = errors,
                warnings = warnings,
                previews = previews,
                compiledItems = stats?.optInt("compiled_items") ?: 0,
                inverseRules = stats?.optInt("inverse_rules") ?: 0,
            )
        }.getOrElse {
            Validation(false, listOf(Diagnostic(0, "parse_error", it.message ?: "校验结果解析失败")), emptyList(), emptyList(), 0, 0)
        }
    }

    fun save(yaml: String): Validation {
        val res = validate(yaml)
        require(res.ok) {
            res.errors.joinToString("；") { e ->
                if (e.line > 0) "第 ${e.line} 行：${e.message}" else e.message
            }
        }
        val trimmed = yaml.trim()
        if (trimmed.isEmpty()) {
            if (file.exists()) file.delete()
            return res
        }
        val tmp = DataManager.userDataDir.resolve("$FILE_NAME.tmp")
        tmp.writeText(yaml)
        if (!tmp.renameTo(file)) {
            file.writeText(tmp.readText())
            tmp.delete()
        }
        return res
    }
}

class FormulaWorkshopFragment : PaddingPreferenceFragment() {
    override fun onCreatePreferences(
        savedInstanceState: Bundle?,
        rootKey: String?,
    ) {
        build()
    }

    private fun build() {
        val ctx = requireContext()
        val yaml = FormulaWorkshopStore.load()
        val v = FormulaWorkshopStore.validate(yaml)

        preferenceScreen = preferenceManager.createPreferenceScreen(ctx).apply {
            addCategory(getString(R.string.suzu_formula_cat_quick)) {
                addPreference(
                    title = getString(R.string.suzu_formula_add_inverse),
                    summary = getString(R.string.suzu_formula_add_inverse_summary),
                ) { showAddInverseSheet(yaml) }
                addPreference(
                    title = getString(R.string.suzu_formula_add_set),
                    summary = getString(R.string.suzu_formula_add_set_summary),
                ) { showAddSetSheet(yaml) }
                addPreference(
                    title = getString(R.string.suzu_formula_add_alias),
                    summary = getString(R.string.suzu_formula_add_alias_summary),
                ) { showAddAliasSheet(yaml) }
                addPreference(
                    title = getString(R.string.suzu_formula_edit_yaml),
                    summary = if (yaml.isBlank()) {
                        getString(R.string.suzu_formula_empty_summary)
                    } else {
                        getString(R.string.suzu_formula_stats_summary, v.compiledItems, v.inverseRules)
                    },
                ) { showYamlEditorSheet(yaml) }
                getPreference(preferenceCount - 1).mdiIcon("file_document_edit_outline")
            }

            if (v.errors.isNotEmpty()) {
                addCategory(getString(R.string.suzu_formula_cat_errors)) {
                    for (e in v.errors) {
                        val msg = if (e.line > 0) "第 ${e.line} 行：${e.message}" else e.message
                        addPreference(msg) { showYamlEditorSheet(yaml) }
                    }
                }
            }

            if (v.warnings.isNotEmpty()) {
                addCategory(getString(R.string.suzu_formula_cat_warnings)) {
                    for (w in v.warnings) {
                        val msg = if (w.line > 0) "第 ${w.line} 行：${w.message}" else w.message
                        addPreference(msg) { showYamlEditorSheet(yaml) }
                    }
                }
            }

            addCategory(getString(R.string.suzu_formula_cat_preview)) {
                if (v.previews.isEmpty()) {
                    addPreference(getString(R.string.suzu_formula_no_preview)) {}
                } else {
                    for (p in v.previews.take(30)) {
                        val sum = buildString {
                            if (p.semantic.isNotEmpty()) append("上文：${p.semantic}")
                            if (p.hasConflict) {
                                if (isNotEmpty()) append(" · ")
                                append("重码：${p.conflictNote}")
                            }
                        }
                        addPreference(
                            title = "${p.spelling} → ${p.surface}",
                            summary = sum.ifEmpty { null },
                        ) {}
                    }
                }
            }

            if (yaml.isNotBlank()) {
                addCategory(getString(R.string.suzu_formula_cat_actions)) {
                    addPreference(getString(R.string.suzu_formula_clear)) {
                        AlertDialog.Builder(ctx)
                            .setTitle(R.string.suzu_formula_clear)
                            .setMessage(R.string.suzu_formula_clear_confirm)
                            .setNegativeButton(android.R.string.cancel, null)
                            .setPositiveButton(android.R.string.ok) { _, _ ->
                                saveWithConfirmation("")
                            }
                            .show()
                    }
                }
            }
        }
    }

    private fun ensureHeader(yaml: String): String {
        val trimmed = yaml.trim()
        if (trimmed.isEmpty()) return "version: 1\nrules:\n"
        var out = yaml
        if (!out.endsWith("\n")) out += "\n"
        if (!out.contains("rules:")) out += "rules:\n"
        return out
    }

    private fun nextId(yaml: String, prefix: String): String {
        var idx = 1
        while (yaml.contains("id: $prefix-$idx")) idx++
        return "$prefix-$idx"
    }

    private fun showAddInverseSheet(currentYaml: String) {
        val ctx = requireContext()
        val choices = arrayOf("AA又BB（上文还原原词）", "AABB（上文还原原词）", "AA又BB（上文沿用原文）", "AABB（上文沿用原文）")
        AlertDialog.Builder(ctx)
            .setTitle(R.string.suzu_formula_add_inverse)
            .setItems(choices) { _, which ->
                val tmpl = if (which == 0 || which == 2) "AA又BB" else "AABB"
                val restore = which < 2
                val base = ensureHeader(currentYaml)
                val rid = nextId(base, if (tmpl == "AA又BB") "open-repeat" else "open-double")
                val block = buildString {
                    append(base)
                    append("  - id: $rid\n    inverse: $tmpl\n")
                    if (restore) append("    context: source\n")
                }
                saveWithConfirmation(block)
            }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    private fun showAddSetSheet(currentYaml: String) {
        val ctx = requireContext()
        val setField = LabeledField(ctx, "词集名称", "elements")
        val wordField = LabeledField(ctx, "源词（1-2 个汉字）", "碳")
        val spField = LabeledField(ctx, "源词读音（空格隔开）", "tan")
        val formField = LabeledField(ctx, "输出模板", "{1}基米")
        val rspField = LabeledField(ctx, "触发读音模板", "{1} ji mi")
        val pad = (16 * ctx.resources.displayMetrics.density).toInt()
        val box = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            listOf(setField, wordField, spField, formField, rspField).forEachIndexed { i, f ->
                addView(
                    f.view,
                    LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                        if (i > 0) topMargin = pad / 2
                    },
                )
            }
        }
        ctx.settingsSheet(
            icon = "auto_fix",
            title = getString(R.string.suzu_formula_add_set),
            message = getString(R.string.suzu_formula_add_set_summary),
            body = box,
            confirm = SheetButton(getString(R.string.suzu_save)) {
                val sn = setField.input.text.toString().trim()
                val sw = wordField.input.text.toString().trim()
                val sp = spField.input.text.toString().trim()
                val fm = formField.input.text.toString().trim()
                val rsp = rspField.input.text.toString().trim()
                if (sn.isEmpty() || sw.isEmpty() || sp.isEmpty() || fm.isEmpty() || rsp.isEmpty()) return@SheetButton
                val pair = "[$sw, \"$sp\"]"
                var next = currentYaml
                if (next.isBlank()) {
                    next = "version: 1\nsets:\n  $sn: [$pair]\nrules:\n"
                } else if (!next.contains("sets:")) {
                    next = next.replaceFirst("version: 1\n", "version: 1\nsets:\n  $sn: [$pair]\n")
                } else if (!next.contains("  $sn:")) {
                    next = next.replaceFirst("sets:\n", "sets:\n  $sn: [$pair]\n")
                } else {
                    next = next.replaceFirst("  $sn: [", "  $sn: [$pair, ")
                }
                next = ensureHeader(next)
                val rid = nextId(next, sn)
                next += "  - id: $rid\n    source: $sn\n    form: \"$fm\"\n    spelling: \"$rsp\"\n"
                saveWithConfirmation(next)
            },
            cancel = getString(android.R.string.cancel),
        ).show()
    }

    private fun showAddAliasSheet(currentYaml: String) {
        val ctx = requireContext()
        val formField = LabeledField(ctx, "输出文字", "谷谷歌歌")
        val spField = LabeledField(ctx, "完整拼音（空格隔开）", "gu gu ga ga")
        val pad = (16 * ctx.resources.displayMetrics.density).toInt()
        val box = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            addView(formField.view)
            addView(
                spField.view,
                LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                    topMargin = pad / 2
                },
            )
        }
        ctx.settingsSheet(
            icon = "translate",
            title = getString(R.string.suzu_formula_add_alias),
            message = getString(R.string.suzu_formula_add_alias_summary),
            body = box,
            confirm = SheetButton(getString(R.string.suzu_save)) {
                val sf = formField.input.text.toString().trim()
                val sp = spField.input.text.toString().trim()
                if (sf.isEmpty() || sp.isEmpty()) return@SheetButton
                val base = ensureHeader(currentYaml)
                val rid = nextId(base, "alias")
                val next = base + "  - id: $rid\n    form: \"$sf\"\n    spelling: \"$sp\"\n"
                saveWithConfirmation(next)
            },
            cancel = getString(android.R.string.cancel),
        ).show()
    }

    private fun showYamlEditorSheet(currentYaml: String) {
        val ctx = requireContext()
        val editor = LabeledField(ctx, "suzu_variants.yaml", currentYaml)
        editor.input.inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_MULTI_LINE or InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
        editor.input.minLines = 8
        editor.input.maxLines = 16
        val hint = TextView(ctx).apply {
            text = getString(R.string.suzu_formula_yaml_hint)
            textSize = 12f
        }
        val box = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            addView(editor.view)
            addView(hint)
        }
        ctx.settingsSheet(
            icon = "file_document_edit_outline",
            title = getString(R.string.suzu_formula_edit_yaml),
            message = getString(R.string.suzu_formula_yaml_desc),
            body = box,
            confirm = SheetButton(getString(R.string.suzu_save)) {
                saveWithConfirmation(editor.input.text.toString())
            },
            cancel = getString(android.R.string.cancel),
        ).show()
    }

    private fun saveWithConfirmation(yaml: String) {
        val ctx = requireContext()
        val check = FormulaWorkshopStore.validate(yaml)
        if (!check.ok) {
            val msg = check.errors.joinToString("\n") { e ->
                if (e.line > 0) "第 ${e.line} 行：${e.message}" else e.message
            }
            AlertDialog.Builder(ctx)
                .setTitle(R.string.suzu_formula_save_blocked)
                .setMessage(msg)
                .setPositiveButton(android.R.string.ok, null)
                .show()
            return
        }
        if (check.warnings.isNotEmpty()) {
            val msg = check.warnings.joinToString("\n") { w ->
                if (w.line > 0) "第 ${w.line} 行：${w.message}" else w.message
            }
            AlertDialog.Builder(ctx)
                .setTitle(R.string.suzu_formula_confirm_warnings)
                .setMessage(msg)
                .setNegativeButton(android.R.string.cancel, null)
                .setPositiveButton(R.string.suzu_save) { _, _ ->
                    commitSave(yaml)
                }
                .show()
            return
        }
        commitSave(yaml)
    }

    private fun commitSave(yaml: String) {
        val ctx = requireContext()
        runCatching { FormulaWorkshopStore.save(yaml) }
            .onSuccess {
                build()
                ctx.toast(R.string.suzu_formula_saved)
            }
            .onFailure {
                ctx.toast(it.message ?: getString(R.string.suzu_save_failed))
            }
    }
}
