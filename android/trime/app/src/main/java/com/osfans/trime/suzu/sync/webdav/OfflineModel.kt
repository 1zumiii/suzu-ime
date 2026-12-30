/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync.webdav

import android.content.Context
import android.text.format.DateUtils
import com.osfans.trime.R
import org.json.JSONObject

/** 可以单独关闭的一类内容，key 与核心一致 */
internal enum class OfflinePart(
    val key: String,
    val title: Int,
) {
    USERDB("userdb", R.string.suzu_sync_opt_userdb),
    COLD("cold", R.string.suzu_sync_opt_cold),
    RECENT("recent", R.string.suzu_sync_opt_recent),
    MAPPING("mapping", R.string.suzu_sync_opt_mapping),
}

/** 核心给出的状态，字段见 suzu_core.h 的 suzu_sync_offline_status_json */
internal data class OfflineState(
    val joined: Boolean = false,
    val phase: Phase = Phase.WAITING,
    val oldSpaces: Int = 0,
    val movedBy: String = "",
    val error: String = "",
    val checkedMs: Long = 0,
    val on: Set<OfflinePart> = emptySet(),
    val devices: List<Device> = emptyList(),
) {
    enum class Phase { OK, PARTIAL, WAITING, MOVED }

    data class Device(
        val slot: String,
        val isSelf: Boolean,
        val name: String,
        val platform: String,
        val uploadedMs: Long,
        /** damaged、newer、rollback、content 或空 */
        val trouble: String,
        val unmerged: List<OfflinePart>,
        /** 换同步码之前的 */
        val old: Boolean,
    )

    /** 现在还在一起同步的设备，本机在最前 */
    val current: List<Device> get() = devices.filter { !it.old }

    companion object {
        fun parse(json: String): OfflineState? {
            val o = runCatching { JSONObject(json) }.getOrNull()?.takeIf { it.has("joined") } ?: return null
            val list = o.optJSONArray("devices")
            return OfflineState(
                joined = o.optBoolean("joined"),
                phase = Phase.entries.firstOrNull { it.name.equals(o.optString("state"), true) } ?: Phase.WAITING,
                oldSpaces = o.optInt("old_spaces"),
                movedBy = o.optString("moved_by"),
                error = o.optString("error"),
                checkedMs = o.optLong("last_check_ms"),
                on = OfflinePart.entries.filter { o.optBoolean(it.key) }.toSet(),
                devices =
                    (0 until (list?.length() ?: 0)).map { i ->
                        val d = list!!.getJSONObject(i)
                        val parts = d.optJSONArray("unmerged")
                        Device(
                            d.optString("slot"), d.optBoolean("self"), d.optString("name"), d.optString("platform"), d.optLong("time_ms"),
                            d.optString("trouble"),
                            (0 until (parts?.length() ?: 0)).mapNotNull { n -> OfflinePart.entries.firstOrNull { it.key == parts!!.optString(n) } },
                            d.optBoolean("old"),
                        )
                    },
            )
        }
    }
}

/** 一次任务，对应 folder_protocol.h 的 Task */
internal sealed class OfflineTask(
    private val name: String,
    private val slot: String = "",
) {
    data object Sync : OfflineTask("sync")

    data object Rotate : OfflineTask("rotate")

    data object CleanOld : OfflineTask("clean_old")

    data class Remove(
        val device: String,
    ) : OfflineTask("remove_device", device)

    fun json(force: Boolean): String = JSONObject().put("task", name).put("slot", slot).put("force", force).toString()
}

/** 一次任务的结果 */
internal data class OfflineOutcome(
    val ok: Boolean = false,
    val busy: Boolean = false,
    val moved: Boolean = false,
    /** 远端错误的代号 */
    val failure: String = "",
    val retryAfter: Int = 0,
    /** 核心给的原因，本来就是一句话 */
    val error: String = "",
    /** 内容还没合并的设备 */
    val blocked: List<String> = emptyList(),
) {
    companion object {
        fun parse(o: JSONObject) =
            OfflineOutcome(
                o.optBoolean("ok"), o.optBoolean("busy"), o.optBoolean("moved"), o.optString("failure"), o.optInt("retry_after"),
                o.optString("error"), o.optString("blocked").split('\n').filter { it.isNotEmpty() },
            )
    }
}

