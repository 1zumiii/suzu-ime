/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync.webdav

import android.content.Context
import android.os.Build
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import androidx.annotation.RequiresApi
import okhttp3.HttpUrl
import org.json.JSONObject
import timber.log.Timber
import java.io.File
import java.security.KeyStore
import java.security.MessageDigest
import java.util.Calendar
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

/** WebDAV 同步在本机的文件。都在 noBackupFilesDir 里，不进系统备份，也不随换机迁移 */
internal class OfflineFiles(
    val dir: File,
) {
    constructor(ctx: Context) : this(File(ctx.applicationContext.noBackupFilesDir, "suzu_offline"))

    /** 同步码和同步包，由核心读写 */
    val core: File get() = File(dir, "core")

    fun read(name: String): JSONObject? = runCatching { JSONObject(File(dir, name).readText()) }.getOrNull()

    /** 先写临时文件再改名，中途断电不会留下半个文件 */
    fun write(
        name: String,
        value: JSONObject,
    ): Boolean =
        runCatching {
            dir.mkdirs()
            val temp = File(dir, "$name.tmp")
            temp.outputStream().use {
                it.write(value.toString().encodeToByteArray())
                it.fd.sync()
            }
            temp.renameTo(File(dir, name))
        }.getOrDefault(false)

    fun remove(name: String) {
        File(dir, name).delete()
    }
}

/** 本机用的服务，不含密码 */
internal data class RemoteService(
    val service: String,
    /** 用户确认过的地址，不含同步用的文件夹 */
    val address: String,
    val account: String,
    /** 允许用 http 连内网。每台设备各自确认 */
    val allowsHttp: Boolean = false,
) {
    val base: HttpUrl? get() = RemoteAddress.normalize(address)
    val root: HttpUrl? get() = base?.let(RemoteAddress::root)

    /** 换了服务器或账号就不同，搬运时据此丢掉旧的下载记录。写进本机文件，所以取哈希 */
    val identity: String
        get() =
            MessageDigest.getInstance("SHA-256").digest("${root ?: address}\n$account".encodeToByteArray())
                .take(16).joinToString("") { "%02x".format(it) }

    /** 密码按来源和账号存，换了其中一样就要重新填 */
    val secretKey: String get() = "${base?.let(RemoteAddress::origin) ?: address} $account"

    fun save(files: OfflineFiles): Boolean =
        files.write(
            FILE,
            JSONObject().put("service", service).put("address", address).put("account", account).put("allowsHTTP", allowsHttp),
        )

    companion object {
        private const val FILE = "remote.json"

        fun load(files: OfflineFiles): RemoteService? =
            files.read(FILE)?.let { RemoteService(it.optString("service"), it.optString("address"), it.optString("account"), it.optBoolean("allowsHTTP")) }

        fun remove(files: OfflineFiles) = files.remove(FILE)
    }
}

/** WebDAV 密码的存放处 */
internal interface SecretStore {
    fun read(key: String): String?

    fun write(
        key: String,
        value: String,
    ): Boolean

    fun remove(key: String)
}

/** 密码用系统 Keystore 里的密钥加密后存成文件。密钥取不出来，拿走文件也解不开 */
@RequiresApi(Build.VERSION_CODES.M)
internal class KeystoreSecrets(
    private val files: OfflineFiles,
) : SecretStore {
    override fun read(key: String): String? =
        runCatching {
            val o = files.read(FILE)?.optJSONObject(key) ?: return null
            val c = Cipher.getInstance(CIPHER)
            c.init(Cipher.DECRYPT_MODE, secret(create = false) ?: return null, GCMParameterSpec(128, bytes(o.getString("iv"))))
            c.updateAAD(key.encodeToByteArray())
            c.doFinal(bytes(o.getString("data"))).decodeToString()
        }.onFailure { Timber.w("sync: cannot read the WebDAV password: ${it.javaClass.simpleName}") }.getOrNull()

    override fun write(
        key: String,
        value: String,
    ): Boolean =
        runCatching {
            val c = Cipher.getInstance(CIPHER)
            c.init(Cipher.ENCRYPT_MODE, secret(create = true))
            c.updateAAD(key.encodeToByteArray())
            val data = c.doFinal(value.encodeToByteArray())
            files.write(FILE, (files.read(FILE) ?: JSONObject()).put(key, JSONObject().put("iv", text(c.iv)).put("data", text(data))))
        }.onFailure { Timber.w("sync: cannot store the WebDAV password: ${it.javaClass.simpleName}") }.getOrDefault(false)

    override fun remove(key: String) {
        val o = files.read(FILE) ?: return
        o.remove(key)
        if (o.length() == 0) files.remove(FILE) else files.write(FILE, o)
    }

    private fun secret(create: Boolean): SecretKey? {
        val store = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
        (store.getKey(ALIAS, null) as? SecretKey)?.let { return it }
        if (!create) return null
        return KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore").apply {
            init(
                KeyGenParameterSpec
                    .Builder(ALIAS, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                    .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                    .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                    .setKeySize(256)
                    .build(),
            )
        }.generateKey()
    }

    private fun text(b: ByteArray) = Base64.encodeToString(b, Base64.NO_WRAP)

    private fun bytes(s: String) = Base64.decode(s, Base64.NO_WRAP)

    private companion object {
        const val FILE = "secret.json"
        const val ALIAS = "suzu_webdav"
        const val CIPHER = "AES/GCM/NoPadding"
    }
}

