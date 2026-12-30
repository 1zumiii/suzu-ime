/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync.webdav

import io.kotest.core.spec.style.StringSpec
import io.kotest.matchers.longs.shouldBeLessThan
import io.kotest.matchers.shouldBe
import okhttp3.HttpUrl.Companion.toHttpUrl
import java.io.InputStream
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.Proxy
import java.net.ServerSocket
import java.net.Socket
import java.util.concurrent.CopyOnWriteArrayList
import kotlin.concurrent.thread
import kotlin.system.measureTimeMillis

/** 只监听 127.0.0.1，一次连接答一个请求 */
private class TestServer(
    @Volatile var answer: (Seen) -> Reply,
) : AutoCloseable {
    class Seen(
        val method: String,
        val target: String,
        val headers: Map<String, String>,
        val body: ByteArray,
    )

    class Reply(
        val status: Int = 200,
        val headers: Map<String, String> = emptyMap(),
        val body: ByteArray = ByteArray(0),
        /** 声称的长度，-1 为不写 */
        val length: Int? = null,
        val hangUp: Boolean = false,
        val stall: Boolean = false,
    )

    private val socket = ServerSocket(0, 50, InetAddress.getByName("127.0.0.1"))
    private val open = CopyOnWriteArrayList<Socket>()
    val requests = CopyOnWriteArrayList<Seen>()
    val port: Int get() = socket.localPort

    init {
        thread(isDaemon = true) {
            while (!socket.isClosed) {
                val s = runCatching { socket.accept() }.getOrNull() ?: break
                open += s
                thread(isDaemon = true) { runCatching { serve(s) } }
            }
        }
    }

    fun url(path: String) = "http://127.0.0.1:$port$path"

    fun reset(body: (Seen) -> Reply) {
        requests.clear()
        answer = body
    }

    private fun line(i: InputStream): String? {
        val b = StringBuilder()
        while (true) {
            val c = i.read()
            if (c < 0) return null
            if (c == '\n'.code) return b.toString().trimEnd('\r')
            b.append(c.toChar())
        }
    }

    private fun serve(s: Socket) {
        val i = s.getInputStream().buffered()
        val (method, target) = line(i)!!.split(' ')
        val headers = generateSequence { line(i)?.takeIf { it.isNotEmpty() } }.associate { it.substringBefore(':').lowercase() to it.substringAfter(':').trim() }
        val body = ByteArray(headers["content-length"]?.toInt() ?: 0).also { java.io.DataInputStream(i).readFully(it) }
        val seen = Seen(method, target, headers, body)
        requests += seen
        val r = answer(seen)
        if (r.stall) return
        if (!r.hangUp) {
            val length = r.length ?: r.body.size
            val head = buildString {
                append("HTTP/1.1 ${r.status} X\r\nConnection: close\r\n")
                if (length >= 0) append("Content-Length: $length\r\n")
                r.headers.forEach { (k, v) -> append("$k: $v\r\n") }
                append("\r\n")
            }
            s.getOutputStream().apply {
                write(head.encodeToByteArray())
                write(r.body)
                flush()
            }
        }
        s.close()
    }

    override fun close() {
        socket.close()
        open.forEach { runCatching { it.close() } }
    }
}

