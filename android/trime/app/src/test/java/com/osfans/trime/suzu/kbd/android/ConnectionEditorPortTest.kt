package com.osfans.trime.suzu.kbd.android

import android.view.inputmethod.InputConnection
import com.osfans.trime.suzu.kbd.EffectLog
import io.kotest.core.spec.style.StringSpec
import io.kotest.matchers.collections.shouldNotContain
import io.kotest.matchers.shouldBe
import java.lang.reflect.Proxy

// 只模拟光标换词替换用到的几个调用：文字、光标，以及调用记录
private class FakeEditor(text: String, var cursor: Int) {
    val doc = StringBuilder(text)
    val calls = mutableListOf<String>()

    val connection: InputConnection =
        Proxy.newProxyInstance(InputConnection::class.java.classLoader, arrayOf(InputConnection::class.java)) { _, m, args ->
            calls += m.name
            when (m.name) {
                "deleteSurroundingText" -> {
                    val before = args[0] as Int
                    val after = args[1] as Int
                    doc.delete(cursor, cursor + after)
                    doc.delete(cursor - before, cursor)
                    cursor -= before
                    true
                }
                "commitText" -> {
                    val t = args[0].toString()
                    doc.insert(cursor, t)
                    cursor += t.length
                    true
                }
                else -> if (m.returnType == java.lang.Boolean.TYPE) true else null
            }
        } as InputConnection
}

class ConnectionEditorPortTest : StringSpec({
    "以光标为基准替换跨过光标的原词，不依赖组字区域" {
        val e = FakeEditor("我们今天去公圆散步", cursor = 6)   // 光标在“公|圆”之间
        val port = ConnectionEditorPort({ e.connection }, EffectLog.NoOp)
        port.replaceAroundCursor(1, 1, "公园") shouldBe true
        e.doc.toString() shouldBe "我们今天去公园散步"
        e.cursor shouldBe 7
        e.calls shouldNotContain "setComposingRegion"
        e.calls.first() shouldBe "beginBatchEdit"
        e.calls.last() shouldBe "endBatchEdit"
    }

    "原词在光标后（词首正好在光标处）" {
        val e = FakeEditor("天起很好", cursor = 0)
        val port = ConnectionEditorPort({ e.connection }, EffectLog.NoOp)
        port.replaceAroundCursor(0, 2, "天气") shouldBe true
        e.doc.toString() shouldBe "天气很好"
    }

    "负数范围不改宿主" {
        val e = FakeEditor("天起很好", cursor = 0)
        val port = ConnectionEditorPort({ e.connection }, EffectLog.NoOp)
        port.replaceAroundCursor(-1, 2, "天气") shouldBe false
        e.calls.isEmpty() shouldBe true
    }
})
