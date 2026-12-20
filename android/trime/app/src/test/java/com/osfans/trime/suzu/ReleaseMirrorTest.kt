// SPDX-FileCopyrightText: 2026 Rime community
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu

import io.kotest.core.spec.style.StringSpec
import io.kotest.matchers.shouldBe

class ReleaseMirrorTest :
    StringSpec({
        val hex = "c3".repeat(32)

        fun manifest(
            version: String = "v2.1.0",
            plain: String = "suzu-android-v2.1.0-arm64.apk",
            i8mm: String = "suzu-android-v2.1.0-arm64-i8mm.apk",
            sha: String = hex,
        ) = """{"version":"$version","files":{"mirror-android":{"name":"$plain","sha256":"$sha"},""" +
            """"mirror-android-i8mm":{"name":"$i8mm","sha256":"$hex"}}}"""

        "picks the APK for this chip from the mirror manifest" {
            val plain = ReleaseMirror.parse(manifest(sha = hex.uppercase()), i8mm = false)!!
            plain.version shouldBe "2.1.0"
            plain.notes shouldBe ""
            plain.page shouldBe "https://github.com/1zumiii/suzu-ime/releases/tag/Suzu-ime-v2.1.0"
            plain.apk shouldBe RemoteFile("suzu-android-v2.1.0-arm64.apk", "https://download.suzu-ime.com/suzu-android-v2.1.0-arm64.apk", hex, 0L)
            ReleaseMirror.parse(manifest(), i8mm = true)!!.apk.url shouldBe
                "https://download.suzu-ime.com/suzu-android-v2.1.0-arm64-i8mm.apk"
        }

        "carries release notes when the manifest has them" {
            val text = manifest().replaceFirst("""{"version":"v2.1.0",""", """{"version":"v2.1.0","title":"Suzu 2.1","notes":"## 新功能\n- 镜像",""")
            ReleaseMirror.parse(text, i8mm = false)!!.notes shouldBe "## 新功能\n- 镜像"
        }

        "hedged requests keep GitHub first and call mirrors only when needed" {
            ReleaseMirror.hedgeDelayMs = 300
            val started = java.util.Collections.synchronizedList(mutableListOf<String>())
            fun ok(n: String): () -> String = { started += n; n }
            fun hang(n: String): () -> String = { started += n; Thread.sleep(5_000); n }
            fun fail(n: String): () -> String = { started += n; error("$n down") }

            ReleaseMirror.hedgedBlocking(listOf(ok("github"), ok("cf"))) shouldBe "github"
            started.toList() shouldBe listOf("github")

            started.clear()
            var t = System.nanoTime()
            ReleaseMirror.hedgedBlocking(listOf(hang("github"), ok("cf"), ok("eo"))) shouldBe "cf"
            ((System.nanoTime() - t) / 1_000_000 in 250L..2_000L) shouldBe true

            started.clear()
            t = System.nanoTime()
            ReleaseMirror.hedgedBlocking(listOf(fail("github"), ok("cf"))) shouldBe "cf"
            ((System.nanoTime() - t) / 1_000_000 < 200L) shouldBe true

            val e = runCatching { ReleaseMirror.hedgedBlocking(listOf(fail("github"), fail("cf"), fail("eo"))) }.exceptionOrNull()
            e?.message shouldBe "github down"
            ReleaseMirror.hedgeDelayMs = 1000
        }

        "maps hashes and catalogs to mirror addresses" {
            ReleaseMirror.blobUrls(hex.uppercase()) shouldBe
                listOf("https://download.suzu-ime.com/blob/$hex", "https://mirror.suzu-ime.com/blob/$hex")
            ReleaseMirror.blobUrls("abc") shouldBe emptyList()
            ReleaseMirror.blobUrls("") shouldBe emptyList()
            ReleaseMirror.catalogUrls("dicts.json").first() shouldBe "https://download.suzu-ime.com/catalog/dicts.json"
            ReleaseMirror.alternates("https://github.com/x") shouldBe listOf("https://github.com/x")
            ReleaseMirror.firstOf(listOf("a", "b")) { if (it == "a") error("down") else it } shouldBe "b"
        }

        "rejects manifests that do not match the naming rule" {
            ReleaseMirror.parse(manifest(plain = "suzu-android-v2.0.0-arm64.apk"), i8mm = false) shouldBe null
            ReleaseMirror.parse(manifest(plain = "../evil.apk"), i8mm = false) shouldBe null
            ReleaseMirror.parse(manifest(sha = "abc"), i8mm = false) shouldBe null
            ReleaseMirror.parse(manifest(version = "2.1.0"), i8mm = false) shouldBe null
            ReleaseMirror.parse("{}", i8mm = false) shouldBe null
            ReleaseMirror.parse("not json", i8mm = false) shouldBe null
        }
    })
