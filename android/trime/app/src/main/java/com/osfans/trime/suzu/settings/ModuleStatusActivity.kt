/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import com.osfans.trime.suzu.dict.PackInstaller
import com.osfans.trime.suzu.AiDaemonLauncher
import com.osfans.trime.suzu.SuzuAssets
import com.osfans.trime.suzu.dict.DictPacks
import com.osfans.trime.suzu.migration.SuzuMigration
import android.app.Activity
import android.content.res.Configuration
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.view.Gravity
import android.view.ViewGroup
import android.view.Window
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import com.osfans.trime.R
import com.osfans.trime.data.base.DataManager
import org.json.JSONObject
import java.io.File
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors

/**
 * 「模块状态」界面：只读，列出 AI 重排、统一排序、各类记录与配置的当前状态。数据来自用户目录里的文件，
 * 不改任何设置；打开期间每 2 秒刷新一次。圆点：绿 = 正常或已开启，黄 = 过渡状态，灰 = 关闭，红 = 异常。
 *
 * 读文件、数行数放在后台线程，先收集成 [Item] 列表；和上次相同就不动界面，有变化才在主线程重建。
 */
class ModuleStatusActivity : Activity() {
    private val ui = Handler(Looper.getMainLooper())
    private lateinit var body: LinearLayout
    private lateinit var io: ExecutorService
    private var shown: List<Item>? = null
    private var night = true

    private sealed interface Item {
        data class Title(val text: String) : Item

        data class Section(val text: String) : Item

        data class Row(val color: Int, val name: String, val value: String) : Item

        data object RetryMigration : Item
    }

    private val tick = object : Runnable {
        override fun run() {
            io.execute {
                val items = runCatching { collect() }.getOrNull() ?: return@execute
                ui.post {
                    if (!isFinishing && !isDestroyed && items != shown) {
                        shown = items
                        render(items)
                    }
                }
            }
            ui.postDelayed(this, 2000)
        }
    }

    private fun dp(v: Int) = (v * resources.displayMetrics.density).toInt()

