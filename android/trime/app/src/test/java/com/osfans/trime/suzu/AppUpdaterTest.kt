// SPDX-FileCopyrightText: 2026 Rime community
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu

import io.kotest.core.spec.style.StringSpec
import io.kotest.matchers.collections.shouldBeEmpty
import io.kotest.matchers.ints.shouldBeGreaterThan
import io.kotest.matchers.ints.shouldBeLessThan
import io.kotest.matchers.shouldBe

class AppUpdaterTest :
    StringSpec({
        val json =
            """
            [
              {"tag_name": "Suzu-ime-v0.4.0", "draft": false, "prerelease": false, "body": "## 变化\n- **新功能**\n- 修复 `bug`",
               "html_url": "https://github.com/1zumiii/suzu-ime/releases/tag/Suzu-ime-v0.4.0",
               "assets": [
                 {"name": "suzu-ime-v0.4.0-arm64-i8mm.apk", "size": 100, "digest": "sha256:aa", "browser_download_url": "https://x/i8mm.apk"},
                 {"name": "suzu-ime-v0.4.0-arm64-i8mm.apk.sha256", "size": 1, "digest": "sha256:bb", "browser_download_url": "https://x/i8mm.sha"},
                 {"name": "suzu-ime-v0.4.0-arm64.apk", "size": 200, "digest": "sha256:cc", "browser_download_url": "https://x/plain.apk"}
               ]},
              {"tag_name": "Suzu-ime-v0.5.0-rc1", "draft": false, "prerelease": true, "body": "", "assets": []},
              {"tag_name": "desktop-v0.3.1", "draft": false, "prerelease": false, "body": "", "assets": []},
              {"tag_name": "suzu-ime-v0.2.0", "draft": false, "prerelease": false, "body": "",
               "assets": [{"name": "suzu-ime-v0.2.0-arm64.apk", "size": 1, "digest": "sha256:dd", "browser_download_url": "https://x/old.apk"}]}
            ]
            """.trimIndent()

        "picks the i8mm package on i8mm chips" {
            val r = AppUpdater.parseReleases(json, i8mm = true)
            r.map { it.version } shouldBe listOf("0.4.0")
            r[0].apk.url shouldBe "https://x/i8mm.apk"
            r[0].apk.sha256 shouldBe "aa"
        }

        "picks the universal package otherwise and skips prereleases and desktop tags" {
            val r = AppUpdater.parseReleases(json, i8mm = false)
            r.map { it.version } shouldBe listOf("0.4.0", "0.2.0")
            r[0].apk.url shouldBe "https://x/plain.apk"
            r[0].apk.size shouldBe 200L
        }

        "release without a matching package is ignored" {
            AppUpdater.parseReleases("""[{"tag_name":"Suzu-ime-v1.0.0","assets":[]}]""", i8mm = false).shouldBeEmpty()
        }

        "new package does not offer an old package release for installation" {
            AppUpdater.parseReleases(json.replace(Regex("Suzu-ime-v", RegexOption.IGNORE_CASE), "android-v"), i8mm = false).shouldBeEmpty()
        }

        "reads the tag from the latest-release redirect" {
            AppUpdater.tagOfReleaseUrl("https://github.com/1zumiii/suzu-ime/releases/tag/Suzu-ime-v1.9.0") shouldBe "Suzu-ime-v1.9.0"
            AppUpdater.tagOfReleaseUrl("https://github.com/other/repo/releases/tag/v9.0.0") shouldBe null
            AppUpdater.tagOfReleaseUrl("https://github.com/1zumiii/suzu-ime/releases") shouldBe null
            AppUpdater.tagOfReleaseUrl("http://github.com/1zumiii/suzu-ime/releases/tag/Suzu-ime-v1.9.0") shouldBe null
            AppUpdater.versionOfTag("Suzu-ime-v1.9.0") shouldBe "1.9.0"
            AppUpdater.versionOfTag("android-v0.4.0") shouldBe null
        }

        "builds the rate-limit fallback from the tag and the checksum file" {
            val hex = "ab".repeat(32)
            AppUpdater.sha256FromChecksumFile("${hex.uppercase()}  suzu-android-v1.9.0-arm64.apk\n") shouldBe hex
            AppUpdater.sha256FromChecksumFile("not-a-hash  x.apk") shouldBe null
            val page = "https://github.com/1zumiii/suzu-ime/releases/tag/Suzu-ime-v1.9.0"
            val plain = AppUpdater.fallbackRelease("Suzu-ime-v1.9.0", page, i8mm = false, sha256 = hex, size = 42L)!!
            plain.version shouldBe "1.9.0"
            plain.notes shouldBe ""
            plain.apk.name shouldBe "suzu-android-v1.9.0-arm64.apk"
            plain.apk.url shouldBe "https://github.com/1zumiii/suzu-ime/releases/download/Suzu-ime-v1.9.0/suzu-android-v1.9.0-arm64.apk"
            plain.apk.sha256 shouldBe hex
            plain.apk.size shouldBe 42L
            AppUpdater.fallbackRelease("Suzu-ime-v1.9.0", page, i8mm = true, sha256 = hex, size = 0L)!!.apk.name shouldBe
                "suzu-android-v1.9.0-arm64-i8mm.apk"
        }

        "compares versions numerically" {
            AppUpdater.compareVersions("0.10.0", "0.9.9") shouldBeGreaterThan 0
            AppUpdater.compareVersions("0.3.0", "0.3.1") shouldBeLessThan 0
            AppUpdater.compareVersions("0.3", "0.3.0") shouldBe 0
            AppUpdater.compareVersions("0.3.1-rc1", "0.3.1") shouldBe 0
        }
    })
