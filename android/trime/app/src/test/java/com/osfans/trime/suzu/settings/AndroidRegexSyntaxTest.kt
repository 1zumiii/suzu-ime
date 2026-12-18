// SPDX-FileCopyrightText: 2026 1zumiii
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.settings

import com.osfans.trime.suzu.settings.FormulaYamlCodec.Rule
import com.osfans.trime.suzu.settings.FormulaYamlCodec.RuleKind
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/**
 * 安卓的正则是 ICU：量词以外未转义的 `}` 直接抛 PatternSyntaxException，而 JVM 单测里能过。
 * 扫描 suzu 源码里的 Regex("...") 字面量，防止再写出只在真机上失败的表达式。
 */
class AndroidRegexSyntaxTest {
    @Test
    fun customFormulaDecodes() {
        val rule = Rule("rule-2", RuleKind.INVERSE, inverse = "custom", form = "{1}{1}的{2}", spelling = "{1} {1} de {2}")
        assertEquals(listOf(Block.A, Block.A, Block("的", "de"), Block.B), Block.decode(rule))
    }

    @Test
    fun noUnescapedClosingBraceInRegexLiterals() {
        val root = File("src/main/java/com/osfans/trime/suzu")
        assertTrue(root.isDirectory)
        val literal = Regex("""Regex\("((?:[^"\\]|\\.)*)"""")
        val bad = root.walk().filter { it.extension == "kt" }.flatMap { file ->
            literal.findAll(file.readText()).map { it.groupValues[1] }
                .filter { !icuSafe(unescapeKotlin(it)) }.map { "${file.name}: $it" }
        }.toList()
        assertTrue(bad.joinToString("\n"), bad.isEmpty())
    }

    private fun unescapeKotlin(s: String) = buildString {
        var i = 0
        while (i < s.length) {
            if (s[i] == '\\' && i + 1 < s.length) {
                append(if (s[i + 1] == 'n') '\n' else s[i + 1])
                i += 2
            } else append(s[i++])
        }
    }

    // `}` 只能结束 {n}、{n,}、{n,m} 量词，或写成 \}
    private fun icuSafe(re: String): Boolean {
        var i = 0
        var inClass = false
        var quantifier = false
        while (i < re.length) {
            val c = re[i]
            when {
                c == '\\' -> i++
                inClass -> if (c == ']') inClass = false
                c == '[' -> inClass = true
                c == '{' -> quantifier = true
                c == '}' -> if (quantifier) quantifier = false else return false
            }
            i++
        }
        return true
    }
}
