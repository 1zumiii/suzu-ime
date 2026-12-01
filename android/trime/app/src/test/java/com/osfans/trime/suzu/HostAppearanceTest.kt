package com.osfans.trime.suzu

import io.kotest.core.spec.style.StringSpec
import io.kotest.matchers.shouldBe

class HostAppearanceTest : StringSpec({
    val darkWeChat =
        """
          Display: mDisplayId=0 (organized)
          mCurrentFocus=Window{19f4088 u0 com.tencent.mm/com.tencent.mm.ui.LauncherUI}
          DisplayFrames w=1080 h=2400 r=0
            mFocusedWindow=Window{19f4088 u0 com.tencent.mm/com.tencent.mm.ui.LauncherUI}
            mTopFullscreenOpaqueWindowState=Window{19f4088 u0 com.tencent.mm/com.tencent.mm.ui.LauncherUI}
              AppearanceRegion{ bounds=[0,0][1080,2400]}
        """.trimIndent()

    "状态栏不是浅色时判为深色" {
        HostAppearance.parse(darkWeChat, "com.tencent.mm") shouldBe true
    }
    "有 LIGHT_STATUS_BARS 时判为浅色" {
        val dump =
            """
              Display: mDisplayId=0
                DisplayFrames w=1080 h=2400
                mFocusedWindow=Window{8ac5ad7 u0 com.example.app/com.example.app.Main}
                  AppearanceRegion{LIGHT_STATUS_BARS | LIGHT_NAVIGATION_BARS bounds=[0,0][1080,2400]}
            """.trimIndent()
        HostAppearance.parse(dump, "com.example.app") shouldBe false
    }
    "分屏时分不清焦点应用在哪块，不给结果" {
        val dump =
            """
              Display: mDisplayId=0
                DisplayFrames w=1080 h=2400
                mFocusedWindow=Window{1 u0 com.example.app/.Main}
                  AppearanceRegion{ bounds=[0,1200][1080,2400]}
                  AppearanceRegion{LIGHT_STATUS_BARS bounds=[0,0][1080,1200]}
            """.trimIndent()
        HostAppearance.parse(dump, "com.example.app") shouldBe null
    }
    "其他显示屏的焦点和外观区域不影响当前应用" {
        val otherDisplay =
            """
              Display: mDisplayId=13
                DisplayFrames w=1080 h=2400
                mFocusedWindow=Window{8ac5ad7 u0 com.example.app/.Main}
                  AppearanceRegion{LIGHT_STATUS_BARS bounds=[0,0][1080,2400]}
            """.trimIndent()
        HostAppearance.parse("$otherDisplay\n$darkWeChat", "com.tencent.mm") shouldBe true
    }
    "分屏只有一个状态栏区域时不采用上半屏的外观" {
        val dump =
            """
              Display: mDisplayId=0
                DisplayFrames w=1080 h=2400
                mFocusedWindow=Window{1 u0 com.example.app/.Main}
                mTopFullscreenOpaqueWindowState=Window{2 u0 com.example.other/.Main}
                  AppearanceRegion{LIGHT_STATUS_BARS bounds=[0,0][1080,1200]}
            """.trimIndent()
        HostAppearance.parse(dump, "com.example.app") shouldBe null
        HostAppearance.parse(
            dump.lineSequence().filterNot { "mTopFullscreenOpaqueWindowState" in it }.joinToString("\n"),
            "com.example.app",
        ) shouldBe null
    }
    "焦点窗口不是当前应用时不给结果" {
        HostAppearance.parse(darkWeChat, "com.discord") shouldBe null
    }
    "输出不认识时不给结果" {
        HostAppearance.parse("", "com.tencent.mm") shouldBe null
        HostAppearance.parse("    mFocusedWindow=Window{1 u0 com.tencent.mm/.A}", "com.tencent.mm") shouldBe null
    }
})