class RemoteHttpTest :
    StringSpec({
        val names =
            mapOf(
                "nas.local" to listOf("127.0.0.1"), "odd.local" to listOf("127.0.0.1", "8.8.8.8"), "public.example" to listOf("93.184.216.34"),
                "inner.example" to listOf("10.0.0.9"), "mixed.example" to listOf("93.184.216.34", "10.0.0.9"),
            )
        val options = RemoteHttp.Options(idleMs = 1000, fileLimit = 100_000, listLimit = 1000, proxy = Proxy.NO_PROXY, resolve = { names[it].orEmpty() })
        val server = TestServer { TestServer.Reply() }
        val other = TestServer { TestServer.Reply(body = "elsewhere".encodeToByteArray()) }
        val root = server.url("/dav/Suzu/")

        fun make(
            url: String = root,
            allowsHttp: Boolean = true,
            o: RemoteHttp.Options = options,
        ) = RemoteHttp(url.toHttpUrl(), "alice", "p@ss 密码", allowsHttp, o)

        fun get(path: String = "a") = RemoteHttp.Request("GET", listOf(path))

        fun put() = RemoteHttp.Request("PUT", listOf("a"), body = "x".encodeToByteArray())
        val login = "Basic " + java.util.Base64.getEncoder().encodeToString("alice:p@ss 密码".encodeToByteArray())
        afterSpec {
            server.close()
            other.close()
        }

        "follows redirects only where it is safe" {
            fun go(
                to: String,
                from: String = "https://dav.example.com/dav/Suzu/a",
                method: String = "GET",
                status: Int = 302,
                own: Boolean = true,
                base: String = "https://dav.example.com/dav/Suzu/",
            ) = RemoteHttp.redirect(to, from.toHttpUrl(), method, status, own, base.toHttpUrl()) { names[it].orEmpty() }?.second
            val lan = "http://192.168.1.2/dav/Suzu/"
            go("/dav/Suzu/b") shouldBe true
            go("/files/b") shouldBe false
            go("https://public.example/x") shouldBe false
            go("https://dav.example.com:8443/dav/Suzu/b") shouldBe false
            go("https://dav.example.com/dav/Suzu/b", from = "https://public.example/x", own = false) shouldBe false
            go("https://dav.example.com/dav/Suzu/%2e%2e/b") shouldBe false
            go("http://192.168.1.3/x", from = lan + "a", base = lan) shouldBe false
            go("https://public.example/x", from = lan + "a", base = lan) shouldBe false
            go("/dav/Suzu/b", method = "PUT", status = 307) shouldBe true
            for (bad in listOf(
                "http://dav.example.com/dav/Suzu/a", "https://192.168.1.1/x", "https://127.0.0.1/x", "https://nas.local/x", "https://inner.example/x",
                "https://mixed.example/x", "https://a:b@public.example/x", "file:///etc/hosts",
            )) {
                (bad to go(bad)) shouldBe (bad to null)
            }
            go("/dav/Suzu/b", method = "PUT", status = 301) shouldBe null
            go("/files/b", method = "PUT", status = 308) shouldBe null
            go("https://public.example/x", method = "PROPFIND", status = 307) shouldBe null
        }

        "sends requests as given and adds only the login" {
            val bytes = ByteArray(256) { it.toByte() } + "\r\n\u0000".encodeToByteArray()
            server.reset { TestServer.Reply(headers = mapOf("Set-Cookie" to "sid=1; Path=/", "ETag" to "\"v1\""), body = it.body) }
            val http = make()
            val r = http.send(RemoteHttp.Request("PUT", listOf("a b.bin"), headers = listOf("Depth" to "1", "Authorization" to "Bearer x", "Cookie" to "c=1"), body = bytes))
            http.send(RemoteHttp.Request("MKCOL", directory = true))
            http.send(RemoteHttp.Request("PROPFIND", directory = true, body = "<x/>".encodeToByteArray()))
            http.send(RemoteHttp.Request("DELETE", listOf("a")))
            r.status shouldBe 200
            r.body.contentEquals(bytes) shouldBe true
            r.header("etag") shouldBe "\"v1\""
            server.requests.map { it.method to it.target } shouldBe
                listOf("PUT" to "/dav/Suzu/a%20b.bin", "MKCOL" to "/dav/Suzu/", "PROPFIND" to "/dav/Suzu/", "DELETE" to "/dav/Suzu/a")
            server.requests.all { it.headers["authorization"] == login && it.headers["cookie"] == null } shouldBe true
            server.requests[0].headers["depth"] shouldBe "1"
        }

        "does not repeat a refused login or a busy answer" {
            for (h in listOf(mapOf("WWW-Authenticate" to "Basic realm=\"x\""), mapOf("WWW-Authenticate" to "Digest realm=\"x\", nonce=\"y\""), emptyMap())) {
                server.reset { TestServer.Reply(401, h) }
                make().send(get()).status shouldBe 401
                server.requests.size shouldBe 1
            }
            server.reset { TestServer.Reply(429, mapOf("Retry-After" to "120")) }
            make().send(get()).header("retry-after") shouldBe "120"
            server.reset { TestServer.Reply(503, mapOf("Retry-After" to "0")) }
            make().send(get()).status shouldBe 503
            server.requests.size shouldBe 1
            server.reset { TestServer.Reply(408) }
            make().send(get()).status shouldBe 408
            server.requests.size shouldBe 1
        }

        "leaves the login behind when a download goes elsewhere" {
            server.reset { if (it.target == "/dav/Suzu/a") TestServer.Reply(302, mapOf("Location" to other.url("/blob?sig=1"))) else TestServer.Reply(body = "back".encodeToByteArray()) }
            other.requests.clear()
            make().send(get()).body.decodeToString() shouldBe "elsewhere"
            other.requests.single().headers["authorization"] shouldBe null
            other.answer = { TestServer.Reply(302, mapOf("Location" to root + "b")) }
            make().send(get()).body.decodeToString() shouldBe "back"
            server.requests.last().headers["authorization"] shouldBe null
            other.requests.clear()
            server.reset { TestServer.Reply(307, mapOf("Location" to other.url("/x"))) }
            make().send(put()).error shouldBe "untrusted"
            other.requests.size shouldBe 0
            server.reset { TestServer.Reply(302, mapOf("Location" to "/dav/Suzu/a")) }
            make().send(get()).error shouldBe "untrusted"
            server.requests.size shouldBe 6
        }

        "uses http only when allowed and only locally" {
            server.reset { TestServer.Reply() }
            make(allowsHttp = false).send(get()).error shouldBe "untrusted"
            make("http://odd.local:${server.port}/").send(get()).error shouldBe "untrusted"
            make("http://dav.example.com:${server.port}/").send(get()).error shouldBe "untrusted"
            server.requests.size shouldBe 0
            make("http://nas.local:${server.port}/").send(get()).status shouldBe 200
            server.requests.single().headers["host"] shouldBe "nas.local:${server.port}"
        }

        "stops at size limits, broken transfers and timeouts" {
            for (length in listOf(null, -1)) {
                server.reset { TestServer.Reply(body = ByteArray(100_001), length = length) }
                make().send(get()).let { it.status to it.error } shouldBe (0 to "other")
            }
            server.reset { TestServer.Reply(body = ByteArray(100_000)) }
            make().send(get()).body.size shouldBe 100_000
            server.reset { TestServer.Reply(207, body = ByteArray(1001)) }
            make().send(RemoteHttp.Request("PROPFIND", directory = true)).error shouldBe "other"
            server.reset { TestServer.Reply(body = ByteArray(10), length = 1000) }
            make().send(get()).let { it.status to it.error } shouldBe (0 to "network")
            server.reset { TestServer.Reply(hangUp = true) }
            make().send(put()).error shouldBe "network"
            server.requests.size shouldBe 1
            server.reset { TestServer.Reply(stall = true) }
            measureTimeMillis { make().send(get()).error shouldBe "network" } shouldBeLessThan 5000
        }

        "cancels a running request" {
            server.reset { TestServer.Reply(stall = true) }
            val http = make(o = options.copy(idleMs = 30_000))
            thread {
                Thread.sleep(300)
                http.cancel()
            }
            measureTimeMillis { http.send(get()).error shouldBe "cancelled" } shouldBeLessThan 5000
            server.requests.clear()
            http.send(get()).error shouldBe "cancelled"
            server.requests.size shouldBe 0
        }

        "keeps plain local requests off the proxy" {
            val proxy = TestServer { TestServer.Reply(502) }
            val via = options.copy(proxy = Proxy(Proxy.Type.HTTP, InetSocketAddress("127.0.0.1", proxy.port)))
            server.reset { TestServer.Reply() }
            make(o = via).send(get()).status shouldBe 200
            proxy.requests.size shouldBe 0
            make("https://dav.example.com/Suzu/", o = via).send(get()).error shouldBe "network"
            proxy.requests.first().let { it.method to it.target } shouldBe ("CONNECT" to "dav.example.com:443")
            proxy.requests.none { "authorization" in it.headers } shouldBe true
            proxy.close()
        }

        "finds the usual WebDAV paths without a login" {
            val host = "127.0.0.1:${server.port}"
            server.reset { if (it.target == "/dav/") TestServer.Reply(401) else TestServer.Reply(body = "<html>".encodeToByteArray()) }
            RemoteFinder.find("http://$host", options) shouldBe RemoteFinder.Found.Address("http://$host/dav/".toHttpUrl())
            server.requests.all { it.headers["authorization"] == null && it.method == "PROPFIND" } shouldBe true
            server.reset { TestServer.Reply(404) }
            RemoteFinder.find("http://$host", options) shouldBe RemoteFinder.Found.Failed("bad_address")
            server.reset { if (it.target == "/dav/") TestServer.Reply(207) else TestServer.Reply(405) }
            RemoteFinder.find(host, options) shouldBe RemoteFinder.Found.Address("http://$host/dav/".toHttpUrl())
        }
    })
