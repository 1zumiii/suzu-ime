/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync.webdav

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/** 经蓝牙传的 WebDAV 设置。用到真的 org.json，所以跑在 Robolectric 上 */
@RunWith(RobolectricTestRunner::class)
@Config(application = android.app.Application::class, sdk = [34])
class OfflineOfferTest {
    private val offer =
        OfflineOffer(RemoteService("webdav", "http://192.168.1.20:5244/dav/", "alice", true), "p\"w\\d 密", "K7M2Q-9XPTD-4HWRA-B6N3E-Y8CFJ")

    @Test
    fun `原样读回，收到后不用再填`() {
        val got = OfflineOffer.parse(offer.text, "Mac")!!
        assertEquals(offer.copy(from = "Mac"), got)
        assertNull(got.draft.problem(hasPassword = false))
        assertEquals("5244", got.draft.port)
        assertEquals(offer.service, got.draft.remote)
    }

    @Test
    fun `字段名与其他平台相同，内容不全时不收`() {
        val text = """{"v":1,"service":"webdav","address":"https://dav.example.com/","account":"a","password":"b","code":"c","allows_http":false}"""
        assertEquals("https://dav.example.com/", OfflineOffer.parse(text, "")?.service?.address)
        for (bad in listOf("", "{}", offer.text.replace("\"code\"", "\"x\""))) assertNull(OfflineOffer.parse(bad, ""))
    }

    @Test
    fun `只有本机能用的地址`() {
        for (own in listOf("127.0.0.1", "localhost", "::1")) assertTrue(own, RemoteAddress.isLoopback(own))
        for (other in listOf("192.168.1.20", "nas.local", "dav.example.com")) assertFalse(other, RemoteAddress.isLoopback(other))
    }
}