/** 自动同步的记录。时间都是毫秒 */
internal data class OfflineAuto(
    val on: Boolean = true,
    /** 上次完整同步，0 为还没有 */
    val last: Long = 0,
    /** 上次失败的代号，成功后清空 */
    val failure: String = "",
    /** 连续失败几次 */
    val failures: Int = 0,
    /** 这之前不自动重试 */
    val notBefore: Long = 0,
    /** 等用户处理，不再自动同步 */
    val needsUser: Boolean = false,
    /** [uploads] 是哪一天的 */
    val day: String = "",
    /** 当天自动上传了几次 */
    val uploads: Int = 0,
) {
    /** 熄屏后还要等多久才能做。不该自动同步时返回 null */
    fun delay(now: Long): Long? {
        if (!on || needsUser) return null
        val gap = if (day == dayOf(now) && uploads >= BUSY_DAY) HOUR else GAP
        val rest = if (last in 1..now) last + gap - now else 0 // last 在将来：系统时间往回调过
        // 记下的等待时间最长 24 小时，更久的也是调过时间
        val wait = (notBefore - now).takeIf { it <= 24 * HOUR } ?: 0
        return maxOf(rest, wait, 0)
    }

    fun save(files: OfflineFiles) =
        files.write(
            FILE,
            JSONObject()
                .put("on", on).put("last", last).put("failure", failure).put("failures", failures)
                .put("notBefore", notBefore).put("needsUser", needsUser).put("day", day).put("uploads", uploads),
        )

    /** 一次同步之后。uploaded：自动同步这次上传了 */
    fun after(
        r: OfflineOutcome,
        uploaded: Boolean,
        now: Long,
        retry: (failure: String, retryAfter: Int, failures: Int) -> Int,
    ): OfflineAuto {
        if (r.busy || r.failure == "cancelled") return this
        var s = this
        if (uploaded) s = dayOf(now).let { s.copy(day = it, uploads = if (s.day == it) s.uploads + 1 else 1) }
        return when {
            r.moved -> s.copy(failure = "moved", needsUser = true)
            r.failure.isNotEmpty() -> {
                val n = s.failures + 1
                val wait = if (r.failure == LOCAL_NETWORK) -1 else retry(r.failure, r.retryAfter, n)
                s.copy(failure = r.failure, failures = n, needsUser = wait < 0, notBefore = if (wait < 0) 0 else now + wait * 1000L)
            }
            r.error.isNotEmpty() -> s.copy(notBefore = now + 5 * 60_000L) // 本机的原因，例如引擎还没有准备好
            else -> s.copy(last = now, failure = "", failures = 0, notBefore = 0, needsUser = false)
        }
    }

    companion object {
        private const val FILE = "auto.json"

        /** 两次自动同步至少间隔多久 */
        const val GAP = 10 * 60_000L

        /** 当天上传太多后的间隔 */
        const val HOUR = 60 * 60_000L

        /** 当天自动上传满这么多次后放慢 */
        const val BUSY_DAY = 24

        /** 没有访问局域网的权限。只在本机用的代号 */
        const val LOCAL_NETWORK = "local_network"

        fun load(files: OfflineFiles): OfflineAuto {
            val o = files.read(FILE) ?: return OfflineAuto()
            return OfflineAuto(
                o.optBoolean("on", true), o.optLong("last"), o.optString("failure"), o.optInt("failures"),
                o.optLong("notBefore"), o.optBoolean("needsUser"), o.optString("day"), o.optInt("uploads"),
            )
        }

        fun dayOf(ms: Long): String = Calendar.getInstance().apply { timeInMillis = ms }.let { "${it[Calendar.YEAR]}-${it[Calendar.DAY_OF_YEAR]}" }
    }
}
