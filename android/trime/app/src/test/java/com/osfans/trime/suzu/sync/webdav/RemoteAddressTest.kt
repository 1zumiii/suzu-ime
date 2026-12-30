/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync.webdav

import io.kotest.core.spec.style.StringSpec
import io.kotest.matchers.shouldBe

class RemoteAddressTest :
    StringSpec({
        fun normal(s: String) = RemoteAddress.normalize(s)?.toString()

        "completes what the user typed" {
            normal("dav.example.com") shouldBe "https://dav.example.com/"
            normal(" HTTPS://Dav.Example.com/dav ") shouldBe "https://dav.example.com/dav/"
            normal("nas:5006/a b") shouldBe "https://nas:5006/a%20b/"
            normal("https://dav.example.com:443/") shouldBe "https://dav.example.com/"
            normal("http://192.168.1.2:5244/dav") shouldBe "http://192.168.1.2:5244/dav/"
            normal("[fd00::1]:81") shouldBe "https://[fd00::1]:81/"
        }

        "rejects what is not an address" {
            for (bad in listOf(
                "", "https://", "ftp://example.com/", "https://alice:secret@example.com/", "https://example.com/?a=1", "https://example.com/a%2fb/",
                "https://exa mple.com/", "192,168,1,2", "a,b.com", "192.168.1", "192.168.1.300", "1234", "nas..local", "-a.com", "a_b!.com", "https://：/",
            )) {
                (bad to normal(bad)) shouldBe (bad to null)
            }
        }

        "cleans characters that cannot be in a server name" {
            RemoteAddress.clean("192，168,1。2") shouldBe "1921681.2"
            RemoteAddress.clean("192。168。1。28：18080／dav") shouldBe "192.168.1.28:18080/dav"
            RemoteAddress.clean(" https://nas.local /a,b c") shouldBe "https://nas.local/a,b c"
            RemoteAddress.clean("https:/") shouldBe "https:/"
            RemoteAddress.clean("[fd00::1]") shouldBe "[fd00::1]"
        }

        "splits and joins the port" {
            RemoteAddress.split("http://192.168.1.28:18080/dav/") shouldBe RemoteAddress.Typed("http://192.168.1.28/dav/", "18080")
            RemoteAddress.split("192.168.1.28:18080") shouldBe RemoteAddress.Typed("192.168.1.28", "18080")
            RemoteAddress.split("https://dav.example.com/dav/") shouldBe RemoteAddress.Typed("https://dav.example.com/dav/", "")
            RemoteAddress.split("[fd00::1]:81/x") shouldBe RemoteAddress.Typed("[fd00::1]/x", "81")
            RemoteAddress.join("http://192.168.1.28/dav/", "18080") shouldBe "http://192.168.1.28:18080/dav/"
            RemoteAddress.join("nas.local", " ") shouldBe "nas.local"
            RemoteAddress.join("nas.local:81", "82") shouldBe "nas.local:81"
        }

        "tells which box is wrong" {
            RemoteAddress.check("", "80") shouldBe RemoteAddress.Problem.EMPTY
            RemoteAddress.check("192,168,1,28", "80") shouldBe RemoteAddress.Problem.SERVER
            for (p in listOf("0", "65536", "99999", "8a")) RemoteAddress.check("nas.local", p) shouldBe RemoteAddress.Problem.PORT
            for (p in listOf("", "1", "65535")) RemoteAddress.check("nas.local", p) shouldBe null
        }

        "keeps requests inside the sync folder" {
            val base = RemoteAddress.normalize("https://dav.example.com/我的/")!!
            val root = RemoteAddress.root(base)
            root.toString() shouldBe "https://dav.example.com/%E6%88%91%E7%9A%84/Suzu/"
            RemoteAddress.root(root) shouldBe root
            RemoteAddress.url(root, listOf("a b#?%.bin"), false).toString() shouldBe root.toString() + "a%20b%23%3F%25.bin"
            RemoteAddress.url(root, emptyList(), true) shouldBe root
            for (path in listOf(listOf(".."), listOf("."), listOf(""), listOf("a/b"), listOf("ok", ".."))) RemoteAddress.url(root, path, false) shouldBe null
            for ((u, inside) in listOf(
                "https://dav.example.com/%e6%88%91%E7%9A%84/Suzu/x" to true, "https://dav.example.com:443/我的/Suzu" to true,
                "https://dav.example.com/%E6%88%91%E7%9A%84/Suzu2/x" to false, "https://dav.example.com/%E6%88%91%E7%9A%84/Suzu/%2e%2e/x" to false,
                "https://dav.example.com/%E6%88%91%E7%9A%84/Suzu/..%2fx" to false, "http://dav.example.com/%E6%88%91%E7%9A%84/Suzu/x" to false,
                "https://dav.example.com:8443/%E6%88%91%E7%9A%84/Suzu/x" to false, "https://example.com/%E6%88%91%E7%9A%84/Suzu/x" to false,
            )) {
                (u to RemoteAddress.isInside(base.resolve(u)!!, root)) shouldBe (u to inside)
            }
        }

        "allows http only on the local network" {
            for (host in listOf("127.0.0.1", "10.0.0.8", "172.16.0.1", "172.31.255.1", "192.168.1.2", "169.254.3.4", "::1", "fd12::1", "fe80::1", "::ffff:192.168.1.2", "localhost", "NAS.local")) {
                (host to RemoteAddress.mayUseHttp(host)) shouldBe (host to true)
            }
            for (host in listOf("172.32.0.1", "172.15.0.1", "192.169.1.1", "8.8.8.8", "100.64.0.1", "2001:db8::1", "::ffff:8.8.8.8", "nas", "local", "nas.local.example.com", "192.168.1.2.example.com", "3232235778")) {
                (host to RemoteAddress.mayUseHttp(host)) shouldBe (host to false)
            }
            RemoteAddress.allLocal(listOf("192.168.1.2", "fe80::1%en0")) shouldBe true
            RemoteAddress.allLocal(listOf("192.168.1.2", "8.8.8.8")) shouldBe false
            RemoteAddress.allLocal(emptyList()) shouldBe false
            RemoteAddress.isLan("192.168.1.2") shouldBe true
            RemoteAddress.isLan("127.0.0.1") shouldBe false
        }

        "looks for the path only when needed" {
            for ((typed, needed) in listOf(
                "dav.example.com" to true, "https://dav.example.com:5244" to true, "192.168.1.2:5244/dav" to true, "https://dav.example.com/dav/" to false,
                "dav.example.com/dav" to false, "http://192.168.1.2/dav" to false,
            )) {
                (typed to RemoteFinder.needed(typed)) shouldBe (typed to needed)
            }
        }
    })
