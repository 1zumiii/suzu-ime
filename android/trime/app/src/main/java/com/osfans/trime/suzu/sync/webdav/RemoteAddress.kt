/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync.webdav

import okhttp3.HttpUrl
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull
import java.net.InetAddress

/** WebDAV 地址的规则（ime-303）：补全、校验、来源、内网判断、拼网址。除 [resolve] 外都不联网 */
internal object RemoteAddress {
    /** 用户的目录下固定用这个文件夹 */
    const val FOLDER = "Suzu"

    /** 界面上分成两栏：服务器（可以带协议和路径）与端口 */
    data class Typed(
        val server: String,
        val port: String,
    )

    enum class Problem { EMPTY, SERVER, PORT }

    private val parts = Regex("^(?:([A-Za-z][A-Za-z0-9+.-]*)://)?([^/]*)(/.*)?$")
    private val trailingPort = Regex("^(\\[[^]]*]|[^:]*):([0-9]*)$")

    /** 把写在一起的端口拆到端口栏。没有写端口时原样返回，端口为空 */
    fun split(text: String): Typed {
        val s = text.trim()
        val m = parts.matchEntire(s) ?: return Typed(s, "")
        val (scheme, authority, path) = m.destructured
        val p = trailingPort.matchEntire(authority) ?: return Typed(s, "")
        val head = if (scheme.isEmpty()) "" else "$scheme://"
        return Typed(head + p.groupValues[1] + path, p.groupValues[2])
    }

    /** 两栏合成一个地址。服务器栏里也写了端口时以它为准 */
    fun join(
        server: String,
        port: String,
    ): String {
        val s = server.trim()
        if (port.isBlank() || split(s).port.isNotEmpty()) return s
        val (scheme, authority, path) = parts.matchEntire(s)?.destructured ?: return s
        return (if (scheme.isEmpty()) "" else "$scheme://") + authority + ":" + port.trim() + path
    }

    /** 去掉主机名里不可能有的字符，全角的句号、冒号和斜杠换成半角。路径照原样 */
    fun clean(text: String): String {
        val (scheme, authority, path) = parts.matchEntire(text.replace('：', ':').replace('／', '/').trimStart())?.destructured ?: return text.trim()
        val host = authority.map { if (it == '。') '.' else it }.filter { validChar(it) || it in ".:[]%@" }.joinToString("")
        return (if (scheme.isEmpty()) "" else "$scheme://") + host + path
    }

    /** 两栏里有没有填错的 */
    fun check(
        server: String,
        port: String,
    ): Problem? {
        if (server.isBlank()) return Problem.EMPTY
        val typed = split(server)
        val p = typed.port.ifEmpty { port.trim() }
        if (p.isNotEmpty() && (p.length > 5 || !p.all { it in '0'..'9' } || p.toInt() !in 1..65535)) return Problem.PORT
        return if (normalize(typed.server) == null) Problem.SERVER else null
    }

    /** 整理成 https://主机/路径/。没写协议时补 https。写着账号密码、查询参数或不是网址时返回 null */
    fun normalize(text: String): HttpUrl? {
        var s = text.trim()
        if (s.isEmpty()) return null
        if (!s.contains("://")) s = "https://$s"
        val host = parts.matchEntire(s)?.groupValues?.get(2) ?: return null
        if (!validHost(trailingPort.matchEntire(host)?.groupValues?.get(1) ?: host)) return null
        val url = s.toHttpUrlOrNull() ?: return null
        if (url.username.isNotEmpty() || url.password.isNotEmpty() || url.query != null || url.fragment != null) return null
        if (segments(url) == null) return null
        return if (url.pathSegments.last().isEmpty()) url else url.newBuilder().addPathSegment("").build()
    }

    /** 主机名只能是字母、数字、连字符、下划线和点，或其他语言的文字。逗号、空格这些系统的解析器不一定拦 */
    fun validHost(host: String): Boolean {
        if (host.startsWith("[") && host.endsWith("]")) return reach(host) != null
        val labels = host.removeSuffix(".").split('.')
        if (labels.any { l -> l.isEmpty() || l.length > 63 || l.startsWith("-") || l.endsWith("-") || !l.all(::validChar) }) return false
        // 全是数字的只能是完整的 IPv4，例如 192.168.1 和 300.1.1.1 都不行
        return labels.last().any { it !in '0'..'9' } || reach(host) != null
    }

    private fun validChar(c: Char) =
        c in 'a'..'z' || c in 'A'..'Z' || c in '0'..'9' || c == '-' || c == '_' || (c.code > 0x7f && Character.isLetterOrDigit(c))

    /** 只写了主机和端口 */
    fun isBare(url: HttpUrl): Boolean = url.encodedPath == "/"