    private fun round(color: Int, radiusDp: Int) = GradientDrawable().apply {
        setColor(color)
        cornerRadius = dp(radiusDp).toFloat()
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        requestWindowFeature(Window.FEATURE_NO_TITLE)
        super.onCreate(savedInstanceState)
        night = (resources.configuration.uiMode and Configuration.UI_MODE_NIGHT_MASK) == Configuration.UI_MODE_NIGHT_YES
        io = Executors.newSingleThreadExecutor()
        window.setBackgroundDrawable(round(if (night) PANEL else PANEL_LIGHT, 24))
        window.setLayout((resources.displayMetrics.widthPixels * 0.92).toInt(), ViewGroup.LayoutParams.WRAP_CONTENT)
        body = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(22), dp(20), dp(22), dp(20))
        }
        setContentView(ScrollView(this).apply { addView(body) })
    }

    override fun onResume() {
        super.onResume()
        ui.post(tick)
    }

    override fun onPause() {
        ui.removeCallbacks(tick)
        super.onPause()
    }

    override fun onDestroy() {
        io.shutdownNow()
        super.onDestroy()
    }

    private val fg get() = if (night) Color.WHITE else TEXT_LIGHT

    private fun title(text: String) = TextView(this).apply {
        this.text = text
        textSize = 20f
        setTextColor(fg)
        typeface = Typeface.DEFAULT_BOLD
    }

    private fun section(text: String) = TextView(this).apply {
        this.text = text
        textSize = 13f
        setTextColor(if (night) GRAY else GRAY_LIGHT)
        setPadding(0, dp(16), 0, dp(4))
    }

    private fun row(color: Int, name: String, value: String) = LinearLayout(this).apply {
        orientation = LinearLayout.HORIZONTAL
        gravity = Gravity.CENTER_VERTICAL
        background = round(if (night) TILE else TILE_LIGHT, 12)
        setPadding(dp(14), dp(10), dp(14), dp(10))
        addView(
            TextView(context).apply {
                text = "●"
                textSize = 14f
                setTextColor(color)
                setPadding(0, 0, dp(10), 0)
            },
        )
        addView(
            TextView(context).apply {
                text = name
                textSize = 14f
                setTextColor(fg)
            },
            LinearLayout.LayoutParams(0, -2, 1f),
        )
        addView(
            TextView(context).apply {
                text = value
                textSize = 13f
                setTextColor(if (night) GRAY else GRAY_LIGHT)
                gravity = Gravity.END
            },
            LinearLayout.LayoutParams(-2, -2),
        )
    }

    private fun add(v: android.view.View) {
        body.addView(v, LinearLayout.LayoutParams(-1, -2).apply { topMargin = dp(6) })
    }

    private fun s(id: Int, vararg args: Any): String = getString(id, *args)

    private fun lines(f: File): Int =
        try {
            if (!f.exists()) {
                0
            } else {
                var n = 0
                f.bufferedReader().use { r -> while (r.readLine() != null) n++ }
                n
            }
        } catch (e: Exception) {
            0
        }

    private fun MutableList<Item>.toggle(name: String, flag: String, data: String?) {
        val dir = DataManager.userDataDir
        val on = dir.resolve(flag).exists()
        val rows = data?.let { lines(dir.resolve(it)) }
        add(Item.Row(if (on) GREEN else GRAY, name, s(if (on) R.string.suzu_ms_on else R.string.suzu_ms_off) + (rows?.let { s(R.string.suzu_ms_rows, it) } ?: "")))
    }

    private fun render(items: List<Item>) {
        body.removeAllViews()
        for (item in items) {
            when (item) {
                is Item.Title -> add(title(item.text))
                is Item.Section -> add(section(item.text))
                is Item.Row -> add(row(item.color, item.name, item.value))
                Item.RetryMigration ->
                    add(
                        Button(this).apply {
                            text = context.getString(R.string.suzu_ms_retry_next_start)
                            setOnClickListener {
                                SuzuMigration.clearFailure()
                                Toast.makeText(context, R.string.suzu_ms_retry_scheduled, Toast.LENGTH_SHORT).show()
                            }
                        },
                    )
            }
        }
    }

    /** 在后台线程调用：读文件，收集要显示的内容 */
    private fun collect(): List<Item> {
        val out = mutableListOf<Item>()
        out += Item.Title(getString(R.string.suzu_module_status))
        val dir = DataManager.userDataDir

        out += Item.Section(s(R.string.suzu_cat_ai_rerank))
        val j =
            try {
                JSONObject(dir.resolve("ai_status.json").readText())
            } catch (e: Exception) {
                null
            }
        val age = if (j != null) System.currentTimeMillis() / 1000 - j.optLong("ts", 0) else Long.MAX_VALUE
        if (j == null || age > 30) {
            out += Item.Row(RED, s(R.string.suzu_ms_ai_service), if (j == null) s(R.string.suzu_ms_no_status) else s(R.string.suzu_ms_stale, age))
        } else {
            val loaded = j.optBoolean("model_loaded")
            val enabled = j.optBoolean("enabled", true)
            val color = if (!enabled) GRAY else if (loaded) GREEN else YELLOW
            val value = s(if (!enabled) R.string.suzu_ms_off else if (loaded) R.string.suzu_ms_model_online else R.string.suzu_ms_model_unloaded)
            out += Item.Row(color, s(R.string.suzu_ms_ai_service), value)
            val up = j.optLong("uptime_s")
            out += Item.Row(GREEN, s(R.string.suzu_ms_uptime_mem), s(R.string.suzu_ms_uptime_value, up / 3600, up % 3600 / 60, j.optLong("rss_kb") / 1024))
            val e = j.optJSONObject("engine")
            val c = j.optJSONObject("client")
            if (e != null) {
                val ok = e.optInt("ok")
                val skipped = e.optInt("skipped")
                val total = ok + skipped
                val rate = if (total > 0) "%.1f%%".format(skipped * 100.0 / total) else "-"
                out += Item.Row(if (total > 0 && skipped * 100.0 / total > 5) YELLOW else GREEN, s(R.string.suzu_ms_scored_skipped), "$ok / $skipped ($rate)")
                out += Item.Row(GREEN, s(R.string.suzu_ms_no_context), "${e.optInt("no_context")}")
                val w = e.optJSONObject("wait_ms")
                if (w != null) {
                    val p99 = w.optDouble("p99")
                    out += Item.Row(if (p99 > 50) YELLOW else GREEN, s(R.string.suzu_ms_wait_pct), "%.0f / %.0f ms".format(w.optDouble("p50"), p99))
                }
            }
            if (c != null) {
                val over = c.optInt("wait_over_50ms")
                out += Item.Row(if (over > 0) YELLOW else GREEN, s(R.string.suzu_ms_wait_over), s(R.string.suzu_ms_times, over))
            }
        }
        val sz = when (AiDaemonLauncher.availability()) {
            AiDaemonLauncher.Availability.READY -> GREEN to s(R.string.suzu_ms_authorized)
            AiDaemonLauncher.Availability.NEEDS_PERMISSION -> YELLOW to s(R.string.suzu_ms_running_needs_auth)
            AiDaemonLauncher.Availability.SHIZUKU_NOT_RUNNING -> GRAY to s(R.string.suzu_ms_not_running)
        }
        out += Item.Row(sz.first, s(R.string.suzu_ms_shizuku), sz.second)

        out += Item.Section(s(R.string.suzu_ms_ranking))
        val schema = dir.resolve("build/${DictPacks.SCHEMA}.schema.yaml")
        val ranker =
            try {
                // 方案里没写 ranker 时用代码里的默认值：统一排序
                Regex("""ranker:\s*(\w+)""").find(schema.readText())?.groupValues?.get(1) ?: "unified"
            } catch (e: Exception) {
                s(R.string.suzu_unknown)
            }
        out += Item.Row(if (ranker == "unified") GREEN else GRAY, s(R.string.suzu_ms_ranker), if (ranker == "unified") s(R.string.suzu_ms_unified) else s(R.string.suzu_ms_legacy_ranker, ranker))
        val gen = j?.optJSONObject("engine")?.optJSONObject("gen")
        if (gen == null) {
            out += Item.Row(GRAY, s(R.string.suzu_ms_generation), s(R.string.suzu_ms_generation_offline))
        } else {
            out += Item.Row(GREEN, s(R.string.suzu_ms_generation), s(R.string.suzu_ms_generation_value, gen.optInt("ok"), gen.optInt("timeout")))
        }
        val gram = dir.resolve("wanxiang-lts-zh-hans.gram")
        out += Item.Row(
            if (gram.exists() && SuzuAssets.isGrammarEnabled()) GREEN else GRAY,
            s(R.string.suzu_grammar_short),
            when {
                !gram.exists() -> s(R.string.suzu_ms_none)
                !SuzuAssets.isGrammarEnabled() -> s(R.string.suzu_ms_off)
                else -> "${gram.length() / 1048576} MB"
            },
        )
        val weird = lines(dir.resolve("weird_words.tsv"))
        out += Item.Row(GRAY, s(R.string.suzu_ms_lowered), s(R.string.suzu_ms_count, weird))

        out += Item.Section(s(R.string.suzu_ms_logs))
        out.toggle(s(R.string.suzu_ms_input_log), "input_log.enabled", "input_log.jsonl")
        out.toggle(s(R.string.suzu_ms_select_corpus), "select_corpus.enabled", "select_corpus.tsv")
        out.toggle(s(R.string.suzu_d_stats), "select_stats.enabled", "select_stats.tsv")
        out += Item.Row(GRAY, s(R.string.suzu_ms_recent), "${lines(dir.resolve("recent_words.tsv"))} / ${lines(dir.resolve("recent_pairs.tsv"))}")

        out += Item.Section(s(R.string.suzu_ms_schema_dicts))
        val sources = runCatching { assets.open("suzu_sources.txt").bufferedReader().readLines() }.getOrDefault(emptyList())
        for (line in sources.filter { !it.startsWith("词库包 ") }) {
            val (name, rev) = line.split(' ', limit = 2).let { it[0] to it.getOrElse(1) { "" } }
            out += Item.Row(if (rev.endsWith("-dirty")) YELLOW else GRAY, name, rev.ifEmpty { s(R.string.suzu_unknown) })
        }
        val pack = DictPacks.active()
        out +=
            Item.Row(
                if (pack != null) GREEN else RED,
                s(R.string.suzu_cat_dict_pack),
                pack?.let { "${PackInstaller.title(it)} ${DictPacks.info(it)["commit"]?.take(7).orEmpty()}" } ?: s(R.string.suzu_ms_not_enabled),
            )
        val migration = SuzuMigration.state()
        val failed = migration["failed"]
        when {
            failed != null -> {
                out += Item.Row(RED, s(R.string.suzu_ms_migration), s(R.string.suzu_ms_migration_failed, failed))
                out += Item.RetryMigration
            }
            migration["merged"] == "1" ->
                out += Item.Row(GREEN, s(R.string.suzu_ms_migration), s(R.string.suzu_ms_migration_done, migration["count.suzu"].orEmpty()))
            else -> out += Item.Row(GRAY, s(R.string.suzu_ms_migration), s(R.string.suzu_ms_not_needed))
        }
        // Rime 先读用户目录：这里有同名文件就会盖住 APK 自带的配置
        val shared = DataManager.sharedDataDir
        val overriding = (shared.list().orEmpty().filter { shared.resolve(it).isFile && it != "custom_phrase.txt" } +
            shared.resolve("lua").list().orEmpty().map { "lua/$it" })
            .filter { dir.resolve(it).isFile }
        out +=
            Item.Row(
                if (overriding.isEmpty()) GREEN else YELLOW,
                s(R.string.suzu_ms_overrides),
                if (overriding.isEmpty()) s(R.string.suzu_ms_none) else s(R.string.suzu_ms_overrides_value, overriding.size, overriding.joinToString(", ")),
            )
        return out
    }

    private companion object {
        val PANEL = Color.rgb(0x3A, 0x3A, 0x3A)
        val TILE = Color.rgb(0x1A, 0x1A, 0x1A)
        val GRAY = Color.rgb(0xA8, 0xA8, 0xA8)
        val GREEN = Color.rgb(0x4C, 0xAF, 0x50)
        val YELLOW = Color.rgb(0xFF, 0xC1, 0x07)
        val RED = Color.rgb(0xF4, 0x43, 0x36)
        val PANEL_LIGHT = Color.rgb(0xF7, 0xF7, 0xF7)
        val TILE_LIGHT = Color.WHITE
        val TEXT_LIGHT = Color.rgb(0x1C, 0x1C, 0x1C)
        val GRAY_LIGHT = Color.rgb(0x6B, 0x6B, 0x6B)
    }
}
