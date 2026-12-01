package com.osfans.trime.data.prefs

import android.content.SharedPreferences
import io.kotest.core.spec.style.StringSpec
import io.kotest.matchers.shouldBe
import java.lang.reflect.Proxy

class PreferenceDelegateTest : StringSpec({
    "回调中新注册的监听器从下一次变更开始收到通知" {
        val preferences = Proxy.newProxyInstance(
            SharedPreferences::class.java.classLoader,
            arrayOf(SharedPreferences::class.java),
        ) { _, method, args ->
            check(method.name == "getBoolean")
            args[1]
        } as SharedPreferences
        val delegate = PreferenceDelegate(preferences, "key", false)
        val notified = mutableListOf<Int>()
        val added = PreferenceDelegate.OnChangeListener<Boolean> { _, _ -> notified += 2 }
        val original = List(2) { index ->
            PreferenceDelegate.OnChangeListener<Boolean> { _, _ ->
                notified += index
                delegate.registerOnChangeListener(added)
            }
        }
        original.forEach(delegate::registerOnChangeListener)

        delegate.notifyChange()
        notified.sorted() shouldBe listOf(0, 1)

        notified.clear()
        delegate.notifyChange()
        notified.sorted() shouldBe listOf(0, 1, 2)
    }
})