/** 保存前检查的结果 */
internal data class OfflineProbe(
    val error: String,
    val step: String,
    val leftOver: Boolean,
    val spaces: Int,
)

/** 粘贴来的内容：整段加入信息，或只有同步码（这时前三项为空） */
internal data class OfflineInvite(
    val service: String,
    val address: String,
    val account: String,
    val code: String,
) {
    companion object {
        /** 抄错或没复制完整时返回 null */
        fun parse(json: String): OfflineInvite? =
            runCatching { JSONObject(json) }.getOrNull()?.let {
                OfflineInvite(it.optString("service"), it.optString("address"), it.optString("account"), it.optString("code"))
            }
    }
}

/** 用户填的服务设置，还没有保存 */
internal data class OfflineDraft(
    val service: String = "",
    /** 不含端口。粘贴整段网址时，界面会把端口拆到 [port] */
    val server: String = "",
    val port: String = "",
    val account: String = "",
    /** 只改别的时可以留空，沿用已存的 */
    val password: String = "",
    val allowsHttp: Boolean = false,
) {
    val address: String get() = RemoteAddress.join(server, port)

    fun at(address: String): OfflineDraft = RemoteAddress.split(address).let { copy(server = it.server, port = it.port) }

    val remote: RemoteService
        get() = RemoteService(service, RemoteAddress.normalize(address)?.toString() ?: address, account.trim(), allowsHttp && usesHttp)

    val usesHttp: Boolean get() = RemoteAddress.normalize(address)?.isHttps == false

    /** 只有内网才显示 http 开关。没写协议时也显示，可能只有 http 能连上 */
    val offersHttp: Boolean
        get() = (usesHttp || !server.contains("://")) && RemoteAddress.mayUseHttp(RemoteAddress.normalize(address)?.host.orEmpty())

    enum class Field { SERVER, PORT, ACCOUNT, PASSWORD, HTTP }

    /** 联网之前就看得出的问题：哪一栏、怎么说。beforeFinding：地址还没找过，先不管用的是 http 还是 https */
    fun problem(
        hasPassword: Boolean,
        beforeFinding: Boolean = false,
    ): Pair<Field, Int>? =
        when {
            RemoteAddress.check(server, port) == RemoteAddress.Problem.EMPTY -> Field.SERVER to R.string.suzu_webdav_need_address
            RemoteAddress.check(server, port) == RemoteAddress.Problem.PORT -> Field.PORT to R.string.suzu_webdav_bad_port
            RemoteAddress.check(server, port) == RemoteAddress.Problem.SERVER -> Field.SERVER to R.string.suzu_webdav_bad_address
            usesHttp && !offersHttp -> Field.SERVER to R.string.suzu_webdav_https_only
            account.isBlank() -> Field.ACCOUNT to R.string.suzu_webdav_need_account
            password.isEmpty() && !hasPassword -> Field.PASSWORD to R.string.suzu_webdav_need_password
            usesHttp && !allowsHttp && !beforeFinding -> Field.HTTP to R.string.suzu_webdav_allow_http_first
            else -> null
        }
}

