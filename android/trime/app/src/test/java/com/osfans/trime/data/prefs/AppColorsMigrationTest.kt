package com.osfans.trime.data.prefs

import io.kotest.core.spec.style.StringSpec
import io.kotest.matchers.shouldBe

class AppColorsMigrationTest : StringSpec({
    "either legacy switch enables app colors" {
        AppPrefs.Keyboard.legacyAppColors(true, null) shouldBe true
        AppPrefs.Keyboard.legacyAppColors(false, true) shouldBe true
    }

    "an explicit legacy off remains off, and absent preferences stay absent" {
        AppPrefs.Keyboard.legacyAppColors(false, false) shouldBe false
        AppPrefs.Keyboard.legacyAppColors(null, false) shouldBe false
        AppPrefs.Keyboard.legacyAppColors(null, null) shouldBe null
    }
})
