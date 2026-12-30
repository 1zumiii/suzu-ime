/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync.webdav

import okhttp3.Call
import okhttp3.CookieJar
import okhttp3.Credentials
import okhttp3.Dns
import okhttp3.HttpUrl
import okhttp3.OkHttpClient
import okhttp3.RequestBody.Companion.toRequestBody
import okio.Buffer
import java.io.IOException
import java.net.InetAddress
import java.net.Proxy
import java.net.UnknownHostException
import java.security.cert.CertPathValidatorException
import java.security.cert.CertificateException
import java.util.concurrent.TimeUnit
import javax.net.ssl.SSLPeerUnverifiedException

/**
 * 搬运用的 HTTP（ime-303）。适配器只给出方法和路径，网址、账号和跳转都由这里处理，规则见 docs/design/webdav-sync.md。
 * 不写缓存和 Cookie，不自动重试，也不记日志。[send] 会阻塞，一次只发一个请求。
 */
internal class RemoteHttp(
    /** 同步目录 */
    private val root: HttpUrl,
    /** 为 null 时不登录 */
    account: String?,
    password: String = "",
    /** 用户允许了用 http 连内网 */
    private val allowsHttp: Boolean,
    private val options: Options = Options(),
) {
    class Request(
        val method: String,
        val path: List<String> = emptyList(),
        val directory: Boolean = false,
        val headers: List<Pair<String, String>> = emptyList(),
        val body: ByteArray = ByteArray(0),
    )

    class Response(
        val status: Int = 0,
        /** remote::Error 的代号，收到响应时为空 */
        val error: String = "",
        val headers: List<Pair<String, String>> = emptyList(),
        val body: ByteArray = ByteArray(0),
    ) {
        fun header(name: String): String? = headers.firstOrNull { it.first.equals(name, true) }?.second
    }

    data class Options(
        /** 多久没有收发就算断开 */
        val idleMs: Long = 30_000,
        val totalMs: Long = 600_000,
        val fileLimit: Long = 64L shl 20,
        val listLimit: Long = 8L shl 20,
        /** 为 null 时用系统的代理设置。只用于测试 */
        val proxy: Proxy? = null,
        val resolve: (String) -> List<String> = RemoteAddress::resolve,
    )

    /** 名称解析到了内网以外 */
    private class Strayed : UnknownHostException()

    private val login = account?.let { Credentials.basic(it, password, Charsets.UTF_8) }

    private val client: OkHttpClient =
        OkHttpClient
            .Builder()
            .followRedirects(false)
            .followSslRedirects(false)
            .retryOnConnectionFailure(false)
            .cookieJar(CookieJar.NO_COOKIES)
            .connectTimeout(options.idleMs, TimeUnit.MILLISECONDS)
            .readTimeout(options.idleMs, TimeUnit.MILLISECONDS)
            .writeTimeout(options.idleMs, TimeUnit.MILLISECONDS)
            .callTimeout(options.totalMs, TimeUnit.MILLISECONDS)
            // OkHttp 遇到 503 和 Retry-After: 0 会自己重发一次，关不掉，只能不让它看到
            .addNetworkInterceptor { chain ->
                val r = chain.proceed(chain.request())
                if (r.code == 503 && r.header("Retry-After") == "0") r.newBuilder().removeHeader("Retry-After").build() else r
            }
            .apply { options.proxy?.let { proxy(it) } }
            .build()

    // 不加密的内网请求：不走代理，名称先查成地址，核对过再连，免得密码明文发到外面
    private val direct: OkHttpClient =
        client
            .newBuilder()
            .proxy(Proxy.NO_PROXY)
            .dns(
                object : Dns {
                    override fun lookup(hostname: String): List<InetAddress> {
                        val found = options.resolve(hostname)
                        if (found.isEmpty()) throw UnknownHostException(hostname)
                        if (!RemoteAddress.allLocal(found)) throw Strayed()
                        return found.map { InetAddress.getByName(it) }
                    }
                },
            ).build()

    private val lock = Any()
    private var stopped = false
    private var running: Call? = null

    val isCancelled: Boolean get() = synchronized(lock) { stopped }

    /** 正在发的请求立刻结束，之后的也不再发 */
    fun cancel() {
        synchronized(lock) {
            stopped = true
            running
        }?.cancel()
    }

    fun send(r: Request): Response {
        var url = RemoteAddress.url(root, r.path, r.directory) ?: return Response(error = "bad_address")
        var own = true // 还在自己的目录里。离开过就不再带账号，跳回来也不带
        repeat(MAX_REDIRECTS + 1) {
            val out = fetch(url, r, own)
            val to = out.header("Location")
            if (out.status !in REDIRECTS || to == null) return out
            val next = redirect(to, url, r.method, out.status, own, root, options.resolve) ?: return Response(error = "untrusted")
            url = next.first
            own = next.second
        }
        return Response(error = "untrusted")
    }

    private fun fetch(
        url: HttpUrl,
        r: Request,
        own: Boolean,
    ): Response {
        val plain = !url.isHttps
        if (plain && !(allowsHttp && RemoteAddress.mayUseHttp(url.host))) return Response(error = "untrusted")
        val call =
            try {
                val q = okhttp3.Request.Builder().url(url).header("User-Agent", "Suzu")
                for ((k, v) in r.headers) if (k.lowercase() !in RESERVED) q.header(k, v)
                if (own && login != null) q.header("Authorization", login)
                q.method(r.method, if (r.body.isNotEmpty() || r.method == "PUT") r.body.toRequestBody() else null)
                (if (plain) direct else client).newCall(q.build())
            } catch (_: IllegalArgumentException) {
                return Response(error = "other")
            }
        synchronized(lock) {
            if (stopped) return Response(error = "cancelled")
            running = call
        }
        try {
            call.execute().use { res ->
                val limit = if (r.method == "GET") options.fileLimit else options.listLimit
                val body = Buffer()
                val from = res.body?.source()
                while (from != null) {
                    if (body.size > limit) return Response(error = "other")
                    if (from.read(body, 64 * 1024) < 0) break
                }
                return Response(res.code, headers = res.headers.toList(), body = body.readByteArray())
            }
        } catch (e: IOException) {
            return Response(error = if (isCancelled) "cancelled" else nameOf(e))
        } finally {
            synchronized(lock) { running = null }
        }
    }

    companion object {
        private const val MAX_REDIRECTS = 5
        private val REDIRECTS = setOf(301, 302, 303, 307, 308)
        private val RESERVED = setOf("authorization", "cookie", "host", "user-agent")

        private fun nameOf(e: IOException): String {
            if (e is Strayed || e is SSLPeerUnverifiedException) return "untrusted"
            val certificate = generateSequence<Throwable>(e) { it.cause }.take(8).any { it is CertificateException || it is CertPathValidatorException }
            return if (certificate) "untrusted" else "network"
        }

        /**
         * 能不能跟着跳转，跳过去还带不带账号。不允许时返回 null。
         * 离开自己的目录只限 GET；不能从 https 降到 http；用户填的是公网地址时，不能被带到本机或内网去
         */
        fun redirect(
            location: String,
            from: HttpUrl,
            method: String,
            status: Int,
            own: Boolean,
            root: HttpUrl,
            resolve: (String) -> List<String>,
        ): Pair<HttpUrl, Boolean>? {
            val next = from.resolve(location) ?: return null
            if (next.username.isNotEmpty() || next.password.isNotEmpty() || (from.isHttps && !next.isHttps)) return null
            if (own && RemoteAddress.isInside(next, root)) return if (method == "GET" || status == 307 || status == 308) next to true else null

            fun local(u: HttpUrl): Boolean {
                if (RemoteAddress.mayUseHttp(u.host)) return true
                if (RemoteAddress.reach(u.host) != null) return false
                return resolve(u.host).any { a -> RemoteAddress.reach(a).let { it != null && it != RemoteAddress.Reach.OTHER } }
            }
            if (method != "GET" || !(RemoteAddress.sameOrigin(next, root) || !local(next) || local(root))) return null
            return next to false
        }
    }
}