/** 给用户看的文字 */
internal class OfflineText(
    private val ctx: Context,
) {
    private fun s(
        id: Int,
        vararg args: Any,
    ) = ctx.getString(id, *args)

    fun title(v: OfflineState): String =
        s(
            when (v.phase) {
                OfflineState.Phase.OK -> R.string.suzu_webdav_ok
                OfflineState.Phase.PARTIAL -> R.string.suzu_webdav_partial
                OfflineState.Phase.WAITING -> R.string.suzu_webdav_waiting
                OfflineState.Phase.MOVED -> R.string.suzu_webdav_moved
            },
        )

    fun detail(
        v: OfflineState,
        auto: OfflineAuto,
    ): String {
        when (v.phase) {
            OfflineState.Phase.MOVED -> return if (v.movedBy.isEmpty()) s(R.string.suzu_webdav_moved_detail) else s(R.string.suzu_webdav_moved_by, v.movedBy)
            OfflineState.Phase.PARTIAL -> v.current.firstOrNull { it.trouble.isNotEmpty() }?.let { return s(R.string.suzu_webdav_device_trouble, name(it), trouble(it)) }
            OfflineState.Phase.WAITING -> {
                if (v.error.isNotEmpty()) return reason(v.error)
                return s(if (auto.on) R.string.suzu_webdav_waiting_auto else R.string.suzu_webdav_waiting_manual)
            }
            OfflineState.Phase.OK -> Unit
        }
        return lastCheck(v)
    }

    fun lastCheck(v: OfflineState): String = if (v.checkedMs <= 0) s(R.string.suzu_sync_never) else s(R.string.suzu_webdav_last_check, ago(v.checkedMs))

    private fun ago(ms: Long): String {
        val now = System.currentTimeMillis()
        if (now - ms < DateUtils.MINUTE_IN_MILLIS) return s(R.string.suzu_sync_just_now)
        return DateUtils.getRelativeTimeSpanString(ms, now, DateUtils.MINUTE_IN_MILLIS).toString()
    }

    fun name(d: OfflineState.Device): String = d.name.ifEmpty { s(R.string.suzu_webdav_unknown_device) }

    fun device(d: OfflineState.Device): String =
        when {
            d.trouble.isNotEmpty() -> trouble(d)
            d.uploadedMs <= 0 -> s(R.string.suzu_webdav_never_uploaded)
            else -> s(R.string.suzu_webdav_last_upload, ago(d.uploadedMs))
        }

    private fun trouble(d: OfflineState.Device): String =
        s(
            when (d.trouble) {
                "newer" -> R.string.suzu_webdav_trouble_newer
                "rollback" -> R.string.suzu_webdav_trouble_rollback
                "damaged" -> R.string.suzu_webdav_trouble_damaged
                else -> R.string.suzu_webdav_trouble_content
            },
        )

    /** 远端错误的代号换成说明。核心给的原因本来就是一句话，照原样显示 */
    fun reason(code: String): String {
        val id =
            when (code) {
                "auth" -> R.string.suzu_webdav_err_auth
                "forbidden" -> R.string.suzu_webdav_err_forbidden
                "unsupported" -> R.string.suzu_webdav_err_unsupported
                "not_found" -> R.string.suzu_webdav_err_not_found
                "bad_address" -> R.string.suzu_webdav_err_bad_address
                "untrusted" -> R.string.suzu_webdav_err_untrusted
                "network" -> R.string.suzu_webdav_err_network
                "full" -> R.string.suzu_webdav_err_full
                "busy" -> R.string.suzu_webdav_err_busy
                "cancelled" -> R.string.suzu_webdav_err_cancelled
                "interrupted" -> R.string.suzu_webdav_err_interrupted
                "other" -> R.string.suzu_webdav_err_other
                OfflineAuto.LOCAL_NETWORK -> R.string.suzu_webdav_err_local_network
                else -> return code
            }
        return s(id)
    }

    fun probe(p: OfflineProbe): String =
        when {
            p.step == "list" || p.error !in setOf("other", "forbidden") -> reason(p.error)
            p.step == "write" -> s(R.string.suzu_webdav_cannot_write)
            else -> s(R.string.suzu_webdav_cannot_read)
        }

    /** 删掉这些设备的文件会失去什么。本机关掉的类别和读不了的内容都没有合并过 */
    fun loss(devices: List<OfflineState.Device>): String =
        devices.joinToString("\n") { d ->
            val parts = if (d.trouble.isEmpty() || d.trouble == "rollback") d.unmerged.joinToString("、") { s(it.title) } else ""
            s(R.string.suzu_webdav_device_trouble, name(d), parts.ifEmpty { s(R.string.suzu_webdav_everything) })
        }

    fun core(status: OfflineCore.Status): String =
        s(
            when (status) {
                OfflineCore.Status.INVALID, OfflineCore.Status.MOVED -> R.string.suzu_webdav_bad_code
                OfflineCore.Status.BUSY -> R.string.suzu_webdav_in_progress
                OfflineCore.Status.FAILED -> R.string.suzu_webdav_cannot_store
                else -> R.string.suzu_webdav_not_done
            },
        )
}
