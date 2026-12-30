/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync.webdav

import com.osfans.trime.R
import io.kotest.core.spec.style.StringSpec
import io.kotest.matchers.shouldBe
import java.util.concurrent.CountDownLatch
import kotlin.concurrent.thread

class OfflineAutoTest :
    StringSpec({
        val start = 2_000_000_000_000L
        val minute = 60_000L
        val retry = { failure: String, after: Int, _: Int -> if (failure == "auth") -1 else maxOf(after, 300) }

        "waits between automatic syncs" {
            OfflineAuto().delay(start) shouldBe 0
            OfflineAuto(last = start).delay(start + 4 * minute) shouldBe 6 * minute
            OfflineAuto(last = start).delay(start + 11 * minute) shouldBe 0
            // 系统时间往回调过
            OfflineAuto(last = start).delay(start - minute) shouldBe 0
            OfflineAuto(on = false).delay(start) shouldBe null
            OfflineAuto(needsUser = true).delay(start) shouldBe null
            OfflineAuto(last = start, notBefore = start + 30 * minute).delay(start + 11 * minute) shouldBe 19 * minute
        }

        "slows down after many uploads in a day" {
            val busy = OfflineAuto(last = start, day = OfflineAuto.dayOf(start), uploads = OfflineAuto.BUSY_DAY)
            busy.delay(start + 11 * minute) shouldBe 49 * minute
            busy.copy(day = "2000-1").delay(start + 11 * minute) shouldBe 0
        }

        "remembers the result" {
            val ok = OfflineOutcome(ok = true)
            OfflineAuto(failure = "network", failures = 3, notBefore = 1).after(ok, true, start, retry) shouldBe
                OfflineAuto(last = start, day = OfflineAuto.dayOf(start), uploads = 1)
            OfflineAuto().after(ok, false, start, retry).uploads shouldBe 0
            OfflineAuto().after(OfflineOutcome(failure = "network"), false, start, retry) shouldBe
                OfflineAuto(failure = "network", failures = 1, notBefore = start + 300_000)
            OfflineAuto().after(OfflineOutcome(failure = "auth"), false, start, retry).needsUser shouldBe true
            OfflineAuto().after(OfflineOutcome(failure = OfflineAuto.LOCAL_NETWORK), false, start, retry).needsUser shouldBe true
            OfflineAuto().after(OfflineOutcome(moved = true), false, start, retry).needsUser shouldBe true
            // 让路和取消不算失败
            OfflineAuto(last = 5).after(OfflineOutcome(busy = true), false, start, retry) shouldBe OfflineAuto(last = 5)
            OfflineAuto(last = 5).after(OfflineOutcome(failure = "cancelled"), false, start, retry) shouldBe OfflineAuto(last = 5)
        }

        "lets the user go first" {
            OfflineLock.forBackground { "a" } shouldBe "a"
            val entered = CountDownLatch(1)
            val leave = CountDownLatch(1)
            val holder =
                thread {
                    OfflineLock.forBackground {
                        entered.countDown()
                        leave.await()
                        "b"
                    }
                }
            entered.await()
            OfflineLock.forBackground { "c" } shouldBe null
            OfflineLock.forUser(100) { "d" } shouldBe null
            leave.countDown()
            OfflineLock.forUser { "e" } shouldBe "e"
            holder.join()
            OfflineLock.isAsked shouldBe false
        }

        "checks the form box by box" {
            val ok = OfflineDraft("webdav", "https://dav.example.com/dav/", "", "alice", "pw")
            ok.problem(false) shouldBe null
            ok.copy(password = "").problem(true) shouldBe null
            ok.copy(password = "").problem(false) shouldBe (OfflineDraft.Field.PASSWORD to R.string.suzu_webdav_need_password)
            ok.copy(server = "192,168,1,28").problem(false) shouldBe (OfflineDraft.Field.SERVER to R.string.suzu_webdav_bad_address)
            ok.copy(port = "70000").problem(false) shouldBe (OfflineDraft.Field.PORT to R.string.suzu_webdav_bad_port)
            ok.copy(server = "http://dav.example.com/").problem(false) shouldBe (OfflineDraft.Field.SERVER to R.string.suzu_webdav_https_only)
            val lan = ok.at("http://192.168.1.28:18080/")
            lan.port shouldBe "18080"
            lan.problem(false) shouldBe (OfflineDraft.Field.HTTP to R.string.suzu_webdav_allow_http_first)
            lan.problem(false, beforeFinding = true) shouldBe null
            lan.copy(allowsHttp = true).let {
                it.problem(false) shouldBe null
                it.remote.address shouldBe "http://192.168.1.28:18080/"
                it.remote.allowsHttp shouldBe true
            }
            // 没写协议的内网地址也要给出开关
            ok.copy(server = "127.0.0.1", port = "18080").offersHttp shouldBe true
            ok.copy(server = "dav.example.com").offersHttp shouldBe false
        }
    })