/** 用户只写了主机时，不带账号试几个常见的位置 */
internal object RemoteFinder {
    sealed interface Found {
        data class Address(
            val url: HttpUrl,
        ) : Found

        /** remote::Error 的代号 */
        data class Failed(
            val error: String,
        ) : Found
    }

    private val QUICK = RemoteHttp.Options(idleMs = 8_000, totalMs = 12_000)

    /** 只写了主机，或没写协议而主机在内网时才需要找。其余的照用户写的来 */
    fun needed(text: String): Boolean {
        val url = RemoteAddress.normalize(text) ?: return false
        return RemoteAddress.isBare(url) || (!text.contains("://") && RemoteAddress.mayUseHttp(url.host))
    }

    /** 要试好几个，所以每个只等一小会儿。started 交出正在用的连接，供界面取消 */
    fun find(
        text: String,
        options: RemoteHttp.Options = QUICK,
        started: (RemoteHttp) -> Unit = {},
    ): Found {
        val url = RemoteAddress.normalize(text) ?: return Found.Failed("bad_address")
        val tries = mutableListOf(url)
        // 只有 http 能连上时，界面再问用户允不允许
        if (!text.contains("://") && RemoteAddress.mayUseHttp(url.host)) RemoteAddress.normalize("http://" + text.trim())?.let { tries += it }
        var why = "network"
        for (base in tries) {
            val http = RemoteHttp(base, null, allowsHttp = true, options = options)
            started(http)
            for (path in if (RemoteAddress.isBare(base)) PLACES else listOf(emptyList())) {
                val r = http.send(RemoteHttp.Request("PROPFIND", path, directory = true, headers = listOf("Depth" to "0")))
                if (r.status == 0) {
                    why = r.error
                    break
                }
                if (r.status == 207 || r.status == 401) RemoteAddress.url(base, path, true)?.let { return Found.Address(it) }
                why = "bad_address"
            }
            if (why == "untrusted" || why == "cancelled") break
        }
        return Found.Failed(why)
    }

    private val PLACES = listOf(emptyList(), listOf("dav"), listOf("webdav"), listOf("remote.php", "webdav"))
}
