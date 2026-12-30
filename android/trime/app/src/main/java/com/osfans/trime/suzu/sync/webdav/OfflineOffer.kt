/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync.webdav

import org.json.JSONObject

/** 经蓝牙发给已配对设备的 WebDAV 设置（ime-303）。各平台的字段名相同。含密码，只在内存里经过 */
internal data class OfflineOffer(
    val service: RemoteService,
    val password: String,
    val code: String,
    /** 从哪台设备收到的 */
    val from: String = "",
) {
    val text: String
        get() =
            JSONObject()
                .put("service", service.service)
                .put("address", service.address)
                .put("account", service.account)
                .put("allows_http", service.allowsHttp)
                .put("password", password)
                .put("code", code)
                .toString()

    val draft: OfflineDraft
        get() = OfflineDraft(service.service, account = service.account, password = password, allowsHttp = service.allowsHttp).at(service.address)

    companion object {
        /** 内容不全时返回 null */
        fun parse(
            text: String,
            from: String,
        ): OfflineOffer? {
            val o = runCatching { JSONObject(text) }.getOrNull() ?: return null
            val s = RemoteService(o.optString("service"), o.optString("address"), o.optString("account"), o.optBoolean("allows_http"))
            val code = o.optString("code")
            return if (code.isEmpty() || s.base == null) null else OfflineOffer(s, o.optString("password"), code, from)
        }
    }
}
