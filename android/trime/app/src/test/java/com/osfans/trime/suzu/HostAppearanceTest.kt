package com.osfans.trime.suzu

import io.kotest.core.spec.style.StringSpec
import io.kotest.matchers.shouldBe

class HostAppearanceTest : StringSpec({
    val darkWeChat =
        """
          mCurrentFocus=Window{19f4088 u0 com.tencent.mm/com.tencent.mm.ui.LauncherUI}
            mFocusedWindow=Window{19f4088 u0 com.tencent.mm/com.tencent.mm.ui.LauncherUI}
              AppearanceRegion{ bounds=[0,0][1080,2400]}
        """.trimIndent()

    "状态栏不是浅色时判为深色" {
        HostAppearance.parse(darkWeChat, "com.tencent.mm") shouldBe true
    }
    "有 LIGHT_STATUS_BARS 时判为浅色" {
        val dump =
            """
                mFocusedWindow=Window{8ac5ad7 u0 com.example.app/com.example.app.Main}
                  AppearanceRegion{LIGHT_STATUS_BARS | LIGHT_NAVIGATION_BARS bounds=[0,0][1080,2400]}
            """.trimIndent()
        HostAppearance.parse(dump, "com.example.app") shouldBe false
    }
    "只看顶部的区域" {
        val dump =
            """
                mFocusedWindow=Window{1 u0 com.example.app/.Main}
                  AppearanceRegion{ bounds=[0,1200][1080,2400]}
                  AppearanceRegion{LIGHT_STATUS_BARS bounds=[0,0][1080,1200]}
            """.trimIndent()
        HostAppearance.parse(dump, "com.example.app") shouldBe false
    }
    "焦点窗口不是当前应用时不给结果" {
        HostAppearance.parse(darkWeChat, "com.discord") shouldBe null
    }
    "输出不认识时不给结果" {
        HostAppearance.parse("", "com.tencent.mm") shouldBe null
        HostAppearance.parse("    mFocusedWindow=Window{1 u0 com.tencent.mm/.A}", "com.tencent.mm") shouldBe null
    }
    "任务颜色只关联焦点 Activity，忽略透明色和悬浮背景" {
        val recents = """
            * Recent #0: Task{abc #100}
              topActivity={com.example/com.example.Other}
              taskDescription { colorBackground=#ffffffff colorPrimary=#ffffff00 }
            * Recent #1: Task{def #101}
              topActivity={com.example/com.example.Editor}
              taskDescription { colorBackground=#ff303030 colorPrimary=#00336699 colorBackgroundFloating=#ff424242 }
        """.trimIndent()
        HostAppearance.parseTaskColors(recents, "com.example/.Editor") shouldBe
            HostTheme.Palette(0xff303030.toInt(), null)
        HostAppearance.parseTaskColors(recents, "com.example/.Missing") shouldBe null
        HostAppearance.parseTaskColors("$recents\n$recents", "com.example/.Editor") shouldBe null
    }
    "任务描述缺失、结构不完整或颜色无效时回退" {
        val header = "* Recent #0: Task{abc #100}"
        val activity = "topActivity={com.example/com.example.Editor}"
        HostAppearance.parseTaskColors("$header\n$activity", "com.example/.Editor") shouldBe null
        HostAppearance.parseTaskColors(
            "$header\n${activity.dropLast(1)}\ntaskDescription { colorBackground=#ff303030 }",
            "com.example/.Editor",
        ) shouldBe null
        HostAppearance.parseTaskColors(
            "$header\n$activity\ntaskDescription { colorBackground=#00000000 colorPrimary=#invalid }",
            "com.example/.Editor",
        ) shouldBe null
    }
    "第一次任务色未就绪时补查并采用新结果" {
        val declared = HostTheme.Palette(0xfffafafa.toInt(), null)
        val task = HostTheme.Palette(0xffe6e1e9.toInt(), null)
        val component = "com.example/.Editor"
        val first = HostAppearance.Snapshot(false, HostTheme.Colors(declared, null, null), null)
        val second = HostAppearance.Snapshot(false, HostTheme.Colors(null, null, task), component)
        first.needsRetry() shouldBe true
        second.needsRetry() shouldBe false
        first.updatedWith(second) shouldBe
            HostAppearance.Snapshot(false, HostTheme.Colors(declared, null, task), component)
    }
    "补查失去焦点时保留已有值，换 Activity 时采用新 Activity 的值" {
        val task = HostTheme.Palette(0xffe6e1e9.toInt(), null)
        val first = HostAppearance.Snapshot(null, HostTheme.Colors(null, null, task), "com.example/.Editor")
        first.updatedWith(HostAppearance.Snapshot(null, null, null)) shouldBe first
        val second = HostAppearance.Snapshot(false, null, "com.example/.Other")
        first.updatedWith(second) shouldBe second
    }
    "没有应用颜色时两种深浅模式都不染色" {
        val colors = HostTheme.Colors(null, null, null)
        colors.tint(isDark = false) shouldBe null
        colors.tint(isDark = true) shouldBe null
    }
})