    /** 同步目录：用户的地址加上固定的文件夹。照着完整网址填的，不再多加一层 */
    fun root(base: HttpUrl): HttpUrl =
        if (base.pathSegments.lastOrNull { it.isNotEmpty() } == FOLDER) base else base.newBuilder().addPathSegment(FOLDER).addPathSegment("").build()

    /** 从根目录和未编码的路径段拼出网址，逐段编码。段不合法时返回 null */
    fun url(
        root: HttpUrl,
        path: List<String>,
        directory: Boolean,
    ): HttpUrl? {
        if (path.any { it.isEmpty() || it == "." || it == ".." || it.contains('/') || it.contains('\\') || it.contains('\u0000') }) return null
        val b = root.newBuilder()
        path.forEach { b.addPathSegment(it) }
        if (path.isNotEmpty() && directory) b.addPathSegment("")
        return b.build()
    }

    /** 协议、主机和端口都相同才算同一来源 */
    fun sameOrigin(
        a: HttpUrl,
        b: HttpUrl,
    ): Boolean = origin(a) == origin(b)

    fun origin(u: HttpUrl): String = "${u.scheme}://${u.host}:${u.port}"

    /** 同一来源，而且在根目录以内。带编码过的斜杠的一律不算 */
    fun isInside(
        u: HttpUrl,
        root: HttpUrl,
    ): Boolean {
        if (!sameOrigin(u, root)) return false
        val a = segments(u) ?: return false
        val r = segments(root) ?: return false
        return a.size >= r.size && a.subList(0, r.size) == r
    }

    /** 还原后的路径段，忽略末尾的斜杠。网址里的 .. 在解析时已经化简 */
    private fun segments(u: HttpUrl): List<String>? =
        u.pathSegments.filter { it.isNotEmpty() }.takeIf { s -> s.none { it == "." || it == ".." || it.contains('/') || it.contains('\\') } }

    // ---- 内网

    enum class Reach { LOOPBACK, LAN, OTHER }

    private val v4 = Regex("^(\\d{1,3})\\.(\\d{1,3})\\.(\\d{1,3})\\.(\\d{1,3})$")

    /** 直接写成 IP 的地址属于哪一类。不是 IP 时返回 null，不会去查域名 */
    fun reach(text: String): Reach? {
        val s = text.removePrefix("[").removeSuffix("]")
        v4.matchEntire(s)?.let { m ->
            val b = m.groupValues.drop(1).map { it.toInt() }
            return if (b.any { it > 255 }) null else reach4(b)
        }
        // 含冒号的只会按 IPv6 解析
        if (!s.contains(':') || !s.substringBefore('%').all { it == ':' || it == '.' || it.digitToIntOrNull(16) != null }) return null
        val b = runCatching { InetAddress.getByName(s.substringBefore('%')) }.getOrNull()?.address?.map { it.toInt() and 0xff } ?: return null
        return when {
            b.size == 4 -> reach4(b)
            b.dropLast(1).all { it == 0 } && b[15] == 1 -> Reach.LOOPBACK
            b[0] and 0xfe == 0xfc || (b[0] == 0xfe && b[1] and 0xc0 == 0x80) -> Reach.LAN
            else -> Reach.OTHER
        }
    }

    private fun reach4(b: List<Int>): Reach =
        when {
            b[0] == 127 -> Reach.LOOPBACK
            b[0] == 10 || (b[0] == 192 && b[1] == 168) || (b[0] == 169 && b[1] == 254) || (b[0] == 172 && b[1] in 16..31) -> Reach.LAN
            else -> Reach.OTHER
        }

    /** 允许后可以用 http 连的主机：内网 IP、本机，或 .local 名称。其他域名可能解析到公网，密码会明文发出去 */
    fun mayUseHttp(host: String): Boolean {
        reach(host)?.let { return it != Reach.OTHER }
        val h = host.lowercase()
        return h == "localhost" || h.endsWith(".local") || h.endsWith(".local.")
    }

    /** 在局域网里，不算本机。Android 17 起连它要用户授权 */
    fun isLoopback(host: String): Boolean = host.equals("localhost", true) || reach(host) == Reach.LOOPBACK

    fun isLan(host: String): Boolean = mayUseHttp(host) && reach(host) != Reach.LOOPBACK && !host.equals("localhost", true)

    /** 查出来的地址都是内网或本机 */
    fun allLocal(addresses: List<String>): Boolean = addresses.isNotEmpty() && addresses.all { a -> reach(a).let { it != null && it != Reach.OTHER } }

    fun resolve(host: String): List<String> = runCatching { InetAddress.getAllByName(host).mapNotNull { it.hostAddress } }.getOrDefault(emptyList())
}
